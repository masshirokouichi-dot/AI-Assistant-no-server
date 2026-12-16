#include "qwen.h"
#include "../../config.h"
#include "../model/responsesProvider.h"

namespace {
constexpr char audioField[] = R"json("},{"type":"input_audio","format":"wav","data":"data:audio/wav;base64,)json";

/**
 * 百錬のリクエストで思考モードを無効にする。
 */
void configureQwenRequest(JsonDocument& request) {
  request["reasoning"]["effort"] = "none";
}
}

// 共通の Responses 処理が参照する千問の接続先・認証情報・添付形式をまとめる。
const ResponsesProvider qwenResponses{
    qwenModel, QWEN_RESPONSES_URL, QWEN_API_KEY, audioField, configureQwenRequest
};
