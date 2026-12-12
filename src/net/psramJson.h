#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <memory>

// モデルと TTS の応答バッファおよび JSON 解析領域は PSRAM に確保する。
class PsramAllocator final : public ArduinoJson::Allocator {
 public:
  void* allocate(size_t size) override { return ps_malloc(size); }
  void deallocate(void* ptr) override { free(ptr); }
  void* reallocate(void* ptr, size_t size) override {
    return heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
};

using PsramBuffer = std::unique_ptr<char, decltype(&free)>;
