#include "global.h"

TaskHandle_t ledTaskHandle;
TaskHandle_t wifiTaskHandle;
TaskHandle_t httpTaskHandle;
TaskHandle_t stackCheckHandle;
TaskHandle_t playerTaskHandle;
TaskHandle_t microTaskHandle;

// 起動直後は待機状態で、最初のボタン操作を受け付ける。
AudioState audioState = AudioState::IDLE;
portMUX_TYPE audioStateMux = portMUX_INITIALIZER_UNLOCKED;

void setAudioState(AudioState state) {
  // 状態の遷移中にボタン割り込みが値を読まないようにする。
  portENTER_CRITICAL(&audioStateMux);
  audioState = state;
  portEXIT_CRITICAL(&audioStateMux);
}

void notifyToLed(LedStatus status) {
  // 表示の更新は LED タスクに任せ、通知が重なった場合は新しい状態を使う。
  xTaskNotify(ledTaskHandle, status, eSetValueWithOverwrite);
}
