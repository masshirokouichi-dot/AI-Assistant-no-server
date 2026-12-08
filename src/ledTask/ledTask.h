#ifndef LED_TASK_H
#define LED_TASK_H

#include <Arduino.h>


void ledTask(void* pvParameters);

// Wi-Fi の状態に応じて、通常表示と赤・青の点滅を切り替える。
enum class WifiLedState : uint8_t {
  normal,
  connecting,
  provisioning
};

void setWifiLedState(WifiLedState state);


#endif