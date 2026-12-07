#include "microTask.h"
#include "../../config.h"
#include "../global/global.h"

#include <ESP_I2S.h>
#include <algorithm>

namespace {
constexpr unsigned maxRecordingSeconds = 30;
constexpr size_t maxSamples = recordingSampleRate * maxRecordingSeconds;
I2SClass microphone(I2S_NUM_0);
}

int16_t* recordedPcm;
size_t recordedBytes;

bool microInit() {
  microphone.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);
  return microphone.begin(I2S_MODE_STD, recordingSampleRate,
                          I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO,
                          I2S_STD_SLOT_LEFT);
}

void microTask(void*) {
  while (true) {
    uint32_t command;
    xTaskNotifyWait(0, UINT32_MAX, &command, portMAX_DELAY);
    if (!(command & startRecording)) {
      continue;
    }

    recordedPcm = static_cast<int16_t*>(ps_malloc(maxSamples * sizeof(int16_t)));
    recordedBytes = 0;
    if (recordedPcm) {
      setAudioState(AudioState::RECORDING);
      notifyToLed(LED_RECORDING);
      Serial.println("Recording...");

      int32_t samples[32];
      size_t total = 0;
      while (total < maxSamples) {
        if (xTaskNotifyWait(0, UINT32_MAX, &command, 0) && (command & stopRecording)) {
          break;
        }
        const size_t bytes = microphone.readBytes(reinterpret_cast<char*>(samples), sizeof(samples));
        if (bytes == 0) {
          Serial.println("Microphone read failed.");
          total = 0;
          break;
        }

        // INMP441 の 32 bit スロットから上位 16 bit を WAV 用に取り出す。
        const size_t count = std::min<size_t>(bytes / sizeof(int32_t), maxSamples - total);
        for (size_t i = 0; i < count; ++i) {
          recordedPcm[total++] = static_cast<int16_t>(static_cast<uint32_t>(samples[i]) >> 16);
        }
      }
      recordedBytes = total * sizeof(int16_t);
      Serial.println("Recording over.");
    } else {
      Serial.println("Could not allocate microphone buffer in PSRAM.");
    }

    setAudioState(AudioState::HTTP);
    xTaskNotifyGive(httpTaskHandle);
  }
}
