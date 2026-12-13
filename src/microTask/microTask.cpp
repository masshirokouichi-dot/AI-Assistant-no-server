#include "microTask.h"
#include "../../config.h"
#include "../global/global.h"

#include <ESP_I2S.h>
#include <algorithm>

namespace {
// 録音側は I²S のポート 0 を使い、再生側とは別のポートで動かす。
I2SClass microphone(I2S_NUM_0);
}

int16_t* recordedPcm;
size_t recordedBytes;

/**
 * INMP441 のピンを割り当て、I²S の 32 bit 左スロットを録音入力として初期化する。
 */
bool microInit() {
  microphone.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);
  return microphone.begin(I2S_MODE_STD, recordingSampleRate,
                          I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO,
                          I2S_STD_SLOT_LEFT);
}

/**
 * 録音開始通知を待ち、停止通知または上限までマイクの入力を 16 bit PCM に変換して PSRAM に保存する。
 * 終了後は録音サイズを確定して HTTP タスクを起こし、録音バッファを引き渡す。
 */
void microTask(void*) {
  while (true) {
    uint32_t command;
    xTaskNotifyWait(0, UINT32_MAX, &command, portMAX_DELAY);
    if (!(command & startRecording)) {
      continue;
    }

    recordedPcm = static_cast<int16_t*>(ps_malloc(recordingBufferBytes));
    recordedBytes = 0;
    if (recordedPcm) {
      setAudioState(AudioState::RECORDING);
      notifyToLed(LED_RECORDING);
      Serial.println("Recording...");

      int32_t samples[32];
      size_t total = 0;
      while (total < maxRecordingSamples) {
        if (xTaskNotifyWait(0, UINT32_MAX, &command, 0) && (command & stopRecording)) {
          break;
        }
        // I²S から最大 sizeof(samples) バイトを読み、次の読み取りの前に停止通知を確認する。
        const size_t bytes = microphone.readBytes(reinterpret_cast<char*>(samples), sizeof(samples));
        if (bytes == 0) {
          Serial.println("Microphone read failed.");
          total = 0;
          break;
        }

        // INMP441 の 32 bit スロットから上位 16 bit を WAV 用に取り出す。
        const size_t count = std::min<size_t>(bytes / sizeof(int32_t), maxRecordingSamples - total);
        for (size_t i = 0; i < count; ++i) {
          recordedPcm[total++] = static_cast<int16_t>(static_cast<uint32_t>(samples[i]) >> 16);
        }
      }
      recordedBytes = total * sizeof(int16_t);
      Serial.println("Recording over.");
      // 実際の録音サイズと、録音開始時に確保した PSRAM のサイズを表示する。
      Serial.printf("Recording PCM: %u bytes, PSRAM buffer: %u bytes\n",
                    (unsigned)recordedBytes, (unsigned)recordingBufferBytes);
    } else {
      Serial.println("Could not allocate microphone buffer in PSRAM.");
    }

    // メモリ確保や読み取りに失敗した場合も通知し、HTTP タスクが録音待ちで止まらないようにする。
    setAudioState(AudioState::HTTP);
    // ネットワーク処理へ戻す前に録音タスクのスタック余裕を記録する。
    Serial.printf("Stack free: mic=%u bytes\n",
                  (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    xTaskNotifyGive(httpTaskHandle);
  }
}
