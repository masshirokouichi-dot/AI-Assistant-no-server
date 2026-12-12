#include "model.h"
#include "responsesProvider.h"
#include "../../config.h"
#include "../doubao/doubao.h"
#include "../net/httpsPost.h"
#include "../net/psramJson.h"
#include "../qwen/qwen.h"

#include <algorithm>
#include <mbedtls/base64.h>
#include <utility>

namespace {
constexpr char responseEnd[] = R"json("}]}]})json";
constexpr size_t maxModelResponse = 64 * 1024;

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

const ResponsesProvider& providerFor(ChatModel model) {
  return model == ChatModel::qwen ? qwenResponses : doubaoResponses;
}

void setModelOptions(JsonDocument& request, const ResponsesProvider& provider, const String& previousId,
                     const char* instructions, bool withMedia) {
  request["model"] = provider.modelId;
  request["store"] = true;
  request["instructions"] = instructions;
  request["max_output_tokens"] = 1024;
  if (previousId.length()) {
    request["previous_response_id"] = previousId;
  }
  provider.configureRequest(request, withMedia);
}

bool makeRequestPrefix(const ResponsesProvider& provider, const String& previousId, String& prefix) {
  JsonDocument options;
  setModelOptions(options, provider, previousId, systemPrompt, true);
  if (options.overflowed() || serializeJson(options, prefix) != measureJson(options)) {
    return false;
  }

  // 大きな添付は JSON の残りを直接書き込み、Base64 全体をメモリに持たない。
  prefix.remove(prefix.length() - 1);
  return prefix.concat(R"json(,"input":[{"role":"user","content":[)json") &&
         prefix.concat(provider.mediaPrompt) &&
         prefix.concat(R"json({"type":"input_image","image_url":"data:image/jpeg;base64,)json");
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
    Serial.println("Model response incomplete or too large.");
    return -1;
  }
  return used;
}

bool parseModelReply(JsonDocument& response, bool structured, ModelReply& reply) {
  if (response["status"] != "completed") {
    return false;
  }

  String output;
  for (JsonObjectConst item : response["output"].as<JsonArrayConst>()) {
    if (item["type"] != "message" || item["role"] != "assistant") {
      continue;
    }
    for (JsonObjectConst part : item["content"].as<JsonArrayConst>()) {
      if (part["type"] == "output_text") {
        const char* text = part["text"] | "";
        if (!output.concat(text)) {
          return false;
        }
      }
    }
  }

  if (structured) {
    JsonDocument fields;
    if (deserializeJson(fields, output)) {
      return false;
    }
    reply.text = fields["answer"] | "";
  } else {
    reply.text = std::move(output);
  }
  reply.text.trim();
  reply.id = response["id"] | "";
  return reply.text.length() && reply.id.length();
}

bool authorizeModelRequest(HttpsPost& post, const ResponsesProvider& provider) {
  String authorization = "Bearer ";
  return authorization.concat(provider.apiKey) &&
         post.header("Authorization", authorization.c_str());
}

bool readModelReply(HttpsPost& post, ChatModel model, const String& previousId,
                    bool structured, ModelReply& reply, bool& previousIdInvalid) {
  const int status = post.responseStatus();
  if (status < 0) {
    return false;
  }

  PsramBuffer body(static_cast<char*>(ps_malloc(maxModelResponse)), &free);
  if (!body) {
    Serial.println("Could not allocate model response buffer.");
    return false;
  }
  const int size = readModelBody(post, body.get());
  PsramAllocator allocator;
  JsonDocument response(&allocator);
  if (size <= 0 || deserializeJson(response, body.get(), size)) {
    Serial.printf("Invalid %s JSON response (HTTP %d).\n", chatModelId(model), status);
    return false;
  }

  if (status != 200) {
    JsonVariantConst error = response["error"];
    // ゲートウェイはエラー情報を JSON の最上位に返すことがある。
    const char* code = error["code"] | (response["code"] | (error["type"] | ""));
    const char* param = error["param"] | (response["param"] | "");
    const char* message = error["message"] | (response["message"] | (error | ""));
    // 前回 ID の拒否が分かった場合だけ、新規会話としての再試行を許す。
    previousIdInvalid = previousId.length() && (status == 400 || status == 404) &&
                        (strcmp(param, "previous_response_id") == 0 ||
                         strstr(message, "previous_response_id") != nullptr ||
                         strstr(message, previousId.c_str()) != nullptr ||
                         strstr(code, "ResponseNotFound") != nullptr ||
                         strstr(code, "PreviousResponse") != nullptr ||
                         (strncmp(code, "InvalidResponse", 15) == 0 &&
                          strstr(code, "NotFound") != nullptr));
    Serial.printf("%s request failed: HTTP %d%s%s\n",
                  chatModelId(model), status, *code ? ", " : "", code);
    // API キーやリクエスト本文を出さず、応答が示した理由だけを表示する。
    if (*message) {
      Serial.printf("Reason: %s\n", message);
    } else {
      Serial.println("No error message in API response.");
    }
    return false;
  }

  if (!parseModelReply(response, structured, reply)) {
    Serial.printf("%s response has no completed answer or response ID.\n", chatModelId(model));
    return false;
  }
  return true;
}
}

const char* chatModelId(ChatModel model) {
  return providerFor(model).modelId;
}

bool chatModelConfigured(ChatModel model) {
  const auto& provider = providerFor(model);
  return provider.apiKey[0] && strncmp(provider.url, "https://", 8) == 0;
}

bool requestModelReply(ChatModel model, const uint8_t* jpeg, size_t jpegSize,
                       const int16_t* pcm, size_t pcmSize, const String& previousId,
                       ModelReply& reply, bool& previousIdInvalid) {
  const auto& provider = providerFor(model);
  previousIdInvalid = false;
  String prefix;
  if (!jpegSize || !pcmSize || pcmSize % sizeof(int16_t) || !makeRequestPrefix(provider, previousId, prefix)) {
    Serial.println("Could not prepare model request.");
    return false;
  }

  const char* audioField = provider.audioField;
  const size_t audioFieldSize = strlen(audioField);
  const size_t bodySize = prefix.length() + base64Size(jpegSize) + audioFieldSize +
                          base64Size(pcmSize + sizeof(WavHeader)) + sizeof(responseEnd) - 1;
  HttpsPost post(provider.url);
  if (!authorizeModelRequest(post, provider) || !post.open(bodySize) ||
      !post.write(prefix.c_str(), prefix.length()) || !writeBase64(post, jpeg, jpegSize) ||
      !post.write(audioField, audioFieldSize) || !writeWav(post, pcm, pcmSize) ||
      !post.write(responseEnd, sizeof(responseEnd) - 1)) {
    return false;
  }
  return readModelReply(post, model, previousId, true, reply, previousIdInvalid);
}

bool requestModelText(ChatModel model, const String& previousId, const char* instructions,
                      const String& input, ModelReply& reply, bool& previousIdInvalid) {
  const auto& provider = providerFor(model);
  previousIdInvalid = false;
  // 引き継ぎは撮影や録音を行わず、テキストだけの Responses リクエストで処理する。
  JsonDocument request;
  setModelOptions(request, provider, previousId, instructions, false);
  request["input"] = input;
  String body;
  if (request.overflowed() || serializeJson(request, body) != measureJson(request)) {
    return false;
  }

  HttpsPost post(provider.url);
  if (!authorizeModelRequest(post, provider) || !post.open(body.length()) ||
      !post.write(body.c_str(), body.length())) {
    return false;
  }
  return readModelReply(post, model, previousId, false, reply, previousIdInvalid);
}
