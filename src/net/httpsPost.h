#pragma once

// ESP32 の IPAddress を lwIP のマクロより先に読み込む。
#include <Arduino.h>
#include <esp_http_client.h>

// JSON を送受信する間だけ ESP-IDF の HTTPS クライアントを保持する。
class HttpsPost {
 public:
  explicit HttpsPost(const char* url);
  ~HttpsPost();
  HttpsPost(const HttpsPost&) = delete;
  HttpsPost& operator=(const HttpsPost&) = delete;

  bool header(const char* key, const char* value);
  bool open(size_t size);
  bool write(const char* bytes, size_t size);
  int responseStatus();
  int read(char* bytes, size_t size);
  bool complete() const;

 private:
  esp_http_client_handle_t client = nullptr;
};
