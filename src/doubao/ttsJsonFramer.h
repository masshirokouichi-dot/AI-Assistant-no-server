#pragma once

#include <stddef.h>

// HTTP チャンクとは独立に、文字列・エスケープを考慮して JSON オブジェクトを区切る。
class TtsJsonFramer {
 public:
  enum class Result { more, object, invalid };

  TtsJsonFramer(char* buffer, size_t capacity) : buffer(buffer), capacity(capacity) {}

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

  size_t size() const { return length; }

 private:
  char* buffer;
  size_t capacity;
  size_t length = 0;
  size_t depth = 0;
  bool inString = false;
  bool escaped = false;
};
