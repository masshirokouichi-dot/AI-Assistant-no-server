#include "qwen.h"
#include "../../config.h"
#include "../model/responsesProvider.h"

namespace {
constexpr char audioField[] = R"json("},{"type":"input_audio","format":"wav","data":"data:audio/wav;base64,)json";
constexpr char mediaPrompt[] =
    R"json({"type":"input_text","text":"録音の文字起こしと質問への回答を JSON 形式で返してください。"},)json";

/**
 * 百錬の思考設定を指定し、画像と録音を含むリクエストでは JSON 形式の出力を要求する。
 */
void configureQwenRequest(JsonDocument& request, bool withMedia) {
  request["reasoning"]["effort"] = "none";
  if (withMedia) {
    // 百錬の JSON モードでは回答項目をプロンプトで指定する。
    request["text"]["format"]["type"] = "json_object";
  }
}
}

// 共通の Responses 処理が参照する千問の接続先・認証情報・添付形式をまとめる。
const ResponsesProvider qwenResponses{
    qwenModel, QWEN_RESPONSES_URL, QWEN_API_KEY, mediaPrompt, audioField, configureQwenRequest
};
