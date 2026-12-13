#include "playerTask.h"
#include "../../config.h"
#include "../global/global.h"

#include <ESP_I2S.h>
#include <algorithm>
#include <driver/i2s_common.h>
#include <esp_heap_caps.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <memory>

namespace {
// ネットワーク受信と I2S の間で受け渡す PCM のブロックサイズ。
constexpr size_t pcmBlockBytes = 1024;
constexpr size_t maxQueuedBlocks = 16;

/**
 * キューは音声を値としてコピーするため、送信側の作業領域を再利用できる。
 * 通常は PCM データを持ち、bytes が 0 の場合は再生ストリームの終端を表す。
 */
struct AudioBlock {
  size_t bytes;
  int16_t samples[pcmBlockBytes / sizeof(int16_t)];
};

// 再生側は I²S のポート 1 を使い、マイクの入力と独立して PCM を出力する。
I2SClass speaker(I2S_NUM_1);
QueueHandle_t audioQueue;
// 終端ブロックまで処理した結果をネットワークタスクへ通知する。
SemaphoreHandle_t playbackDone;
TickType_t playbackDrainTicks;
bool playbackOk;

/**
 * 指定された PCM を値として再生キューへコピーする。キューが満杯なら最大 3 秒待つ。
 */
bool enqueueAudio(const uint8_t* pcm, size_t size) {
  AudioBlock block{};
  block.bytes = size;
  memcpy(block.samples, pcm, size);
  return xQueueSend(audioQueue, &block, pdMS_TO_TICKS(3000)) == pdTRUE;
}

/**
 * 音量つまみの ADC 値から、PCM サンプルに掛ける振幅倍率を求める。
 */
float volumeGain() {
  // ボリュームつまみの値を、サンプルに掛ける振幅倍率へ変換する。
  const float knob = analogRead(volumePin) / 4095.0f;
  return powf(10.0f, -3.0f * (1.0f - knob));
}
}

/**
 * スピーカー用 I²S 出力、再生キュー、完了通知用のセマフォを準備する。
 * 初期化中に DMA の容量を取得できた場合は、最後の音声が流れ切るまでの待ち時間も求める。
 */
bool playerInit() {
  speaker.setPins(BCLK, LRC, DIN);
  speaker.setTimeout(1000);
  if (!speaker.begin(I2S_MODE_STD, playbackSampleRate, I2S_DATA_BIT_WIDTH_16BIT,
                     I2S_SLOT_MODE_MONO)) {
    Serial.println("Speaker I2S init failed.");
    return false;
  }
  // 最後の PCM を DMA に渡したあと、送信済みになるまでの上限時間を求める。
  i2s_chan_info_t channel{};
  if (i2s_channel_get_info(speaker.txChan(), &channel) == ESP_OK && channel.total_dma_buf_size) {
    constexpr uint32_t pcmBytesPerSecond = playbackSampleRate * sizeof(int16_t);
    const uint32_t drainMs = (channel.total_dma_buf_size * 1000U + pcmBytesPerSecond - 1) /
                             pcmBytesPerSecond;
    playbackDrainTicks = pdMS_TO_TICKS(drainMs) + 1;
  }

  audioQueue = xQueueCreate(maxQueuedBlocks, sizeof(AudioBlock));
  playbackDone = xSemaphoreCreateBinary();
  return audioQueue && playbackDone;
}

/**
 * 受け取った PCM の断片を内部バッファでまとめ、1 ブロックずつ再生キューに送る。
 * 次回まで残る端数を保持し、キューへの送信が失敗した場合は false を返す。
 */
bool PcmStream::write(const uint8_t* data, size_t size) {
  // キューが満杯なら空くまで待ち、音声を落とさず受信速度を抑える。
  while (size > 0) {
    const size_t count = std::min<size_t>(size, sizeof(buffer) - used);
    memcpy(buffer + used, data, count);
    used += count;
    data += count;
    size -= count;
    // Base64 の分割境界をまたいでブロックを組み立てる。
    if (used == sizeof(buffer)) {
      const bool queued = enqueueAudio(buffer, used);
      used = 0;
      if (!queued) {
        return false;
      }
    }
  }
  return true;
}

/**
 * 残った PCM と終端マーカーを送り、再生タスクから完了通知が来るまで待つ。
 * 入力を最後まで受信し、書き込みと再生も完了した場合に true を返す。
 */
bool PcmStream::finish(bool complete) {
  // 最後まで 1 byte だけ余る場合は PCM が壊れている。残りはサンプル単位で再生する。
  const size_t aligned = used - (used % sizeof(int16_t));
  const bool queued = !aligned || enqueueAudio(buffer, aligned);
  if (aligned != used || !queued) {
    complete = false;
  }

  // 長さ 0 のブロックで、再生タスクにストリームの終端を知らせる。
  AudioBlock end{};
  xQueueSend(audioQueue, &end, portMAX_DELAY);
  xSemaphoreTake(playbackDone, portMAX_DELAY);
  return complete && playbackOk;
}

/**
 * PSRAM を固定サイズのブロックで追加し、受信中の全体コピーを避ける。
 * キャッシュを構成する連結リストの要素。格納済みのバイト数と次のブロックを保持する。
 */
