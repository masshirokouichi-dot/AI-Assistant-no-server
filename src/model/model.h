#pragma once

#include <Arduino.h>

enum class ChatModel : uint8_t {
  doubao,
  qwen
};

// 音声合成とは独立に、対話モデルから返答と次回用の ID を受け取る。
struct ModelReply {
  String text;
  String id;
};

const char* chatModelId(ChatModel model);
bool chatModelConfigured(ChatModel model);

bool requestModelReply(ChatModel model, const uint8_t* jpeg, size_t jpegSize,
                       const int16_t* pcm, size_t pcmSize, const String& previousId,
                       ModelReply& reply, bool& previousIdInvalid);
bool requestModelText(ChatModel model, const String& previousId, const char* instructions,
                      const String& input, ModelReply& reply, bool& previousIdInvalid);
