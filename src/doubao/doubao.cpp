#include "doubao.h"
#include "ttsJsonFramer.h"
#include "../../config.h"
#include "../playerTask/playerTask.h"

#include <ArduinoJson.h>
#include <algorithm>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <memory>

namespace {
constexpr char responsesUrl[] = "https://ark.cn-beijing.volces.com/api/v3/responses";
constexpr char ttsUrl[] = "https://openspeech.bytedance.com/api/v3/tts/unidirectional";
constexpr char audioField[] = R"json("},{"type":"input_audio","audio_url":"data:audio/wav;base64,)json";
constexpr char responseEnd[] = R"json("}]}]})json";
constexpr int ttsFinished = 20000000;
constexpr size_t maxModelResponse = 64 * 1024;
constexpr size_t maxTtsEvent = 128 * 1024;

// 端末でも元の ai_server と同じ文字起こし・短い回答を要求する。
constexpr char systemPrompt[] = R"prompt(端末はESP32S3ですから、回答をできるだけ短くせよ。
以下のタスクを実行してください。
1. 録音内のユーザーの発話を正確に文字起こししてください。
   元の言語を保ち、写真から推測して発話内容を補わないでください。
2. 録音内の質問に回答してください。
   必要に応じて写真を参照し、回答はできるだけ短くしてください。
3. 以下の2つのフィールドのみを含むJSONオブジェクトを返してください。
   transcription：ユーザーの発話の文字起こし。
   answer：あなたの回答。
録音内に聞き取れる発話がない場合、transcriptionは空文字列とし、
answerには、ユーザーにもう一度話してもらうよう促す内容を入れてください。)prompt";

constexpr char responseSchema[] = R"json({
  "type":"object",
  "properties":{"transcription":{"type":"string"},"answer":{"type":"string"}},
  "required":["transcription","answer"],
  "additionalProperties":false
})json";

class PsramAllocator final : public ArduinoJson::Allocator {
 public:
  void* allocate(size_t size) override { return ps_malloc(size); }
  void deallocate(void* ptr) override { free(ptr); }
  void* reallocate(void* ptr, size_t size) override {
    return heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
};

using PsramBuffer = std::unique_ptr<char, decltype(&free)>;

class HttpsPost {
 public:
  explicit HttpsPost(const char* url) {
    esp_http_client_config_t config{};
    config.url = url;
    config.method = HTTP_METHOD_POST;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.disable_auto_redirect = true;
    config.timeout_ms = 45000;
    config.buffer_size_tx = 4096;
    client = esp_http_client_init(&config);
  }

  ~HttpsPost() {
    if (client) {
      esp_http_client_cleanup(client);
    }
  }

  bool header(const char* key, const char* value) {
    return client && esp_http_client_set_header(client, key, value) == ESP_OK;
  }

  bool open(size_t size) {
    if (!header("Content-Type", "application/json") || !header("Accept-Encoding", "identity")) {
      return false;
    }
    const esp_err_t result = esp_http_client_open(client, size);
    if (result != ESP_OK) {
      Serial.printf("HTTPS connection failed: %s\n", esp_err_to_name(result));
    }
    return result == ESP_OK;
  }

  bool write(const char* bytes, size_t size) {
    while (size > 0) {
      const int count = esp_http_client_write(client, bytes, size);
      if (count <= 0) {
        Serial.println("HTTPS request write failed.");
        return false;
      }
      bytes += count;
      size -= count;
    }
    return true;
  }

  int responseStatus() {
    // Content-Length がない chunked 応答でも、ステータスを確認してから読み取る。
    if (esp_http_client_fetch_headers(client) < 0 && !esp_http_client_is_chunked_response(client)) {
      Serial.println("Could not read HTTP response headers.");
      return -1;
    }
    return esp_http_client_get_status_code(client);
  }

  int read(char* bytes, size_t size) {
    return esp_http_client_read(client, bytes, size);
  }

  bool complete() const { return esp_http_client_is_complete_data_received(client); }

