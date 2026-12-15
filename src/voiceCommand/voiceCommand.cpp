#include "voiceCommand.h"
#include "../../config.h"

#include <Arduino.h>
#include <esp_mn_models.h>
#include <esp_mn_speech_commands.h>
#include <esp_vad.h>
#include <model_path.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>

extern "C" const uint8_t modelSwitchSpeechData[];

namespace {
// 長い質問はそのままクラウドへ渡し、短い録音だけで命令を確認する。
constexpr size_t maxRecordingMs = 6000;
constexpr size_t minSpeechMs = 300;
constexpr size_t maxSpeechMs = 2600;
constexpr size_t vadFrameMs = 20;
constexpr size_t preRollMs = 200;
constexpr size_t tailMs = 550;
constexpr size_t samplesPerMs = recordingSampleRate / 1000;
// 検出しきい値は MultiNet に設定し、検出されたコマンド ID で切り替えを判定する。
constexpr float commandDetectionThreshold = 0.80f;
constexpr int switchCommandId = 1;
constexpr char commandPinyin[] = "qie huan mo xing";
static_assert(recordingSampleRate == 16000);

/** 発話の先頭と末尾を、元の PCM 内のサンプル位置で保持する。 */
struct SpeechRange {
  size_t begin = 0;
  size_t end = 0;
};

/** フラッシュ内の係数を参照する MultiNet と、入力フレーム長を保持する。 */
struct Recognizer {
  const esp_mn_iface_t* interface = nullptr;
  model_iface_data_t* model = nullptr;
  size_t frameSamples = 0;
};

/** モデルパックに指定したファイルの実データがあるか確認する。 */
bool hasModelFile(const srmodel_data_t* files, const char* name) {
  if (!files || !files->files || !files->data || !files->sizes) {
    return false;
  }
  for (int i = 0; i < files->num; ++i) {
    if (files->files[i] && std::strcmp(files->files[i], name) == 0) {
      return files->data[i] && files->sizes[i] > 0;
    }
  }
  return false;
}

/** モデルと同梱辞書を読み込み、モデル切り替え用のコマンドが登録されたことを確認する。 */
Recognizer loadRecognizer() {
  auto* models = srmodel_load(modelSwitchSpeechData);
  if (!models || !models->model_data) {
    return {};
  }
  char* name = esp_srmodel_filter(models, ESP_MN_PREFIX, ESP_MN_CHINESE);
  const auto* multinet = name ? esp_mn_handle_from_name(name) : nullptr;
  if (!multinet) {
    return {};
  }

  // 内蔵モデルに語彙や fst がないと、MultiNet7 は存在しないファイルパスを参照する。
  const int modelIndex = esp_srmodel_exists(models, name);
  char fstName[] = "fst";
  const int fstIndex = esp_srmodel_exists(models, fstName);
  if (modelIndex < 0 || fstIndex < 0 ||
      !hasModelFile(models->model_data[modelIndex], "mn7_data") ||
      !hasModelFile(models->model_data[modelIndex], "mn7_index") ||
      !hasModelFile(models->model_data[modelIndex], "vocab") ||
      !hasModelFile(models->model_data[fstIndex], "commands_cn.txt")) {
    Serial.println("Local MultiNet model resources are incomplete.");
    return {};
  }

  // create が同梱辞書からコマンドを登録する。アプリ側では辞書を再構築しない。
  Serial.printf("Loading local MultiNet, internal heap: %u bytes.\n", (unsigned)ESP.getFreeHeap());
  // 短い発話と前後の無音を含めても途中でタイムアウトしないようにする。
  auto* model = multinet->create(name, maxRecordingMs);
  if (!model) {
    return {};
  }
  const int frameSamples = multinet->get_samp_chunksize(model);
  const char* command = esp_mn_commands_get_string(switchCommandId);
  if (frameSamples > 0 && multinet->get_samp_rate(model) == recordingSampleRate &&
      command && std::strcmp(command, commandPinyin) == 0) {
    multinet->set_det_threshold(model, commandDetectionThreshold);
    Serial.printf("Local model switch ready, internal heap: %u bytes.\n", (unsigned)ESP.getFreeHeap());
    return {multinet, model, static_cast<size_t>(frameSamples)};
  }
  esp_mn_commands_free();
  multinet->destroy(model);
  return {};
}

/** HTTP タスク内で認識器を一度だけ初期化して再利用する。 */
const Recognizer& modelSwitchRecognizer() {
  static const Recognizer recognizer = loadRecognizer();
  return recognizer;
}

/** VAD で録音全体の発話範囲を測り、冒頭や末尾に続く別の発話も含める。 */
SpeechRange findSpeechRange(const int16_t* pcm, size_t sampleCount) {
  const auto vad = vad_create(VAD_MODE_0);
  if (!vad) {
    return {};
  }

  constexpr size_t frameSamples = vadFrameMs * samplesPerMs;
  int16_t frame[frameSamples];
  SpeechRange speech;
  for (size_t offset = 0; offset < sampleCount; offset += frameSamples) {
    // 末尾の端数を無音で埋め、録音停止直前の音声も VAD に渡す。
    const size_t copied = std::min(frameSamples, sampleCount - offset);
    std::copy_n(pcm + offset, copied, frame);
    std::fill(frame + copied, frame + frameSamples, 0);
    if (vad_process(vad, frame, recordingSampleRate, vadFrameMs) == VAD_SPEECH) {
      if (!speech.end) {
        speech.begin = offset;
      }
      speech.end = offset + copied;
    }
  }
  vad_destroy(vad);
  return speech;
}

}

