#include "stackCheckTask.h"
#include "../global/global.h"

// 診断ボタンに専用のデバウンスを使い、録音ボタンと干渉させない。
void IRAM_ATTR stackCheckButton() {
  static unsigned long lastPress;
  const unsigned long now = millis();
  if (now - lastPress < debounceInterval) {
    return;
  }
  lastPress = now;

  BaseType_t woken = pdFALSE;
  vTaskNotifyGiveFromISR(stackCheckHandle, &woken);
  if (woken) {
    portYIELD_FROM_ISR();
  }
}

void stackCheckTask(void*) {
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    Serial.printf("Stack free: mic=%u http=%u player=%u bytes\n",
                  (unsigned)uxTaskGetStackHighWaterMark(microTaskHandle),
                  (unsigned)uxTaskGetStackHighWaterMark(httpTaskHandle),
                  (unsigned)uxTaskGetStackHighWaterMark(playerTaskHandle));
    Serial.printf("Heap free: %u bytes, PSRAM free: %u bytes\n",
                  (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram());
    Serial.printf("Heap min free: %u bytes, PSRAM min free: %u bytes\n",
                  (unsigned)ESP.getMinFreeHeap(),
                  (unsigned)ESP.getMinFreePsram());        
  }
}