 private:
  esp_http_client_handle_t client = nullptr;
};

struct WavHeader {
  char riff[4] = {'R', 'I', 'F', 'F'};
  uint32_t riffSize;
  char wave[4] = {'W', 'A', 'V', 'E'};
  char fmt[4] = {'f', 'm', 't', ' '};
  uint32_t fmtSize = 16;
  uint16_t format = 1;
  uint16_t channels = 1;
  uint32_t sampleRate = recordingSampleRate;
  uint32_t byteRate = recordingSampleRate * sizeof(int16_t);
  uint16_t blockAlign = sizeof(int16_t);
  uint16_t bitsPerSample = 16;
  char data[4] = {'d', 'a', 't', 'a'};
  uint32_t dataSize;
};
static_assert(sizeof(WavHeader) == 44);

// 3 byte の倍数ずつエンコードし、末尾以外の Base64 にパディングを付けない。
constexpr size_t base64InputBlock = 1536;
constexpr size_t base64Size(size_t size) { return 4 * ((size + 2) / 3); }

bool writeBase64(HttpsPost& post, const uint8_t* data, size_t size) {
  unsigned char encoded[base64Size(base64InputBlock) + 1];
  while (size > 0) {
    const size_t count = min(size, base64InputBlock);
    size_t encodedSize;
    if (mbedtls_base64_encode(encoded, sizeof(encoded), &encodedSize, data, count) != 0 ||
        !post.write(reinterpret_cast<const char*>(encoded), encodedSize)) {
      return false;
    }
    data += count;
    size -= count;
  }
  return true;
}

bool writeWav(HttpsPost& post, const int16_t* pcm, size_t size) {
  // 最初のブロックに WAV ヘッダーを含め、録音全体を複製せずに送信する。
  WavHeader header;
  header.riffSize = size + sizeof(header) - 8;
  header.dataSize = size;
  uint8_t first[base64InputBlock];
  const size_t samplesInFirstBlock = std::min<size_t>(size, sizeof(first) - sizeof(header));
  auto* bytes = reinterpret_cast<const uint8_t*>(pcm);
  memcpy(first, &header, sizeof(header));
  memcpy(first + sizeof(header), bytes, samplesInFirstBlock);
  return writeBase64(post, first, sizeof(header) + samplesInFirstBlock) &&
         writeBase64(post, bytes + samplesInFirstBlock, size - samplesInFirstBlock);
}

bool makeRequestPrefix(const String& previousId, String& prefix) {
  JsonDocument options;
  options["model"] = doubaoModel;
  options["store"] = true;
  options["instructions"] = systemPrompt;
  options["thinking"]["type"] = "disabled";
  options["max_output_tokens"] = 1024;
  if (previousId.length()) {
    options["previous_response_id"] = previousId;
  }

  // Responses API では JSON Schema を text.format に設定する。
  auto format = options["text"]["format"];
  format["type"] = "json_schema";
  format["name"] = "response";
  format["strict"] = true;
  format["schema"] = serialized(responseSchema);
  if (options.overflowed() || serializeJson(options, prefix) != measureJson(options)) {
    return false;
  }
  prefix.remove(prefix.length() - 1);
  return prefix.concat(R"json(,"input":[{"role":"user","content":[{"type":"input_image","image_url":"data:image/jpeg;base64,)json");
}

int readModelBody(HttpsPost& post, char* buffer) {
  size_t used = 0;
  while (used < maxModelResponse) {
    const int count = post.read(buffer + used, min(maxModelResponse - used, size_t(2048)));
    if (count <= 0) {
      break;
    }
    used += count;
  }
  if (!post.complete() || used == 0 || used == maxModelResponse) {
    Serial.println("Ark response incomplete or too large.");
    return -1;
  }
  return used;
}

bool parseAnswer(JsonDocument& response, DoubaoReply& reply) {
  if (response["status"] != "completed") {
    return false;
  }

  String structuredReply;
  for (JsonObjectConst item : response["output"].as<JsonArrayConst>()) {
    if (item["type"] != "message" || item["role"] != "assistant") {
      continue;
    }
    for (JsonObjectConst part : item["content"].as<JsonArrayConst>()) {
      if (part["type"] == "output_text") {
        const char* text = part["text"] | "";
        if (!structuredReply.concat(text)) {
          return false;
        }
      }
    }
  }

  JsonDocument fields;
  if (deserializeJson(fields, structuredReply)) {
    return false;
  }
  reply.text = fields["answer"] | "";
  reply.text.trim();
  reply.id = response["id"] | "";
  return reply.text.length() && reply.id.length();
}

void makeRequestId(char (&id)[37]) {
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  bytes[6] = (bytes[6] & 0x0f) | 0x40;
  bytes[8] = (bytes[8] & 0x3f) | 0x80;
  snprintf(id, sizeof(id), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
           bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
           bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
}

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
  filter["code"] = true;
  filter["data"] = true;
  char incoming[1024];
  bool heardAudio = false;

  // HTTP クライアントが転送用のチャンクを外す。JSON の区切りは別に追跡する。
  while (true) {
    const int count = post.read(incoming, sizeof(incoming));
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

bool requestDoubaoReply(const uint8_t* jpeg, size_t jpegSize, const int16_t* pcm,
                        size_t pcmSize, const String& previousId, DoubaoReply& reply,
                        bool& previousIdInvalid) {
  previousIdInvalid = false;
  String prefix;
  String authorization = "Bearer ";
  if (!jpegSize || !pcmSize || pcmSize % sizeof(int16_t) ||
      !authorization.concat(doubaoApiKey) || !makeRequestPrefix(previousId, prefix)) {
    Serial.println("Could not prepare Ark request.");
    return false;
  }

  const size_t bodySize = prefix.length() + base64Size(jpegSize) + sizeof(audioField) - 1 +
                          base64Size(pcmSize + sizeof(WavHeader)) + sizeof(responseEnd) - 1;
  HttpsPost post(responsesUrl);
  if (!post.header("Authorization", authorization.c_str()) || !post.open(bodySize) ||
      !post.write(prefix.c_str(), prefix.length()) || !writeBase64(post, jpeg, jpegSize) ||
      !post.write(audioField, sizeof(audioField) - 1) || !writeWav(post, pcm, pcmSize) ||
      !post.write(responseEnd, sizeof(responseEnd) - 1)) {
    return false;
  }

  const int status = post.responseStatus();
  if (status < 0) {
    return false;
  }
  PsramBuffer body(static_cast<char*>(ps_malloc(maxModelResponse)), &free);
  if (!body) {
    Serial.println("Could not allocate Ark response buffer.");
    return false;
  }
  const int size = readModelBody(post, body.get());
  PsramAllocator allocator;
  JsonDocument response(&allocator);
  if (size <= 0 || deserializeJson(response, body.get(), size)) {
    Serial.printf("Invalid Ark JSON response (HTTP %d).\n", status);
    return false;
  }

  if (status != 200) {
    JsonObjectConst error = response["error"];
    const char* code = error["code"] | "";
    const char* param = error["param"] | "";
    const char* message = error["message"] | "";
    // 通信障害や認証失敗では履歴を消さず、前回 ID の不正が分かる場合だけ再試行する。
    previousIdInvalid = previousId.length() && (status == 400 || status == 404) &&
                        (strcmp(param, "previous_response_id") == 0 ||
                         strstr(message, "previous_response_id") != nullptr ||
                         strstr(message, previousId.c_str()) != nullptr ||
                         strstr(code, "ResponseNotFound") != nullptr ||
                         strstr(code, "PreviousResponse") != nullptr ||
                         (strncmp(code, "InvalidResponse", 15) == 0 &&
                          strstr(code, "NotFound") != nullptr));
    Serial.printf("Ark request failed: HTTP %d, %s\n", status, code);
    return false;
  }

  if (!parseAnswer(response, reply)) {
    Serial.println("Ark response has no completed answer or response ID.");
    return false;
  }
  return true;
}

bool streamDoubaoSpeech(const String& text, PcmReplayBuffer& replay) {
  JsonDocument request;
  auto params = request["req_params"];
  params["text"] = text;
  params["speaker"] = doubaoSpeaker;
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