/** 初回の撮影と録音の前に認識器を準備し、初期化時のメモリ使用が重ならないようにする。 */
void prepareModelSwitchRecognizer() {
  modelSwitchRecognizer();
}

/** 送信用の PCM を保ったまま短い録音を MultiNet に渡し、切り替え命令の検出を確認する。 */
bool isModelSwitchCommand(const int16_t* pcm, size_t byteCount) {
  const size_t sampleCount = byteCount / sizeof(int16_t);
  if (!pcm || sampleCount < minSpeechMs * samplesPerMs || sampleCount > maxRecordingMs * samplesPerMs) {
    Serial.printf("Local voice command: skipped, recording=%u ms.\n", (unsigned)(sampleCount / samplesPerMs));
    return false;
  }

  const auto speech = findSpeechRange(pcm, sampleCount);
  const size_t speechSamples = speech.end - speech.begin;
  if (speechSamples < minSpeechMs * samplesPerMs || speechSamples > maxSpeechMs * samplesPerMs) {
    Serial.printf("Local voice command: skipped, speech=%u ms.\n", (unsigned)(speechSamples / samplesPerMs));
    return false;
  }

  const auto& recognizer = modelSwitchRecognizer();
  if (!recognizer.model) {
    Serial.println("Local model switch recognition is unavailable.");
    return false;
  }
  const auto& multinet = *recognizer.interface;
  const auto model = recognizer.model;
  const size_t frameSamples = recognizer.frameSamples;
  const std::unique_ptr<int16_t, decltype(&free)> frame(
      static_cast<int16_t*>(malloc(frameSamples * sizeof(int16_t))), free);
  if (!frame) {
    Serial.println("Local voice command: could not allocate input frame.");
    return false;
  }

  // 発話前後に余裕を取り、次の録音に前回の認識状態を持ち越さない。
  const size_t begin = speech.begin - std::min(speech.begin, preRollMs * samplesPerMs);
  const size_t end = speech.end + tailMs * samplesPerMs;
  const size_t capturedEnd = std::min(end, sampleCount);
  multinet.clean(model);
  bool timedOut = false;
  for (size_t offset = begin; offset < end; offset += frameSamples) {
    // SDK に渡す領域を分け、クラウドへ送る元の PCM は書き換えない。
    const size_t copied = offset < capturedEnd ? std::min(frameSamples, capturedEnd - offset) : 0;
    if (copied) {
      std::copy_n(pcm + offset, copied, frame.get());
    }
    std::fill(frame.get() + copied, frame.get() + frameSamples, 0);
    const auto state = multinet.detect(model, frame.get());
    if (state == ESP_MN_STATE_DETECTED) {
      const auto* result = multinet.get_results(model);
      if (!result || result->num <= 0) {
        Serial.println("Local voice command: detected without a candidate.");
        return false;
      }

      // MultiNet の最上位候補が切り替え命令なら、その場で検出を確定する。
      const bool matched = result->command_id[0] == switchCommandId;
      Serial.printf("Local voice command: %s, id=%d, score=%.3f.\n",
                    matched ? "matched" : "rejected", result->command_id[0], result->prob[0]);
      return matched;
    }
    if (state == ESP_MN_STATE_TIMEOUT) {
      timedOut = true;
      break;
    }
  }
  Serial.printf("Local voice command: %s, speech=%u ms.\n", timedOut ? "timed out" : "no candidate",
                (unsigned)(speechSamples / samplesPerMs));
  return false;
}
