#include "wifiTask.h"
#include "../../config.h"

void wifiTask(void*) {
  if (wifiSsid[0] == '\0') {
    Serial.println("Configure Wi-Fi and API keys in secrets.h.");
    vTaskDelete(nullptr);
    return;
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(wifiSsid, wifiPassword);
  bool connected = false;

  while (true) {
    const bool online = WiFi.status() == WL_CONNECTED;
    if (online && !connected) {
      Serial.print("Wi-Fi connected: ");
      Serial.println(WiFi.localIP());
    } else if (!online && connected) {
      Serial.println("Wi-Fi disconnected.");
    }
    connected = online;
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
