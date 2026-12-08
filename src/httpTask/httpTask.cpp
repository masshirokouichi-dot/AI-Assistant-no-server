#include "httpTask.h"
#include "../../config.h"
#include "../camera/camera.h"
#include "../doubao/doubao.h"
#include "../global/global.h"
#include "../microTask/microTask.h"

#include <Preferences.h>
#include <WiFi.h>
#include <utility>

namespace {
// 問いかけと再生の通知を同じタスクで処理する。
constexpr uint32_t askCommand = 1U << 0;
constexpr uint32_t replayCommand = 1U << 1;

void IRAM_ATTR handleButton(uint32_t command, unsigned long& lastPress) {
  const unsigned long now = millis();
  // ボタンが短時間に複数回反応しても、一度の操作として扱う。
  if (lastPress && now - lastPress < debounceInterval) {
    return;
  }
  lastPress = now;

  TaskHandle_t target = nullptr;
  uint32_t notification = command;
  portENTER_CRITICAL_ISR(&audioStateMux);
  if (audioState == AudioState::IDLE) {
    // 同じ処理に二重で入らないよう、通知より先にラウンドを確保する。
    audioState = AudioState::HTTP;
    target = httpTaskHandle;
  } else if (audioState == AudioState::RECORDING && command == askCommand) {
    // 録音中の問いかけボタンは、同じターンの録音を止める。
    target = microTaskHandle;
    notification = stopRecording;
  }
  portEXIT_CRITICAL_ISR(&audioStateMux);

  if (target) {
    BaseType_t woken = pdFALSE;
    xTaskNotifyFromISR(target, notification, eSetBits, &woken);
    if (woken) {
      portYIELD_FROM_ISR();
    }
  }
}

void loadConversation(Preferences& nvs, String& id) {
  const String saved = nvs.getString("conversation", "");
  // モデルを変更した場合は別の会話として開始する。
  const int modelEnd = saved.indexOf('\n');
  if (modelEnd < 0 || saved.substring(0, modelEnd) != doubaoModel) {
    return;
  }

  // 旧版の「モデル名、期限、ID」からも ID を引き継ぐ。
  const int legacyExpiryEnd = saved.indexOf('\n', modelEnd + 1);
  id = saved.substring((legacyExpiryEnd < 0 ? modelEnd : legacyExpiryEnd) + 1);
}

void saveConversation(Preferences& nvs, const String& id) {
  // モデル名と ID を 1 項目にまとめ、電源断時にも組を入れ替えない。
  String saved = doubaoModel;
  if (!saved.concat('\n') || !saved.concat(id) ||
      nvs.putString("conversation", saved) != saved.length()) {
    Serial.println("Could not save the conversation ID to NVS.");
  }
}

bool askDoubao(Preferences& nvs, bool persistent, String& previousId, String& lastAnswer) {
  // 撮影と録音を行うターンでは、撮影に成功したときだけ録音へ進む。
  if (!cameraInit()) {
    return false;
  }

  // 露出が安定してから、元のプロジェクトと同じように 1 枚を残す。
  for (int i = 0; i < 3; ++i) {
    if (auto* frame = esp_camera_fb_get()) {
      esp_camera_fb_return(frame);
    }
  }
  auto* image = esp_camera_fb_get();
  if (!image) {
    Serial.println("Capture failed.");
    esp_camera_deinit();
    return false;
  }

  // 撮影が完了したことを、録音開始の前にシリアルへ記録する。
  Serial.printf("Photo: %ux%u, %u bytes\n",
                (unsigned)image->width, (unsigned)image->height, (unsigned)image->len);
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Wi-Fi disconnected before recording.");
    esp_camera_fb_return(image);
    esp_camera_deinit();
    return false;
  }

  // 写真を撮ってから録音を開始し、次の押下による録音終了を待つ。
  xTaskNotify(microTaskHandle, startRecording, eSetBits);
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

  DoubaoReply reply;
  bool success = false;
  // 送信できる録音と接続を確認してから待機表示を始める。
  if (!recordedBytes || WiFi.status() != WL_CONNECTED) {
    Serial.println("Wi-Fi disconnected or recording is empty.");
  } else if (!doubaoApiKey[0] || !doubaoTtsApiKey[0]) {
    Serial.println("Configure the Doubao API keys in secrets.h.");
  } else {
    notifyToLed(HTTP_WAITING);
    // 青色は録音中ではなく、回答音声を待つ段階に対応する。
    Serial.println("Sending photo and recording to Doubao...");
    // 履歴の有効期限は方舟が判定する。前回 ID が拒否された場合だけ新しく始める。
    bool previousIdInvalid;
    success = requestDoubaoReply(image->buf, image->len, recordedPcm, recordedBytes, previousId,
                                 reply, previousIdInvalid);
    if (previousIdInvalid) {
      Serial.println("Previous Ark response ID is unavailable; starting a new conversation.");
      previousId = "";
      if (persistent) {
        nvs.remove("conversation");
      }
      success = requestDoubaoReply(image->buf, image->len, recordedPcm, recordedBytes, previousId,
                                   reply, previousIdInvalid);
    }
  }

  // 音声合成に入る前に、録音メモリと撮影フレームを返却する。
  esp_camera_fb_return(image);
  esp_camera_deinit();
  free(recordedPcm);
  recordedPcm = nullptr;
  recordedBytes = 0;

  if (!success) {
    return false;
  }
  // 音声合成が失敗しても、方舟で成功した対話の ID は更新する。
  previousId = reply.id;
  if (persistent) {
    saveConversation(nvs, previousId);
  }
  lastAnswer = std::move(reply.text);
  // 音声合成を始める前に、TTS へ送る回答テキストを表示する。
  Serial.println("Doubao reply received. Sending text to TTS...");
  Serial.println(lastAnswer);
  return streamDoubaoSpeech(lastAnswer);
}
}

void IRAM_ATTR startButton() {
  static unsigned long lastPress;
  handleButton(askCommand, lastPress);
}

void IRAM_ATTR playerButton() {
  static unsigned long lastPress;
  handleButton(replayCommand, lastPress);
}

void httpTask(void*) {
  Preferences nvs;
  const bool persistent = nvs.begin("doubao", false);
  String previousId;
  String lastAnswer;
  if (persistent) {
    loadConversation(nvs, previousId);
  }

  while (true) {
    uint32_t command;
    xTaskNotifyWait(0, UINT32_MAX, &command, portMAX_DELAY);
    const bool replay = command == replayCommand;
    bool success = false;
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("Wi-Fi is not connected.");
    } else if (!replay) {
      success = askDoubao(nvs, persistent, previousId, lastAnswer);
    } else if (!doubaoTtsApiKey[0]) {
      Serial.println("Configure the Doubao TTS API key in secrets.h.");
    } else if (!lastAnswer.length()) {
      Serial.println("No reply to replay yet.");
    } else {
      notifyToLed(HTTP_WAITING);
      // 再生ボタンは前回のテキストだけを再合成し、対話履歴にターンを追加しない。
      success = streamDoubaoSpeech(lastAnswer);
    }
    // 成功時は再生タスクの終了通知を受け取ってから消灯する。
    // エラー時の赤色表示は LED タスク側のタイマーで終了する。
    notifyToLed(success ? LED_OFF : HTTP_FAILED);
    // 処理が終わったら次のボタン操作を受け付ける。
    setAudioState(AudioState::IDLE);
  }
}
