#include "display.h"
#include "replyText.h"
#include "../../config.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_lcd_panel_commands.h>
#include <fb_gfx.h>
#include <freertos/semphr.h>
#include <jpeg_decoder.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string_view>
#include <utility>

namespace {
constexpr auto clockPin = static_cast<gpio_num_t>(lcdClockPin);
constexpr auto mosiPin = static_cast<gpio_num_t>(lcdMosiPin);
constexpr auto resetPin = static_cast<gpio_num_t>(lcdResetPin);
constexpr auto dataCommandPin = static_cast<gpio_num_t>(lcdDataCommandPin);
constexpr auto chipSelectPin = static_cast<gpio_num_t>(lcdChipSelectPin);
constexpr int displayWidth = 240;
constexpr int displayHeight = 240;
constexpr int headerHeight = 24;
constexpr int contentHeight = displayHeight - headerHeight;
constexpr int pixelBytes = sizeof(uint16_t);
constexpr uint16_t white = 0xffff;

// 文字幅に合わせ、左右に余白を残せる文字数まで表示する。
constexpr int glyphWidth = 14;
constexpr int textMargin = 8;
constexpr unsigned maxModelLength = (displayWidth - 2 * textMargin) / glyphWidth;

// 回答の表示範囲だけを、1 ビットの行バッファとして PSRAM に持つ。
constexpr int replyRowBytes = (displayWidth + 7) / 8;
constexpr int replyLineBytes = replyRowBytes * replyLineHeight;
constexpr int replyLinesPerScreen = contentHeight / replyLineHeight;
constexpr unsigned replyLineIntervalMs = 140;

// UXGA の撮影画像を 400×300 に縮小し、プレビューの PSRAM 使用量を抑える。
constexpr auto jpegScale = JPEG_IMAGE_SCALE_1_4;
constexpr unsigned jpegDivisor = 1U << jpegScale;

bool displayReady = false;

/** 回答文のコピーと、スクロール時に再描画する行だけを保持する。 */
struct ReplyDisplay {
  std::unique_ptr<char, decltype(&free)> text{nullptr, free};
  std::unique_ptr<uint8_t, decltype(&free)> rows{nullptr, free};
  const char* nextCharacter = nullptr;
  unsigned linesShown = 0;
  uint32_t nextLineAt = 0;
};

ReplyDisplay pendingReply;

/** HTTP タスクと Arduino ループが同時に液晶へ書き込まないようにする。 */
class DisplayLock {
 public:
  /** 更新中の相手を待てる場合は portMAX_DELAY、ループからは 0 を使う。 */
  explicit DisplayLock(TickType_t wait = portMAX_DELAY)
      : acquired(xSemaphoreTake(mutex(), wait) == pdTRUE) {}

  /** 取得できた場合だけ液晶の操作権を返す。 */
  ~DisplayLock() {
    if (acquired) {
      xSemaphoreGive(mutex());
    }
  }

  DisplayLock(const DisplayLock&) = delete;
  DisplayLock& operator=(const DisplayLock&) = delete;

  /** この呼び出しが液晶の操作権を持っているかを返す。 */
  explicit operator bool() const { return acquired; }

 private:
  /** 排他用のメモリを静的に確保し、タスクやヒープ領域を追加しない。 */
  static SemaphoreHandle_t mutex() {
    static StaticSemaphore_t storage;
    static const auto handle = xSemaphoreCreateMutexStatic(&storage);
    return handle;
  }