struct PcmReplayBuffer::Chunk {
  Chunk* next;
  size_t used;
  uint8_t data[16 * 1024];
};

/**
 * 保存した PCM のブロックを破棄し、確保していた PSRAM を解放する。
 */
PcmReplayBuffer::~PcmReplayBuffer() {
  clear();
}

/**
 * 保存済みの PCM ブロックをすべて解放し、次の音声のキャッシュを受け付けられる状態に戻す。
 */
void PcmReplayBuffer::clear() {
  // キャッシュを破棄して、次の応答を保存できるようにする。
  while (first) {
    Chunk* next = first->next;
    free(first);
    first = next;
  }
  last = nullptr;
  accepting = true;
}

/**
 * 受信した PCM を PSRAM のキャッシュに追記する。
 * 空きが足りない場合は途中までのキャッシュを破棄し、その音声の保存を打ち切る。
 */
void PcmReplayBuffer::append(const uint8_t* data, size_t size) {
  // 保存に失敗した回も、音声の受信と再生は続ける。
  if (!accepting) {
    return;
  }

  while (size > 0) {
    if (!last || last->used == sizeof(last->data)) {
      // 次の録音バッファに加え、撮影と応答解析用の連続した空き領域を残す。
      constexpr size_t psramReserveBytes = recordingBufferBytes + 600 * 1024;
      constexpr uint32_t psramCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
      void* memory = nullptr;
      if (heap_caps_get_largest_free_block(psramCaps) >= psramReserveBytes + sizeof(Chunk)) {
        memory = ps_malloc(sizeof(Chunk));
      }
      if (!memory) {
        clear();
        accepting = false;
        Serial.println("Not enough PSRAM to cache TTS audio.");
        return;
      }

      // 音声領域は受信した分だけ書き込み、空き部分の初期化を省く。
      Chunk* chunk = static_cast<Chunk*>(memory);
      std::uninitialized_default_construct_n(chunk, 1);
      chunk->next = nullptr;
      chunk->used = 0;
      if (last) {
        last->next = chunk;
      } else {
        first = chunk;
      }
      last = chunk;
    }

    const size_t count = std::min<size_t>(size, sizeof(last->data) - last->used);
    memcpy(last->data + last->used, data, count);
    last->used += count;
    data += count;
    size -= count;
  }
}

/**
 * 保存した PCM を再生キューに送り直し、再生終了まで待つ。キャッシュが空の場合は false を返す。
 */
bool PcmReplayBuffer::play() const {
  if (!first) {
    Serial.println("No cached reply to replay.");
    return false;
  }

  Serial.println("Playing cached TTS audio.");
  // 受信時と同じ再生経路で音量を適用する。
  PcmStream stream;
  for (const Chunk* chunk = first; chunk; chunk = chunk->next) {
    if (!stream.write(chunk->data, chunk->used)) {
      return stream.finish(false);
    }
  }
  return stream.finish(true);
}

/**
 * キューの PCM に音量を適用して I²S に出力し、終端ブロックの処理後に再生の成否を通知する。
 * 同じ再生経路でストリーミング音声とキャッシュ音声を扱う。
 */
void playerTask(void*) {
  AudioBlock block;
  bool playing = false;
  bool success = true;

  while (true) {
    xQueueReceive(audioQueue, &block, portMAX_DELAY);
    if (block.bytes == 0) {
      playbackOk = playing && success;
      if (playbackOk && playbackDrainTicks) {
        // I2S.write の完了時点では DMA に残っている音声がある。
        vTaskDelay(playbackDrainTicks);
      }
      playing = false;
      // 次の再生に前回の成功・失敗を持ち越さない。
      success = true;
      // 最終ブロックの再生が終わったときに 1 回だけ表示する。
      Serial.printf("Stack free: player=%u bytes\n",
                    (unsigned)uxTaskGetStackHighWaterMark(nullptr));
      xSemaphoreGive(playbackDone);
      continue;
    }
    // 先頭の PCM が到着した時点で待機表示から再生表示へ切り替える。
    if (!playing) {
      playing = true;
      setAudioState(AudioState::PLAYING);
      notifyToLed(LED_PLAYING);
      Serial.println("TTS playback started.");
    }
    if (!success) {
      // 書き込み失敗後もキューを消費し、受信側が終了できるようにする。
      continue;
    }

    // 再生中のボリューム操作を次のブロックへ反映する。
    const float gain = volumeGain();
    for (size_t i = 0; i < block.bytes / sizeof(int16_t); ++i) {
      block.samples[i] = static_cast<int16_t>(block.samples[i] * gain);
    }
    auto* bytes = reinterpret_cast<uint8_t*>(block.samples);
    size_t offset = 0;
    // I2S の部分書き込みが発生した場合は、未送信分から再開する。
    while (offset < block.bytes) {
      const size_t written = speaker.write(bytes + offset, block.bytes - offset);
      if (written == 0 || written % sizeof(int16_t) != 0) {
        Serial.println("Speaker I2S write failed.");
        success = false;
        break;
      }
      offset += written;
    }
  }
}
