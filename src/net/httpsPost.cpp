#include "httpsPost.h"

#include <esp_crt_bundle.h>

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

HttpsPost::~HttpsPost() {
  if (client) {
    esp_http_client_cleanup(client);
  }
}

bool HttpsPost::header(const char* key, const char* value) {
  return client && esp_http_client_set_header(client, key, value) == ESP_OK;
}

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

int HttpsPost::responseStatus() {
  // Content-Length がない chunked 応答でも、ステータスを確認してから読み取る。
  if (esp_http_client_fetch_headers(client) < 0 && !esp_http_client_is_chunked_response(client)) {
    Serial.println("Could not read HTTP response headers.");
    return -1;
  }
  return esp_http_client_get_status_code(client);
}

int HttpsPost::read(char* bytes, size_t size) {
  return esp_http_client_read(client, bytes, size);
}

bool HttpsPost::complete() const { return esp_http_client_is_complete_data_received(client); }
