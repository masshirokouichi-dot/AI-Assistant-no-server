#ifndef LED_TASK_H
#define LED_TASK_H

#include <Arduino.h>


/**
 * RGB LED を更新する FreeRTOS タスクの入口。
 */
void ledTask(void* pvParameters);

/**
 * Wi-Fi の状態に応じて、通常表示と赤・青の点滅を切り替える。
 */
enum class WifiLedState : uint8_t {
  normal,
  connecting,
  provisioning
};

/**
 * Wi-Fi の接続状況に応じた表示を LED タスクに伝える。
 */
void setWifiLedState(WifiLedState state);


#endif