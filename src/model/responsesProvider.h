#pragma once

#include <ArduinoJson.h>

/**
 * 共通の Responses 処理へ、接続情報と提供元ごとの JSON 項目を渡す。
 */
struct ResponsesProvider {
  const char* modelId;
  const char* url;
  const char* apiKey;
  const char* audioField;
  /**
   * 提供元ごとの推論設定をリクエストに追加する。
   */
  void (*configureRequest)(JsonDocument& request);
};
