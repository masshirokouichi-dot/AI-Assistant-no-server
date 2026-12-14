#include "config.h"
#include "src/global/global.h"
#include "src/httpTask/httpTask.h"
#include "src/ledTask/ledTask.h"
#include "src/microTask/microTask.h"
#include "src/playerTask/playerTask.h"
#include "src/wifiTask/wifiTask.h"

/**
 * 起動時にシリアル、PSRAM、音声入出力を準備し、各 FreeRTOS タスクを生成する。
 * 通知先がそろってから外部ボタンの入力を有効にする。
 */
void setup() {
  Serial.begin(115200);
  Serial.printf("Firmware version: %s\n", firmwareVersion);

  // 画像と録音用の PSRAM を確認し、I²S の初期化が済んでからタスクを起動する。
  if (!psramFound() || !playerInit() || !microInit()) {
    Serial.println("Startup failed: check PSRAM and I2S settings.");
    return;
  }

  // すべての通知先が揃ってからボタン操作を有効にする。
  if (xTaskCreatePinnedToCore(ledTask, "LED", 2048, nullptr, 1, &ledTaskHandle, 1) != pdPASS ||
      xTaskCreatePinnedToCore(playerTask, "Player", 4096, nullptr, 2, &playerTaskHandle, 1) != pdPASS ||
      xTaskCreatePinnedToCore(microTask, "Microphone", 4096, nullptr, 3, &microTaskHandle, 1) != pdPASS ||
      xTaskCreatePinnedToCore(httpTask, "HTTP", 10240, nullptr, 2, &httpTaskHandle, 1) != pdPASS ||
      xTaskCreatePinnedToCore(wifiTask, "WiFi", 8192, nullptr, 3, &wifiTaskHandle, 0) != pdPASS) {
    Serial.println("Could not start all tasks.");
    return;
  }

  pinMode(startButtonPin, INPUT_PULLUP);
  pinMode(modelSwitchButtonPin, INPUT_PULLUP);
  pinMode(playerButtonPin, INPUT_PULLUP);
  attachInterrupt(startButtonPin, startButton, FALLING);
  attachInterrupt(modelSwitchButtonPin, modelSwitchButton, FALLING);
  attachInterrupt(playerButtonPin, playerButton, FALLING);
}

/**
 * 各処理を割り込みと FreeRTOS タスクに任せ、Arduino のループタスクを待機させる。
 */
void loop() {
  delay(10);
}
