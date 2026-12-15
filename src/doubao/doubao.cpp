#include "doubao.h"
#include "ttsJsonFramer.h"
#include "../../config.h"
#include "../model/responsesProvider.h"
#include "../net/httpsPost.h"
#include "../net/psramJson.h"
#include "../playerTask/playerTask.h"

#include <algorithm>
#include <esp_random.h>
#include <mbedtls/base64.h>

namespace {
constexpr char arkResponsesUrl[] = "https://ark.cn-beijing.volces.com/api/v3/responses";
constexpr char ttsUrl[] = "https://openspeech.bytedance.com/api/v3/tts/unidirectional";
constexpr char arkAudioField[] = R"json("},{"type":"input_audio","audio_url":"data:audio/wav;base64,)json";
constexpr int ttsFinished = 20000000;
constexpr size_t maxTtsEvent = 128 * 1024;

constexpr char responseSchema[] = R"json({
  "type":"object",
  "properties":{"transcription":{"type":"string"},"answer":{"type":"string"}},
  "required":["transcription","answer"],
  "additionalProperties":false
})json";

/**
 * 火山方舟の対話リクエストに推論設定を追加する。
 * 画像と録音を送る場合は、文字起こしと回答の JSON Schema も指定する。
 */
void configureDoubaoRequest(JsonDocument& request, bool withMedia) {
  request["thinking"]["type"] = "disabled";
  request["service_tier"] = "fast"; 
  if (withMedia) {
    // 方舟では画像と録音への回答形式を JSON Schema で指定する。
    auto format = request["text"]["format"];
    format["type"] = "json_schema";
    format["name"] = "response";
    format["strict"] = true;
    // JSON Schema は完成済みの JSON として埋め込み、文字列としての再エンコードを避ける。
    format["schema"] = serialized(responseSchema);
  }
}

/**
 * TTS リクエストを識別する UUID v4 を生成し、終端文字を含めて id に格納する。
 */
void makeRequestId(char (&id)[37]) {
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  // 乱数に UUID v4 のバージョンとバリアントを設定する。
  bytes[6] = (bytes[6] & 0x0f) | 0x40;
  bytes[8] = (bytes[8] & 0x3f) | 0x80;
  snprintf(id, sizeof(id), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
           bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
           bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
}

/**
 * TTS イベントの Base64 音声を分割して PCM に戻し、再生とキャッシュへ渡す。
 * デコードまたは再生キューへの書き込みに失敗した場合は false を返す。
 */
bool decodeAudio(const char* encoded, PcmStream& player, PcmReplayBuffer& replay) {
  constexpr size_t encodedBlock = 2048;
  unsigned char pcm[encodedBlock / 4 * 3];
  size_t remaining = strlen(encoded);
  while (remaining > 0) {
    const size_t count = min(remaining, encodedBlock);
    size_t decoded;
    if (mbedtls_base64_decode(pcm, sizeof(pcm), &decoded,
                              reinterpret_cast<const unsigned char*>(encoded), count) != 0 ||
        !player.write(pcm, decoded)) {
      return false;
    }
    // 音声を再生キューへ渡してから、再生前の PCM を PSRAM に保存する。
    replay.append(pcm, decoded);
    encoded += count;
    remaining -= count;
  }
  return true;
}

/**
 * TTS の HTTP 本文から JSON イベントを順次取り出し、受信した PCM を再生キューに流す。
 * 音声を受け取ったうえで TTS の終了コードまで読めた場合に true を返す。
 */
bool playTtsResponse(HttpsPost& post, PcmStream& player, PcmReplayBuffer& replay) {
  PsramBuffer record(static_cast<char*>(ps_malloc(maxTtsEvent)), &free);
  if (!record) {
    Serial.println("Could not allocate TTS JSON buffer.");
    return false;
  }
  TtsJsonFramer framer(record.get(), maxTtsEvent);
  PsramAllocator allocator;
  JsonDocument json(&allocator);
  JsonDocument filter;
  // 再生と終了判定に使う項目だけを JSON に読み込み、イベント解析用メモリを抑える。
  filter["code"] = true;
  filter["data"] = true;
  char incoming[1024];
  bool heardAudio = false;

  // HTTP クライアントが転送用のチャンクを外す。JSON の区切りは別に追跡する。
  while (true) {
    const int count = post.read(incoming, sizeof(incoming));
    // HTTP の切断や読み取り終了は、TTS の終了コードを受け取るまで成功とみなさない。
    if (count <= 0) {
      Serial.println("TTS stream ended before the finish marker.");
      return false;
    }
    for (int i = 0; i < count; ++i) {
      const auto state = framer.push(incoming[i]);
      if (state == TtsJsonFramer::Result::more) {
        continue;
      }
      if (state == TtsJsonFramer::Result::invalid ||
          deserializeJson(json, record.get(), framer.size(), DeserializationOption::Filter(filter)) ||
          !json["code"].is<int>()) {
        Serial.println("Invalid TTS JSON event.");
        return false;
      }
      const int code = json["code"].as<int>();
      if (code != 0 && code != ttsFinished) {
        Serial.printf("TTS API error: %d\n", code);
        return false;
      }

      // イベントごとに Base64 を解き、応答全体を待たず、再生タスクへ渡す。
      const char* data = json["data"] | "";
      if (*data) {
        if (!decodeAudio(data, player, replay)) {
          Serial.println("Invalid TTS audio or playback queue timeout.");
          return false;
        }
        heardAudio = true;
      }
      if (code == ttsFinished) {
        Serial.println(heardAudio ? "TTS stream finished." : "TTS returned no audio.");
        return heardAudio;
      }
    }
  }
}
}

const ResponsesProvider doubaoResponses{
    doubaoModel, arkResponsesUrl, doubaoApiKey, "", arkAudioField, configureDoubaoRequest
};

/**
 * 回答テキストと話者 ID を豆包の TTS に送り、受信しながら再生とキャッシュを行う。
 * HTTP 200 を確認してから前回のキャッシュを入れ替え、今回の受信または再生が失敗したら破棄する。
 */
bool streamDoubaoSpeech(const String& text, const char* speaker, PcmReplayBuffer& replay) {
  JsonDocument request;
  auto params = request["req_params"];
  params["text"] = text;
  params["speaker"] = speaker;
  params["audio_params"]["format"] = "pcm";
  params["audio_params"]["sample_rate"] = playbackSampleRate;
  params["additions"] = R"json({"enable_auto_language_recognition":true})json";
  String body;
  if (!text.length() || request.overflowed() || serializeJson(request, body) != measureJson(request)) {
    return false;
  }

  char requestId[37];
  makeRequestId(requestId);
  HttpsPost post(ttsUrl);
  if (!post.header("X-Api-Key", doubaoTtsApiKey) ||
      !post.header("X-Api-Resource-Id", doubaoTtsResourceId) ||
      !post.header("X-Api-Request-Id", requestId) ||
      !post.open(body.length()) || !post.write(body.c_str(), body.length())) {
    return false;
  }
  const int status = post.responseStatus();
  if (status != 200) {
    Serial.printf("TTS request failed: HTTP %d, request %s\n", status, requestId);
    return false;
  }

  // 新しい合成音声を受信するときだけ、前回分のキャッシュを解放する。
  replay.clear();
  PcmStream player;
  const bool complete = playTtsResponse(post, player, replay);
  const bool played = player.finish(complete);
  // 途中で切れた応答や再生に失敗した音声は残さない。
  if (!played) {
    replay.clear();
  }
  return played;
}
