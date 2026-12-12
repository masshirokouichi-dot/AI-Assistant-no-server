#include "qwen.h"
#include "../../config.h"
#include "../model/responsesProvider.h"

namespace {
constexpr char audioField[] = R"json("},{"type":"input_audio","format":"wav","data":"data:audio/wav;base64,)json";
constexpr char mediaPrompt[] =
    R"json({"type":"input_text","text":"録音の文字起こしと質問への回答を JSON 形式で返してください。"},)json";

void configureQwenRequest(JsonDocument& request, bool withMedia) {
  request["reasoning"]["effort"] = "none";
  if (withMedia) {
    // 百錬の JSON モードでは回答項目をプロンプトで指定する。
    request["text"]["format"]["type"] = "json_object";
  }
}
}

const ResponsesProvider qwenResponses{
    qwenModel, QWEN_RESPONSES_URL, QWEN_API_KEY, mediaPrompt, audioField, configureQwenRequest
};
