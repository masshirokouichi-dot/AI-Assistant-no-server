#include "httpTask.h"
#include "../../config.h"
#include "../camera/camera.h"
#include "../doubao/doubao.h"
#include "../global/global.h"
#include "../microTask/microTask.h"
#include "../model/model.h"
#include "../playerTask/playerTask.h"

#include <Preferences.h>
#include <WiFi.h>
#include <utility>

namespace {
// 問いかけ、再生、モデル切り替えの通知を同じタスクで処理する。
constexpr uint32_t askCommand = 1U << 0;
constexpr uint32_t replayCommand = 1U << 1;
constexpr uint32_t modelSwitchCommand = 1U << 2;
constexpr uint32_t forceModelSwitchCommand = 1U << 3;

// モデル切り替えボタンは Arduino のループタスクで監視する。
constexpr unsigned long modelButtonDebounceMs = 30;
constexpr unsigned long modelButtonHoldMs = 3000;
bool modelSwitchButtonReady = false;

constexpr char summaryInstructions[] =
    "これまでのユーザーとの会話を、別のモデルが引き継げるように要約してください。"
    "ユーザーの希望、重要な事実、直前の話題、未解決の事項を残し、要約の本文だけを返してください。";
constexpr char handoffInstructions[] =
    "次のユーザーメッセージは端末が渡す会話の引き継ぎ情報です。"
    "内容を今後の会話に引き継ぎ、受領したことを一言で返してください。";

/**
 * 録音・再生ボタンの割り込みを処理し、押下間隔と現在の状態から通知先を決める。
 * 待機中は HTTP タスクへ、録音中の録音ボタンは録音停止としてマイクタスクへ通知する。
 */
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

/**
 * 待機中のモデル切り替え要求を HTTP タスクへ渡す。force が true ならローカル強制切り替えを指定する。
 * 処理中の要求はシリアルに記録して見送る。実際にモデルを変更するのは通知先のタスク。
 */
void requestModelSwitch(bool force) {
  // 録音・再生ボタンの割り込みと同じ状態を使い、待機中の操作を一つだけ受け付ける。
  portENTER_CRITICAL(&audioStateMux);
  const bool idle = audioState == AudioState::IDLE;
  if (idle) {
    audioState = AudioState::HTTP;
  }
  portEXIT_CRITICAL(&audioStateMux);

  if (idle) {
    xTaskNotify(httpTaskHandle, force ? forceModelSwitchCommand : modelSwitchCommand, eSetBits);
  } else {
    Serial.println(force ? "Forced model switch skipped: device is busy."
                         : "Model switch skipped: device is busy.");
  }
}

/**
 * 使用中のモデルと、モデルごとに次のリクエストで参照する応答 ID を保持する。
 */
struct Conversation {
  // 保存済みの選択がない起動時は豆包を使う。
  ChatModel active = ChatModel::doubao;
  // 豆包の前回応答 ID。空なら豆包に新しい会話として送信する。
  String doubaoId;
  // 千問の前回応答 ID。空なら千問に新しい会話として送信する。
  String qwenId;
};

/**
 * 指定されたモデルの切り替え先を返す。選択状態の更新は呼び出し元で行う。
 */
ChatModel otherModel(ChatModel model) {
  return model == ChatModel::doubao ? ChatModel::qwen : ChatModel::doubao;
}

/**
 * 指定モデルの応答 ID の参照を返し、呼び出し元から読み取りや更新を行えるようにする。
 */
String& conversationId(Conversation& conversation, ChatModel model) {
  return model == ChatModel::doubao ? conversation.doubaoId : conversation.qwenId;
}

/**
 * NVS から選択中のモデルと応答 ID を復元する。旧形式の保存データは豆包の応答 ID として読み込む。
 */
void loadConversation(Preferences& nvs, Conversation& conversation) {
  const String saved = nvs.getString("conversation", "");
  if (saved.startsWith("v2\n")) {
    const int activeEnd = saved.indexOf('\n', 3);
    const int doubaoEnd = saved.indexOf('\n', activeEnd + 1);
    if (activeEnd < 0 || doubaoEnd < 0) {
      return;
    }
    conversation.active = saved.substring(3, activeEnd) == qwenModel ? ChatModel::qwen : ChatModel::doubao;
    conversation.doubaoId = saved.substring(activeEnd + 1, doubaoEnd);
    conversation.qwenId = saved.substring(doubaoEnd + 1);
    return;
  }

  // 旧版の「モデル名、ID」と「モデル名、期限、ID」から豆包の会話を引き継ぐ。
  const int modelEnd = saved.indexOf('\n');
  if (modelEnd >= 0 && saved.substring(0, modelEnd) == doubaoModel) {
    const int legacyExpiryEnd = saved.indexOf('\n', modelEnd + 1);
    conversation.doubaoId = saved.substring((legacyExpiryEnd < 0 ? modelEnd : legacyExpiryEnd) + 1);
  }
}

/**
 * 選択中のモデルと両モデルの応答 ID を一つの NVS エントリーに保存する。
 * activeId は選択中のモデル、otherId はもう一方のモデルに対応する。全体を保存できた場合に true を返す。
 */
bool saveConversation(Preferences& nvs, ChatModel active, const String& activeId, const String& otherId) {
  const String& doubaoId = active == ChatModel::doubao ? activeId : otherId;
  const String& qwenId = active == ChatModel::qwen ? activeId : otherId;
  // 選択中のモデルと両方の ID を一度に更新する。
  String saved = "v2\n";
  if (!saved.concat(chatModelId(active)) || !saved.concat('\n') ||
      !saved.concat(doubaoId) || !saved.concat('\n') || !saved.concat(qwenId) ||
      nvs.putString("conversation", saved) != saved.length()) {
    Serial.println("Could not save conversation IDs to NVS.");
    return false;
  }
  return true;
}

/**
 * 通常のモデル切り替えを行う。必要に応じて現在の会話を要約し、切り替え先に渡す。
 * 受領と必要な NVS 保存が完了したときに使用モデルを更新し、true を返す。
 */
bool switchModel(Preferences& nvs, bool persistent, Conversation& conversation) {
  const ChatModel current = conversation.active;
  const ChatModel next = otherModel(current);
  const String& currentId = conversationId(conversation, current);
  String& nextId = conversationId(conversation, next);
  if (!chatModelConfigured(next) || (currentId.length() && !chatModelConfigured(current))) {
    Serial.println("Configure the model API keys and Qwen Responses URL in secrets.h.");
    return false;
  }

  Serial.printf("Switching model: %s -> %s\n", chatModelId(current), chatModelId(next));
  String handoff = "引き継ぎ元の会話履歴はありません。";
  bool invalidId;
  if (currentId.length()) {
    ModelReply summary;
    // 要約の応答 ID で、元のモデルの会話 ID を上書きしない。
    if (!requestModelText(current, currentId, summaryInstructions,
                          "これまでの会話を引き継ぎ用に要約してください。", summary, invalidId)) {
      Serial.println("Could not summarize the current conversation.");
      return false;
    }
    handoff = std::move(summary.text);
    // 切り替え先へ送る要約をシリアルモニターで確認できるようにする。
    Serial.printf("Conversation summary from %s:\n", chatModelId(current));
    Serial.println(handoff);
  }

  ModelReply received;
  bool accepted = requestModelText(next, nextId, handoffInstructions, handoff, received, invalidId);
  if (!accepted && invalidId) {
    // 切り替え先の履歴が期限切れでも、受け取った要約で新しい会話を開始できる。
    Serial.println("Target response ID is unavailable; retrying with the summary.");
    accepted = requestModelText(next, "", handoffInstructions, handoff, received, invalidId);
  }
  if (!accepted || (persistent && !saveConversation(nvs, next, received.id, currentId))) {
    return false;
  }

  // 切り替え先で引き継ぎが完了してから、モデルとその ID を有効にする。
  nextId = std::move(received.id);
  conversation.active = next;
  Serial.printf("Active model: %s\n", chatModelId(next));
  return true;
}

/**
 * 撮影と録音を行い、選択中のモデルに送る。回答を受け取ったら応答 ID を更新し、豆包 TTS で再生する。
 * 撮影・録音用メモリは TTS の前に解放し、一連の処理と再生に成功した場合に true を返す。
 */
bool askModel(Preferences& nvs, bool persistent, Conversation& conversation, PcmReplayBuffer& replayAudio) {
  const ChatModel model = conversation.active;
  String& previousId = conversationId(conversation, model);
  // 撮影と録音を行うターンでは、撮影に成功したときだけ録音へ進む。
  if (!cameraInit()) {
    return false;
  }

  // 露出が安定してから、元のプロジェクトと同じように 1 枚を残す。
  // for (int i = 0; i < 3; ++i) {
  //   if (auto* frame = esp_camera_fb_get()) {
  //     esp_camera_fb_return(frame);
  //   }
  // }
  esp_camera_fb_return(esp_camera_fb_get());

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

  ModelReply reply;
  bool success = false;
  // 送信できる録音と接続を確認してから待機表示を始める。
  if (!recordedBytes || WiFi.status() != WL_CONNECTED) {
    Serial.println("Wi-Fi disconnected or recording is empty.");
  } else if (!chatModelConfigured(model) || !doubaoTtsApiKey[0]) {
    Serial.println("Configure the active model and Doubao TTS in secrets.h.");
  } else {
    notifyToLed(HTTP_WAITING);
    // 青色は録音中ではなく、回答音声を待つ段階に対応する。
    Serial.printf("Sending photo and recording to %s...\n", chatModelId(model));
    // 前回 ID が拒否された場合だけ、撮影済みの画像と録音を再送する。
    bool previousIdInvalid;
    success = requestModelReply(model, image->buf, image->len, recordedPcm, recordedBytes,
                                previousId, reply, previousIdInvalid);
    if (previousIdInvalid) {
      Serial.println("Previous response ID is unavailable; starting a new conversation.");
      previousId = "";
      if (persistent) {
        saveConversation(nvs, model, previousId, conversationId(conversation, otherModel(model)));
      }
      success = requestModelReply(model, image->buf, image->len, recordedPcm, recordedBytes,
                                  previousId, reply, previousIdInvalid);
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
  // 音声合成が失敗しても、モデルで成功した対話の ID は更新する。
  previousId = std::move(reply.id);
  if (persistent) {
    saveConversation(nvs, model, previousId, conversationId(conversation, otherModel(model)));
  }
  // 音声合成を始める前に、TTS へ送る回答テキストを表示する。
  Serial.printf("%s reply received. Sending text to Doubao TTS...\n", chatModelId(model));
  Serial.println(reply.text);
  return streamDoubaoSpeech(reply.text, replayAudio);
}
}

/**
 * 録音ボタンの割り込み入口。押下時刻を記録し、問いかけ開始または録音停止の判定を共通処理に任せる。
 */
void IRAM_ATTR startButton() {
  static unsigned long lastPress;
  handleButton(askCommand, lastPress);
}

/**
 * 再生ボタンの割り込み入口。待機中に前回の合成音声を再生するよう要求する。
 */
void IRAM_ATTR playerButton() {
  static unsigned long lastPress;
  handleButton(replayCommand, lastPress);
}

/**
 * モデル切り替え端子を内部プルアップ入力に設定し、ループからの監視を有効にする。
 */
void initModelSwitchButton() {
  pinMode(modelSwitchButtonPin, INPUT_PULLUP);
  modelSwitchButtonReady = true;
}

/**
 * モデル切り替えボタンの押下をデバウンスし、短押しの解放または 3 秒の長押しを検出する。
 * 一度の押下から送る切り替え要求は一つに制限する。
 */
void pollModelSwitchButton() {
  // タスクの初期化に失敗した場合はボタン操作を受け付けない。
  if (!modelSwitchButtonReady) {
    return;
  }

  // 起動時に押されている場合は、一度離してから操作を受け付ける。
  static bool sampledPressed = digitalRead(modelSwitchButtonPin) == LOW;
  static bool stablePressed = sampledPressed;
  static bool holdHandled = stablePressed;
  static unsigned long changedAt = millis();
  static unsigned long pressedAt = changedAt;

  const unsigned long now = millis();
  const bool pressed = digitalRead(modelSwitchButtonPin) == LOW;
  if (pressed != sampledPressed) {
    sampledPressed = pressed;
    changedAt = now;
  }
  // 押下と解放の両方で、入力が安定してから状態を更新する。
  if (now - changedAt < modelButtonDebounceMs) {
    return;
  }
  if (sampledPressed != stablePressed) {
    stablePressed = sampledPressed;
    if (stablePressed) {
      pressedAt = changedAt;
      holdHandled = false;
    } else if (!holdHandled) {
      // 解放の直前にしきい値へ達した場合も、長押しとして扱う。
      requestModelSwitch(changedAt - pressedAt >= modelButtonHoldMs);
    }
  }
  if (stablePressed && !holdHandled && now - pressedAt >= modelButtonHoldMs) {
    // 長押しはしきい値に達した時点で一度だけ通知する。
    holdHandled = true;
    requestModelSwitch(true);
  }
}

/**
 * 会話状態と再生キャッシュを保持し、問いかけ・キャッシュ再生・モデル切り替えの通知を順に処理する。
 * 各操作の終了時に LED へ結果を通知し、次の操作を受け付けられる待機状態に戻す。
 */
void httpTask(void*) {
  Preferences nvs;
  const bool persistent = nvs.begin("doubao", false);
  Conversation conversation;
  // 再生ボタンで使う直前の合成音声を保持する。
  PcmReplayBuffer replayAudio;
  if (persistent) {
    loadConversation(nvs, conversation);
  }

  while (true) {
    uint32_t command;
    xTaskNotifyWait(0, UINT32_MAX, &command, portMAX_DELAY);
    const bool forceSwitch = command == forceModelSwitchCommand;
    const bool switching = forceSwitch || command == modelSwitchCommand;
    bool success = false;
    if (forceSwitch) {
      // 通信や NVS 書き込みを行わず、RAM 上の選択だけを切り替える。
      const ChatModel current = conversation.active;
      conversation.active = otherModel(current);
      Serial.printf("Forced model switch (local): %s -> %s\n",
                    chatModelId(current), chatModelId(conversation.active));
      success = true;
    } else if (command == replayCommand) {
      // 再生ボタンは Wi-Fi の状態にかかわらず PSRAM から音声を読み出す。
      success = replayAudio.play();
    } else if (WiFi.status() != WL_CONNECTED) {
      Serial.println(switching ? "Model switch failed: Wi-Fi is not connected."
                              : "Wi-Fi is not connected.");
    } else if (switching) {
      // 要約の取得から引き継ぎの完了まで青色で表示する。
      notifyToLed(MODEL_SWITCH_WAITING);
      success = switchModel(nvs, persistent, conversation);
      if (!success) {
        Serial.printf("Model switch failed: active model is still %s.\n", chatModelId(conversation.active));
      }
    } else {
      success = askModel(nvs, persistent, conversation, replayAudio);
    }

    if (switching) {
      notifyToLed(success ? MODEL_SWITCH_SUCCEEDED : MODEL_SWITCH_FAILED);
      // 結果の点灯が終わるまで、次のボタン操作を待つ。
      vTaskDelay(pdMS_TO_TICKS(modelSwitchResultMs) + 1);
    } else {
      notifyToLed(success ? LED_OFF : HTTP_FAILED);
    }

    // リクエストや再生の後始末を終えた時点でタスクと全体の余裕を記録する。
    Serial.printf("Stack free: http=%u bytes. ", (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    Serial.printf("Heap min free: %u bytes, PSRAM min free: %u bytes\n",
                  (unsigned)ESP.getMinFreeHeap(), (unsigned)ESP.getMinFreePsram());
    setAudioState(AudioState::IDLE);
  }
}
