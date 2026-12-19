#include "ledTask.h"
#include "../../config.h"
#include "../global/global.h"

#include <atomic>

namespace {
// 点滅時間はタスクの待機と同じティック単位で管理する。
constexpr TickType_t wifiBlinkPhaseTicks = pdMS_TO_TICKS(1000);
constexpr TickType_t recordingRampTicks = pdMS_TO_TICKS(1000);
constexpr TickType_t warningTicks = pdMS_TO_TICKS(3000);

// Wi-Fi タスクが接続状態を更新し、LED タスクだけが RGB LED を操作する。
std::atomic<WifiLedState> wifiLedState{WifiLedState::normal};
}

/**
 * Wi-Fi の表示状態を共有値へ反映し、状態が変わった場合だけ LED タスクを起こす。
 */
void setWifiLedState(WifiLedState state) {
  // 同じ接続状態が続く間は、点滅のタイマーを起こし直さない。
  if (wifiLedState.load() == state) {
    return;
  }
  wifiLedState.store(state);
  // 通常表示の通知値を上書きせず、LED タスクを起こす。
  xTaskNotify(ledTaskHandle, 0, eNoAction);
}

/**
 * RGB LED を操作し、Wi-Fi、録音、再生、モデル切り替えの表示を通知と点灯時間に従って切り替える。
 * 通知待ちの時間は、次に色や明るさを変更する時刻に合わせる。
 */
void ledTask(void* pvParameters) {
  LedStatus status = LED_OFF;
  TickType_t statusStartedAt = 0;
  TickType_t wifiBlinkStartedAt = 0;
  TickType_t waitTicks = portMAX_DELAY;
  WifiLedState displayedWifiState = WifiLedState::normal;

  while (true) {
    uint32_t nextStatus;
    const bool notified = xTaskNotifyWait(0, UINT32_MAX, &nextStatus, waitTicks) == pdTRUE;
    const TickType_t now = xTaskGetTickCount();
    // 通知値 0 は起床にだけ使い、受信した通常表示は Wi-Fi の点滅中も記録する。
    if (notified && nextStatus != 0) {
      status = static_cast<LedStatus>(nextStatus);
      statusStartedAt = now;
    }

    const WifiLedState currentWifiState = wifiLedState.load();
    if (currentWifiState != displayedWifiState) {
      // 赤と青を切り替えるときは点灯から始める。
      wifiBlinkStartedAt = now;
      displayedWifiState = currentWifiState;
    }
    if (status == MODEL_SWITCH_SUCCEEDED || status == MODEL_SWITCH_FAILED) {
      // Wi-Fi 切断時も切り替え結果を優先してから通常の表示へ戻す。
      const TickType_t elapsed = now - statusStartedAt;
      const bool success = status == MODEL_SWITCH_SUCCEEDED;
      const TickType_t duration = pdMS_TO_TICKS(modelSwitchResultMs(success));
      if (elapsed < duration) {
        rgbLedWrite(RGBLedPin, success ? 0 : 255, success ? 255 : 0, 0);
        waitTicks = duration - elapsed;
        continue;
      }
      status = LED_OFF;
      // 切り替え結果の点灯と Wi-Fi の点灯が続かないよう、消灯から再開する。
      wifiBlinkStartedAt = now - wifiBlinkPhaseTicks;
    }

    // モデル切り替え中は結果が出るまで青色の待機表示を優先する。
    if (currentWifiState != WifiLedState::normal && status != MODEL_SWITCH_WAITING) {
      // 別の表示通知が届いても、同じ色の点滅周期を維持する。
      const bool provisioning = currentWifiState == WifiLedState::provisioning;
      const TickType_t cycleTicks = 2 * wifiBlinkPhaseTicks;
      const TickType_t phase = (now - wifiBlinkStartedAt) % cycleTicks;
      const bool lit = phase < wifiBlinkPhaseTicks;
      const uint8_t brightness = lit ? 255 : 0;
      rgbLedWrite(RGBLedPin, provisioning ? 0 : brightness, 0, provisioning ? brightness : 0);
      waitTicks = (lit ? wifiBlinkPhaseTicks : cycleTicks) - phase;
      continue;
    }

    // Wi-Fi の点滅が終わったら最後に受け取った通常表示へ戻る。
    waitTicks = portMAX_DELAY;

    switch (status) {
      case LED_RECORDING: {
        // 1 秒で明るくし、次の 1 秒で暗くする。
        const TickType_t cycleTicks = 2 * recordingRampTicks;
        const TickType_t phase = (now - statusStartedAt) % cycleTicks;
        const TickType_t ramp = phase <= recordingRampTicks ? phase : cycleTicks - phase;
        const uint8_t brightness = (255 * ramp) / recordingRampTicks;
        rgbLedWrite(RGBLedPin, brightness, 0, brightness);
        waitTicks = pdMS_TO_TICKS(20);
        break;
      }

      case MODEL_SWITCH_WAITING:
      case HTTP_WAITING:
        // 切り替え結果または最初の音声ブロックを待つ間は青色を維持する。
        rgbLedWrite(RGBLedPin, 0, 0, 255);
        break;

      case LED_PLAYING:
        // 再生終了の通知が来るまでは緑色を維持する。
        rgbLedWrite(RGBLedPin, 0, 255, 0);
        break;

      case HTTP_WARNING:
      case HTTP_FAILED: {
        // Wi-Fi の点滅中に表示時間が経過した場合は、終了後に再表示しない。
        const TickType_t elapsed = now - statusStartedAt;
        if (elapsed < warningTicks) {
          rgbLedWrite(RGBLedPin, 255, status == HTTP_WARNING ? 255 : 0, 0);
          waitTicks = warningTicks - elapsed;
        } else {
          status = LED_OFF;
          rgbLedWrite(RGBLedPin, 0, 0, 0);
        }
        break;
      }

      case MODEL_SWITCH_SUCCEEDED:
      case MODEL_SWITCH_FAILED:
      case LED_OFF:
        rgbLedWrite(RGBLedPin, 0, 0, 0);
        break;
    }
  }
}
