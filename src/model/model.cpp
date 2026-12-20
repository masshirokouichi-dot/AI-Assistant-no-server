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

// 両モデルに植物鑑定の役割を与え、液晶表示と読み上げ用の短い中国語の回答を求める。
constexpr char systemPrompt[] = R"prompt(
端末はESP32S3ですから、回答をできるだけ短くせよ。
无论用户使用哪种语言提问，都用中文回答。只输出适合直接朗读的纯文本正文。
你是植物鉴定助手，主要鉴定植物种类，品种。
最先根据最新的用户输入的图片和录音回答。
输出只能用一段，不可分段。输出不能用除“，”“。”(逗号，句号)以外的标点符号。
1. 最新のユーザーメッセージに含まれる録音と写真を優先し、今回の録音内の質問に答えてください。
   過去の会話や写真は、必要だけに応じて今回の質問の文脈を補うために参照する。
2. 録音内に聞き取れる発話がない場合は、もう一度話すようユーザーに促してください。)prompt";

/**
 * 録音したモノラルの 16 bit PCM を WAV として送るための、固定長ヘッダーを表す。
 */
struct WavHeader {
  // RIFF コンテナーと WAVE 形式を識別する。riffSize は先頭の 8 バイトを除いたファイルサイズ。
  char riff[4] = {'R', 'I', 'F', 'F'};
  uint32_t riffSize;
  char wave[4] = {'W', 'A', 'V', 'E'};
  char fmt[4] = {'f', 'm', 't', ' '};
  // PCM のサンプリング周波数、チャンネル数、ビット深度を fmt チャンクに格納する。
  uint32_t fmtSize = 16;
  uint16_t format = 1;
  uint16_t channels = 1;
  uint32_t sampleRate = recordingSampleRate;
  uint32_t byteRate = recordingSampleRate * sizeof(int16_t);
  uint16_t blockAlign = sizeof(int16_t);
  uint16_t bitsPerSample = 16;
  // data チャンクの後ろに続く録音データのバイト数を格納する。
  char data[4] = {'d', 'a', 't', 'a'};
  uint32_t dataSize;
};
static_assert(sizeof(WavHeader) == 44);

// 3 byte の倍数ずつエンコードし、末尾以外の Base64 にパディングを付けない。
constexpr size_t base64InputBlock = 1536;
/**
 * 入力バイト数から、末尾のパディングを含めた Base64 の文字数を求める。
 */
constexpr size_t base64Size(size_t size) { return 4 * ((size + 2) / 3); }

/**
 * バイナリをブロックごとに Base64 へ変換し、HTTPS のリクエスト本文へ書き込む。
 * 途中のブロックを 3 バイトの倍数にそろえて、一つの Base64 文字列として送る。
 */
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

/**
 * 16 bit PCM に WAV ヘッダーを付け、Base64 化しながら送信する。size は PCM のバイト数。
 */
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

/**
 * 指定モデルの接続先、認証情報、リクエスト設定をまとめた定義を返す。
 */
const ResponsesProvider& providerFor(ChatModel model) {
  return model == ChatModel::qwen ? qwenResponses : doubaoResponses;
}

/**
 * 各モデルに共通の Responses リクエスト設定と指示文を組み立て、提供元固有の設定を追加する。
 * previousId が空でない場合だけ、その応答 ID を会話の継続に使う。
 */
void setModelOptions(JsonDocument& request, const ResponsesProvider& provider, const String& previousId,
                     const char* instructions) {
  request["model"] = provider.modelId;
  request["store"] = true;
  request["instructions"] = instructions;
  request["max_output_tokens"] = 1024;
  if (previousId.length()) {
    request["previous_response_id"] = previousId;
  }
  provider.configureRequest(request);
}

/**
 * 画像と録音を送るリクエストの先頭部分を作り、画像の Base64 を追記できる状態の文字列を返す。
 */
bool makeRequestPrefix(const ResponsesProvider& provider, const String& previousId, String& prefix) {
  JsonDocument options;
  setModelOptions(options, provider, previousId, systemPrompt);
  if (options.overflowed() || serializeJson(options, prefix) != measureJson(options)) {
    return false;
  }

  // 大きな添付は JSON の残りを直接書き込み、Base64 全体をメモリに持たない。
  prefix.remove(prefix.length() - 1);
  return prefix.concat(R"json(,"input":[{"role":"user","content":[)json"
                       R"json({"type":"input_image","image_url":"data:image/jpeg;base64,)json");
}

/**
 * HTTP 応答本文を上限まで指定バッファに読み込む。完了した読み取りのバイト数を返す。
 * 本文なし、読み取り未完了、または上限に達した場合は -1 を返す。
 */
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

/**
 * 完了済みの応答からアシスタントの出力テキストと、次回用の応答 ID を取り出す。
 * 回答本文と応答 ID のどちらかが空の場合は false を返す。
 */
bool parseModelReply(JsonDocument& response, ModelReply& reply) {
  if (response["status"] != "completed") {
    return false;
  }

  // 複数の出力項目に分かれたアシスタントのテキストを順番に連結する。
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

  // 通常の回答も会話の引き継ぎも、output_text をそのまま本文として使う。
  reply.text = std::move(output);
  reply.text.trim();
  reply.id = response["id"] | "";
  return reply.text.length() && reply.id.length();
}