  const bool acquired;
};

/** 実機テストと同じ SPI モード 0 で、上位ビットから送信する。 */
void writeBits(uint16_t value, unsigned bitCount) {
  for (uint16_t mask = 1U << (bitCount - 1); mask != 0; mask >>= 1) {
    gpio_set_level(mosiPin, (value & mask) != 0);
    gpio_set_level(clockPin, 1);
    gpio_set_level(clockPin, 0);
  }
}

/** CS が Low の間に D/C を切り替え、コマンドと引数を送る。 */
void writeCommand(uint8_t command, const uint8_t* data = nullptr, size_t length = 0) {
  gpio_set_level(dataCommandPin, 0);
  writeBits(command, 8);
  gpio_set_level(dataCommandPin, 1);
  for (size_t i = 0; i < length; ++i) {
    writeBits(data[i], 8);
  }
}

/** コマンドと引数を送る間だけ液晶を選択する。 */
void sendCommand(uint8_t command, const uint8_t* data = nullptr, size_t length = 0) {
  gpio_set_level(chipSelectPin, 0);
  writeCommand(command, data, length);
  gpio_set_level(chipSelectPin, 1);
}

/** コマンド送信後、液晶が次の操作を受け付けるまで待つ。 */
void sendStartupCommand(uint8_t command, unsigned waitMs) {
  sendCommand(command);
  delay(waitMs);
}

/** USB と共用するピンを GPIO 出力に切り替え、実機で確認した手順で液晶を起動する。 */
esp_err_t initializeDisplay() {
  gpio_config_t pins{};
  pins.pin_bit_mask = (1ULL << clockPin) | (1ULL << mosiPin) | (1ULL << resetPin) |
                      (1ULL << dataCommandPin) | (1ULL << chipSelectPin);
  pins.mode = GPIO_MODE_OUTPUT;
  const auto result = gpio_config(&pins);
  if (result != ESP_OK) {
    return result;
  }

  // クロック線を初期化する前に液晶を非選択にする。
  gpio_set_level(chipSelectPin, 1);
  gpio_set_level(clockPin, 0);
  gpio_set_level(mosiPin, 0);
  gpio_set_level(resetPin, 1);
  delay(20);
  gpio_set_level(resetPin, 0);
  delay(30);
  gpio_set_level(resetPin, 1);
  // リセット解除後は、最初のコマンドを受け付けられるまで待つ。
  delay(150);

  sendStartupCommand(LCD_CMD_SWRESET, 150);
  sendStartupCommand(LCD_CMD_SLPOUT, 150);

  // 240×240 IPS モジュールを RGB565 で描画する。
  const uint8_t pixelFormat = 0x55;
  const uint8_t memoryOrder = 0x00;
  sendCommand(LCD_CMD_COLMOD, &pixelFormat, sizeof(pixelFormat));
  sendCommand(LCD_CMD_MADCTL, &memoryOrder, sizeof(memoryOrder));
  sendCommand(LCD_CMD_INVON);
  sendStartupCommand(LCD_CMD_NORON, 10);
  sendStartupCommand(LCD_CMD_DISPON, 100);
  return ESP_OK;
}

/** 指定した行だけを更新する。RAMWR から最後の画素まで CS は Low のままにする。 */
template <typename PixelAt>
void drawRows(int firstRow, int rowCount, PixelAt pixelAt) {
  // ST7789 の終了アドレスは描画範囲に含まれる。
  const uint8_t columns[] = {0, 0, 0, displayWidth - 1};
  const uint8_t rows[] = {0, static_cast<uint8_t>(firstRow),
                         0, static_cast<uint8_t>(firstRow + rowCount - 1)};
  sendCommand(LCD_CMD_CASET, columns, sizeof(columns));
  sendCommand(LCD_CMD_RASET, rows, sizeof(rows));

  gpio_set_level(chipSelectPin, 0);
  writeCommand(LCD_CMD_RAMWR);
  for (int y = 0; y < rowCount; ++y) {
    for (int x = 0; x < displayWidth; ++x) {
      writeBits(pixelAt(x, y), 16);
    }
    // 行の区切りで同じコア上の音声タスクなどに実行時間を譲る。
    delay(1);
  }
  gpio_set_level(chipSelectPin, 1);
}

/** 初回だけ液晶を初期化する。写真が表示されるまでは画面全体を黒にする。 */
bool ensureDisplay() {
  if (displayReady) {
    return true;
  }
  const auto result = initializeDisplay();
  if (result != ESP_OK) {
    Serial.printf("LCD initialization failed: %s\n", esp_err_to_name(result));
    return false;
  }
  drawRows(0, displayHeight, [](int, int) { return uint16_t{0}; });
  displayReady = true;
  return true;
}

/** 写真全体を縦横比を保って収まる最大サイズで中央に表示する。 */
void drawPhoto(const uint16_t* pixels, int width, int height) {
  int fittedWidth = displayWidth;
  int fittedHeight = contentHeight;
  if (width * contentHeight > height * displayWidth) {
    fittedHeight = std::max(1, height * displayWidth / width);
  } else {
    fittedWidth = std::max(1, width * contentHeight / height);
  }
  const int left = (displayWidth - fittedWidth) / 2;
  const int top = (contentHeight - fittedHeight) / 2;
  const int xSpan = std::max(1, fittedWidth - 1);
  const int ySpan = std::max(1, fittedHeight - 1);

  // 空いた部分も黒で塗り、前の写真の画素が残らないようにする。
  drawRows(headerHeight, contentHeight, [=](int x, int y) {
    const int photoX = x - left;
    const int photoY = y - top;
    if (photoX < 0 || photoX >= fittedWidth || photoY < 0 || photoY >= fittedHeight) {
      return uint16_t{0};
    }
    // 表示範囲の端を元画像の端に対応させ、四隅が画面に収まるようにする。
    const int sourceX = photoX * (width - 1) / xSpan;
    const int sourceY = photoY * (height - 1) / ySpan;
    return pixels[sourceY * width + sourceX];
  });
}

/** 回答の白黒ビットマップを液晶に送る RGB565 の値へ変換する。 */
uint16_t replyPixel(const uint8_t* bitmap, int x, int y) {
  const uint8_t mask = 0x80U >> (x % 8);
  return (bitmap[y * replyRowBytes + x / 8] & mask) != 0 ? white : uint16_t{0};
}
}

