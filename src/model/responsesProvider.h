#pragma once

#include <ArduinoJson.h>

// 共通の Responses 処理へ、接続情報と提供元ごとの JSON 項目を渡す。
struct ResponsesProvider {
  const char* modelId;
  const char* url;
  const char* apiKey;
  const char* mediaPrompt;
  const char* audioField;
  void (*configureRequest)(JsonDocument& request, bool withMedia);
};
