#pragma once

#include <Arduino.h>

// 各タスクが通知先として使うハンドル。
extern TaskHandle_t ledTaskHandle;
extern TaskHandle_t wifiTaskHandle;
extern TaskHandle_t httpTaskHandle;
extern TaskHandle_t playerTaskHandle;
extern TaskHandle_t microTaskHandle;

// 各ボタンで共通のチャタリング防止間隔。
constexpr unsigned long debounceInterval = 500;

/**
 * モデル切り替え結果の点灯時間をミリ秒で返す。
 */
constexpr uint32_t modelSwitchResultMs(bool success) {
  return success ? 1000 : 3000;
}

/**
 * LED タスクへ渡す表示状態。
 */
enum LedStatus : uint32_t {
  // 通知値 0 は表示状態を変えずに LED タスクを起こすときに使う。
  HTTP_WAITING = 1,
  LED_PLAYING,
  HTTP_WARNING,
  HTTP_FAILED,
  LED_RECORDING,
  LED_OFF,
  MODEL_SWITCH_WAITING,
  MODEL_SWITCH_SUCCEEDED,
  MODEL_SWITCH_FAILED
};

/**
 * ボタン割り込みからも参照する録音・通信・再生の進行状態。
 */
enum class AudioState : uint8_t {
  IDLE,
  HTTP,
  RECORDING,
  PLAYING
};

// ボタン割り込みと各タスクが共有する処理状態。
extern AudioState audioState;
extern portMUX_TYPE audioStateMux;

/**
 * 割り込みとの競合を避けながら、端末の進行状態を更新する。
 */
void setAudioState(AudioState state);
/**
 * LED タスクが次に表示する状態を通知する。
 */
void notifyToLed(LedStatus status);
