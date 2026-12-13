#ifndef WIFI_TASK_H
#define WIFI_TASK_H

#include <Arduino.h>
#include <WiFi.h>

/**
 * 初回設定、再接続、BOOT 長押しによる再設定を担当するタスクの入口。
 */
void wifiTask(void* pvParameters);

#endif