#pragma once

// ESP32 の IPAddress を lwIP のマクロより先に読み込む。
#include <Arduino.h>
#include <esp_http_client.h>

/**
 * JSON を送受信する間だけ ESP-IDF の HTTPS クライアントを保持する。
 * 一つの POST リクエストについて、接続、本文の逐次送受信、終了時の解放をまとめて扱う。
 */
class HttpsPost {
 public:
  /**
   * 指定 URL の HTTPS クライアントを用意する。接続は open() で開始する。
   */
  explicit HttpsPost(const char* url);
  /**
   * クライアントハンドルと接続を解放する。
   */
  ~HttpsPost();
  /**
   * HTTPS クライアントを二重に解放しないよう、コピー構築を禁止する。
   */
  HttpsPost(const HttpsPost&) = delete;
  /**
   * 一つのハンドルを複数のインスタンスで所有しないよう、コピー代入を禁止する。
   */
  HttpsPost& operator=(const HttpsPost&) = delete;

  /**
   * 接続を開く前にリクエストヘッダーを登録する。
   */
  bool header(const char* key, const char* value);
  /**
   * 送信する本文のバイト数を指定して接続する。
   */
  bool open(size_t size);
  /**
   * 指定バイト数のリクエスト本文を書き込む。
   */
  bool write(const char* bytes, size_t size);
  /**
   * 送信後に応答ヘッダーを受信して、HTTP ステータスを返す。
   */
  int responseStatus();
  /**
   * 応答本文を最大 size バイト読み取る。
   */
  int read(char* bytes, size_t size);
  /**
   * HTTP クライアントが応答を最後まで受信したか確認する。
   */
  bool complete() const;

 private:
  esp_http_client_handle_t client = nullptr;
};