/** モデル ID を一行に収まる長さに切り、黒地に白文字で上端だけを更新する。 */
void showCurrentModel(const char* modelName) {
  const DisplayLock lock;
  if (!lock || !ensureDisplay()) {
    return;
  }

  // 上端の行を黒で初期化し、以前のモデル ID の文字を消す。
  const std::unique_ptr<uint16_t, decltype(&free)> pixels(
      static_cast<uint16_t*>(ps_calloc(displayWidth * headerHeight, pixelBytes)), free);
  if (!pixels) {
    Serial.println("LCD model label allocation failed.");
    return;
  }
  char label[maxModelLength + 1]{};
  std::string_view(modelName).copy(label, maxModelLength);
  fb_data_t frame{displayWidth, headerHeight, pixelBytes, FB_RGB565,
                  reinterpret_cast<uint8_t*>(pixels.get())};
  fb_gfx_print(&frame, textMargin, 0, 0xffffff, label);
  // 最下段の一画素を白で送り、モデル名と表示内容の境界にする。
  drawRows(0, headerHeight, [&pixels](int x, int y) {
    return y == headerHeight - 1 ? white : pixels.get()[y * displayWidth + x];
  });
  Serial.printf("LCD model sent: %s\n", modelName);
}

/** JPEG を四分の一の寸法で復号し、写真の領域だけを更新する。 */
void showLatestPhoto(const camera_fb_t& photo) {
  if (photo.format != PIXFORMAT_JPEG || !photo.buf || !photo.len ||
      photo.width < jpegDivisor || photo.height < jpegDivisor) {
    return;
  }

  // カメラの JPEG を直接参照し、縮小した RGB565 の領域だけを確保する。
  const size_t previewBytes = (photo.width / jpegDivisor) * (photo.height / jpegDivisor) * pixelBytes;
  const std::unique_ptr<uint16_t, decltype(&free)> pixels(
      static_cast<uint16_t*>(ps_malloc(previewBytes)), free);
  if (!pixels) {
    Serial.println("LCD photo preview allocation failed.");
    return;
  }

  // 元の撮影フレームは呼び出し元が保持し、この関数では復号用の領域だけを解放する。
  esp_jpeg_image_cfg_t decoder{};
  decoder.indata = photo.buf;
  decoder.indata_size = photo.len;
  decoder.outbuf = reinterpret_cast<uint8_t*>(pixels.get());
  decoder.outbuf_size = previewBytes;
  decoder.out_format = JPEG_IMAGE_FORMAT_RGB565;
  decoder.out_scale = jpegScale;
  // ESP32 の 16 ビット値として読み、writeBits() で上位ビットから送信する。
  decoder.flags.swap_color_bytes = 0;
  esp_jpeg_image_output_t decoded{};
  const auto result = esp_jpeg_decode(&decoder, &decoded);
  if (result != ESP_OK || !decoded.width || !decoded.height) {
    Serial.printf("LCD photo preview decode failed (%s, %ux%u).\n", esp_err_to_name(result),
                  static_cast<unsigned>(decoded.width), static_cast<unsigned>(decoded.height));
    return;
  }

  const DisplayLock lock;
  if (!lock || !ensureDisplay()) {
    return;
  }
  // 撮影画像を出した後は、前の回答が写真に上書きされないようにする。
  pendingReply = ReplyDisplay{};
  drawPhoto(pixels.get(), decoded.width, decoded.height);
}

