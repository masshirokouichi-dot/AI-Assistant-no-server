#pragma once

#include <Arduino.h>
#include <esp_camera.h>

/**
 * 内蔵カメラを JPEG 撮影用に初期化する。成功時に true を返す。
 */
bool cameraInit();
