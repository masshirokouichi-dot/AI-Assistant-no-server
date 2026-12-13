#include "httpsPost.h"

#include <esp_crt_bundle.h>

/**
 * POST 用の ESP-IDF HTTP クライアントを生成し、証明書、タイムアウト、送信バッファを設定する。
 */
HttpsPost::HttpsPost(const char* url) {
  esp_http_client_config_t config{};
  config.url = url;
  config.method = HTTP_METHOD_POST;
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.disable_auto_redirect = true;
  config.timeout_ms = 45000;
  config.buffer_size_tx = 4096;
  client = esp_http_client_init(&config);
}

/**
 * 保持している HTTP クライアントと接続を破棄する。
 */
HttpsPost::~HttpsPost() {
  if (client) {
    esp_http_client_cleanup(client);
  }
}

/**
 * 指定された名前と値の HTTP リクエストヘッダーを登録し、設定結果を返す。
 */
bool HttpsPost::header(const char* key, const char* value) {
  return client && esp_http_client_set_header(client, key, value) == ESP_OK;
}

/**
 * JSON の Content-Type と圧縮なしの受信指定を付け、送信予定のバイト数で接続を開く。
 */
bool HttpsPost::open(size_t size) {
  if (!header("Content-Type", "application/json") || !header("Accept-Encoding", "identity")) {
    return false;
  }
  const esp_err_t result = esp_http_client_open(client, size);
  if (result != ESP_OK) {
    Serial.printf("HTTPS connection failed: %s\n", esp_err_to_name(result));
  }
  return result == ESP_OK;
}

/**
 * 部分書き込みを繰り返し、指定した本文の全バイトを送信する。途中で書き込めなくなれば false を返す。
 */
bool HttpsPost::write(const char* bytes, size_t size) {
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

/**
 * 応答ヘッダーを受信して HTTP ステータスコードを返す。ヘッダーを取得できなかった場合は -1 を返す。
 */
int HttpsPost::responseStatus() {
  // Content-Length がない chunked 応答でも、ステータスを確認してから読み取る。
  if (esp_http_client_fetch_headers(client) < 0 && !esp_http_client_is_chunked_response(client)) {
    Serial.println("Could not read HTTP response headers.");
    return -1;
  }
  return esp_http_client_get_status_code(client);
}

/**
 * 応答本文を指定バッファに最大 size バイト読み取り、ESP-IDF の読み取り結果を返す。
 */
int HttpsPost::read(char* bytes, size_t size) {
  return esp_http_client_read(client, bytes, size);
}

/**
 * HTTP クライアントが応答本文を最後まで受信したと判定しているかを返す。
 */
bool HttpsPost::complete() const { return esp_http_client_is_complete_data_received(client); }