/**
 * Bearer 認証ヘッダーを設定し、モデル名と前回応答 ID を記録してから HTTPS リクエストを開始する。
 */
bool openModelRequest(HttpsPost& post, const ResponsesProvider& provider, const String& previousId,
                      size_t bodySize) {
  String authorization = "Bearer ";
  if (!authorization.concat(provider.apiKey) || !post.header("Authorization", authorization.c_str())) {
    return false;
  }

  // 前回応答 ID を送らない新規リクエストや再試行では、ログに (none) と表示する。
  Serial.printf("Model request: %s, previous_response_id=%s\n",
                provider.modelId, previousId.length() ? previousId.c_str() : "(none)");
  return post.open(bodySize);
}

/**
 * HTTP ステータスと JSON 本文を読み、成功時は回答と ID を返す。
 * 失敗時はエラーを記録し、前回 ID で履歴を継続できない場合に再試行用フラグを立てる。
 */
bool readModelReply(HttpsPost& post, ChatModel model, const String& previousId,
                    ModelReply& reply, bool& retryWithoutHistory) {
  const int status = post.responseStatus();
  // 履歴付きの千問リクエストは、エラー本文の形式に関係なく HTTP 400 で再試行する。
  retryWithoutHistory = model == ChatModel::qwen && previousId.length() && status == 400;
  if (status < 0) {
    return false;
  }

  PsramBuffer body(static_cast<char*>(ps_malloc(maxModelResponse)), &free);
  if (!body) {
    Serial.println("Could not allocate model response buffer.");
    return false;
  }
  const int size = readModelBody(post, body.get());
  // HTTP エラー時は JSON の解析前に受信した本文を表示する。
  if (status != 200 && size > 0) {
    Serial.printf("Response body: %.*s\n", size, body.get());
  }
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
    // 前回 ID がある場合だけ、利用できない履歴を外して再試行できる。
    retryWithoutHistory |= previousId.length() && (status == 400 || status == 404) &&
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

  if (!parseModelReply(response, reply)) {
    Serial.printf("%s response has no completed answer or response ID.\n", chatModelId(model));
    return false;
  }
  return true;
}
}

/**
 * モデルの列挙値に対応する API 上の名前を返す。
 */
const char* chatModelId(ChatModel model) {
  return providerFor(model).modelId;
}

/**
 * モデルの API キーが入力され、接続先が HTTPS で始まっているかを確認する。
 */
bool chatModelConfigured(ChatModel model) {
  const auto& provider = providerFor(model);
  return provider.apiKey[0] && strncmp(provider.url, "https://", 8) == 0;
}

/**
 * 画像と録音を選択したモデルへストリーミング送信し、回答と次の応答 ID を受け取る。
 * 録音は 16 bit PCM のバイト数を受け取り、履歴なしでの再試行が必要かを返す。
 */
bool requestModelReply(ChatModel model, const uint8_t* jpeg, size_t jpegSize,
                       const int16_t* pcm, size_t pcmSize, const String& previousId,
                       ModelReply& reply, bool& retryWithoutHistory) {
  const auto& provider = providerFor(model);
  retryWithoutHistory = false;
  String prefix;
  if (!jpegSize || !pcmSize || pcmSize % sizeof(int16_t) || !makeRequestPrefix(provider, previousId, prefix)) {
    Serial.println("Could not prepare model request.");
    return false;
  }

  const char* audioField = provider.audioField;
  const size_t audioFieldSize = strlen(audioField);
  // HTTP の Content-Length に、添付の Base64 変換後の長さと JSON の終端も含める。
  const size_t bodySize = prefix.length() + base64Size(jpegSize) + audioFieldSize +
                          base64Size(pcmSize + sizeof(WavHeader)) + sizeof(responseEnd) - 1;
  HttpsPost post(provider.url);
  if (!openModelRequest(post, provider, previousId, bodySize) ||
      !post.write(prefix.c_str(), prefix.length()) || !writeBase64(post, jpeg, jpegSize) ||
      !post.write(audioField, audioFieldSize) || !writeWav(post, pcm, pcmSize) ||
      !post.write(responseEnd, sizeof(responseEnd) - 1)) {
    return false;
  }
  return readModelReply(post, model, previousId, reply, retryWithoutHistory);
}

/**
 * 要約や引き継ぎに使うテキストのみの Responses リクエストを送り、回答と応答 ID を受け取る。
 * 要約時だけ元の会話の応答 ID を指定する。
 */
bool requestModelText(ChatModel model, const String& previousId, const char* instructions,
                      const String& input, ModelReply& reply) {
  const auto& provider = providerFor(model);
  bool retryWithoutHistory = false;
  // 引き継ぎは撮影や録音を行わず、テキストだけの Responses リクエストで処理する。
  JsonDocument request;
  setModelOptions(request, provider, previousId, instructions);
  request["input"] = input;
  String body;
  if (request.overflowed() || serializeJson(request, body) != measureJson(request)) {
    return false;
  }

  HttpsPost post(provider.url);
  if (!openModelRequest(post, provider, previousId, body.length()) ||
      !post.write(body.c_str(), body.length())) {
    return false;
  }
  return readModelReply(post, model, previousId, reply, retryWithoutHistory);
}
