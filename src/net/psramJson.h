#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <memory>

/**
 * モデルと TTS の応答バッファおよび JSON 解析領域は PSRAM に確保する。
 * ArduinoJson の割り当て先を PSRAM に指定するための実装。
 */
class PsramAllocator final : public ArduinoJson::Allocator {
 public:
  /**
   * ArduinoJson の使用領域を PSRAM に確保し、割り当て結果を返す。
   */
  void* allocate(size_t size) override { return ps_malloc(size); }
  /**
   * ArduinoJson が使用し終えた割り当てを解放する。
   */
  void deallocate(void* ptr) override { free(ptr); }
  /**
   * ArduinoJson の領域を PSRAM 上で必要なサイズへ変更し、割り当て結果を返す。
   */
  void* reallocate(void* ptr, size_t size) override {
    return heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
};

using PsramBuffer = std::unique_ptr<char, decltype(&free)>;
