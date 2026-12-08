#include "config.h"
#include "src/global/global.h"
#include "src/httpTask/httpTask.h"
#include "src/ledTask/ledTask.h"
#include "src/microTask/microTask.h"
#include "src/playerTask/playerTask.h"
#include "src/stackCheckTask/stackCheckTask.h"
#include "src/wifiTask/wifiTask.h"

void setup() {
  Serial.begin(115200);
  Serial.printf("Firmware version: %s\n", firmwareVersion);

  if (!psramFound() || !playerInit() || !microInit()) {
    Serial.println("Startup failed: check PSRAM and I2S settings.");
    return;
  }

  // すべての通知先が揃ってからボタンの割り込みを有効にする。
  if (xTaskCreatePinnedToCore(ledTask, "LED", 2048, nullptr, 1, &ledTaskHandle, 1) != pdPASS ||
      xTaskCreatePinnedToCore(playerTask, "Player", 4096, nullptr, 2, &playerTaskHandle, 1) != pdPASS ||
      xTaskCreatePinnedToCore(microTask, "Microphone", 4096, nullptr, 3, &microTaskHandle, 1) != pdPASS ||
      xTaskCreatePinnedToCore(httpTask, "Doubao", 10240, nullptr, 2, &httpTaskHandle, 1) != pdPASS ||
      xTaskCreatePinnedToCore(stackCheckTask, "StackCheck", 3072, nullptr, 1, &stackCheckHandle, 1) != pdPASS ||
      xTaskCreatePinnedToCore(wifiTask, "WiFi", 8192, nullptr, 3, &wifiTaskHandle, 0) != pdPASS) {
    Serial.println("Could not start all tasks.");
    return;
  }

  pinMode(startButtonPin, INPUT_PULLUP);
  pinMode(stackCheckButtonPin, INPUT_PULLUP);
  pinMode(playerButtonPin, INPUT_PULLUP);
  attachInterrupt(startButtonPin, startButton, FALLING);
  attachInterrupt(stackCheckButtonPin, stackCheckButton, FALLING);
  attachInterrupt(playerButtonPin, playerButton, FALLING);
}

void loop() {
  delay(1000);
}
