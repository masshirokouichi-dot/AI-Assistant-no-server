#pragma once

#include <stddef.h>

/**
 * HTTP チャンクとは独立に、文字列・エスケープを考慮して JSON オブジェクトを区切る。
 * JSON の解析は呼び出し元が行う。このクラスは一イベント分のバイト列の境界だけを管理する。
 */
class TtsJsonFramer {
 public:
  /**
   * 入力の継続、オブジェクトの完成、形式または容量のエラーを表す。
   */
  enum class Result { more, object, invalid };

  /**
   * オブジェクトの受信に使うバッファと容量を登録する。バッファは呼び出し元が管理する。
   */
  TtsJsonFramer(char* buffer, size_t capacity) : buffer(buffer), capacity(capacity) {}

  /**
   * 受信した 1 バイトを取り込み、JSON オブジェクトの終端を判定する。
   * 完成なら object、入力形式や容量に問題があれば invalid、続きが必要なら more を返す。
   */
  Result push(char byte) {
    if (depth == 0) {
      if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n') {
        return Result::more;
      }
      if (byte != '{') {
        return Result::invalid;
      }
      length = 0;
    }
    if (length == capacity) {
      return Result::invalid;
    }
    buffer[length++] = byte;

    if (inString) {
      if (escaped) {
        escaped = false;
      } else if (byte == '\\') {
        escaped = true;
      } else if (byte == '"') {
        inString = false;
      }
    } else if (byte == '"') {
      inString = true;
    } else if (byte == '{') {
      ++depth;
    } else if (byte == '}' && --depth == 0) {
      return Result::object;
    }
    return Result::more;
  }

  /**
   * 現在の JSON オブジェクトのバイト数を返す。終端文字の分は含めない。
   */
  size_t size() const { return length; }

 private:
  char* buffer;
  size_t capacity;
  size_t length = 0;
  size_t depth = 0;
  bool inString = false;
  bool escaped = false;
};
