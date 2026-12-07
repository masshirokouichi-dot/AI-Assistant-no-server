#include "ledTask.h"
#include "../../config.h"
#include "../global/global.h"


void ledTask(void* pvParameters) {
  // 録音表示とエラー表示にだけ時間に応じた更新が必要。
  bool recording = false;
  uint32_t recordingStartMs = 0;
  TickType_t waitTicks = portMAX_DELAY;

  while (1) {
    uint32_t status;

    if (xTaskNotifyWait(
          0,
          0,
          &status,
          waitTicks
        ) == pdTRUE) {
      // 新しい状態を受け取ったら、前の表示用タイマーを解除する。
      recording = false;
      waitTicks = portMAX_DELAY;

      switch (status) {
        case LED_RECORDING:
          recording = true;
          recordingStartMs = millis();
          waitTicks = pdMS_TO_TICKS(20);
          break;

        // 最初の音声ブロックを再生タスクが受け取るまで待機表示を維持する。
        case HTTP_WAITING:
          rgbLedWrite(RGBLedPin, 0, 0, 255);  // 青
          break;

        case LED_PLAYING:
          // 再生終了の通知が来るまで緑色を維持する。
          rgbLedWrite(RGBLedPin, 0, 255, 0);
          break;

        case LED_OFF:
          rgbLedWrite(RGBLedPin, 0, 0, 0);
          break;

        case HTTP_WARNING:
          rgbLedWrite(RGBLedPin, 255, 255, 0);  // 黄
          waitTicks = pdMS_TO_TICKS(3000);
          break;

        default:
          rgbLedWrite(RGBLedPin, 255, 0, 0);  // 赤
          waitTicks = pdMS_TO_TICKS(3000);
          break;
      }
    }
    else if (!recording) {
      // 表示時間が過ぎたら消灯する。
      rgbLedWrite(RGBLedPin, 0, 0, 0);
      waitTicks = portMAX_DELAY;
    }

    if (recording) {
      // 0%から100%まで1秒かけて明るくし、次の1秒で0%に戻す。
      const uint32_t phase =
          (millis() - recordingStartMs) % 2000;
      const uint32_t ramp =
          phase <= 1000 ? phase : 2000 - phase;
      const uint8_t brightness =
          (255 * ramp) / 1000;

      rgbLedWrite(RGBLedPin, brightness, 0, brightness);
    }
  }
}