/** 回答を PSRAM にコピーし、音声合成を待たずに画面へ一行ずつ表示できるようにする。 */
void showModelReply(const char* answer) {
  const size_t size = std::strlen(answer) + 1;
  ReplyDisplay next;
  next.text.reset(static_cast<char*>(ps_malloc(size)));
  next.rows.reset(static_cast<uint8_t*>(ps_malloc(replyLinesPerScreen * replyLineBytes)));
  if (next.text && next.rows) {
    std::memcpy(next.text.get(), answer, size);
    next.nextCharacter = next.text.get();
    next.nextLineAt = millis();
  }

  const DisplayLock lock;
  if (!lock || !ensureDisplay()) {
    return;
  }
  pendingReply = std::move(next);
  if (!pendingReply.nextCharacter) {
    Serial.println("LCD reply allocation failed.");
    drawRows(headerHeight, contentHeight, [](int, int) { return uint16_t{0}; });
    pendingReply = ReplyDisplay{};
  }
}

/** Arduino ループから回答の次の一行を描き、あふれた行は上へ送る。 */
void updateReplyDisplay() {
  const DisplayLock lock(0);
  if (!lock || !pendingReply.nextCharacter ||
      static_cast<int32_t>(millis() - pendingReply.nextLineAt) < 0) {
    return;
  }

  const unsigned linesShown = pendingReply.linesShown;
  const int slot = linesShown % replyLinesPerScreen;
  uint8_t* rows = pendingReply.rows.get();
  uint8_t* line = rows + slot * replyLineBytes;
  renderReplyLine(line, displayWidth, textMargin, pendingReply.nextCharacter);

  if (linesShown == 0) {
    // 最初の行と一緒に、残りの表示領域を黒で塗って写真を消す。
    drawRows(headerHeight, contentHeight, [line](int x, int y) {
      return y < replyLineHeight ? replyPixel(line, x, y) : uint16_t{0};
    });
  } else if (linesShown < replyLinesPerScreen) {
    drawRows(headerHeight + slot * replyLineHeight, replyLineHeight, [line](int x, int y) {
      return replyPixel(line, x, y);
    });
  } else {
    // 最古の行を新しい行で置き換え、現在の先頭から表示領域だけを描き直す。
    drawRows(headerHeight, replyLinesPerScreen * replyLineHeight, [rows, slot](int x, int y) {
      const int rowIndex = (slot + 1 + y / replyLineHeight) % replyLinesPerScreen;
      return replyPixel(rows + rowIndex * replyLineBytes, x, y % replyLineHeight);
    });
  }

  if (*pendingReply.nextCharacter) {
    ++pendingReply.linesShown;
    pendingReply.nextLineAt = millis() + replyLineIntervalMs;
  } else {
    // 最終行まで表示した後は、液晶の表示内容を残したままバッファを解放する。
    pendingReply = ReplyDisplay{};
  }
}
