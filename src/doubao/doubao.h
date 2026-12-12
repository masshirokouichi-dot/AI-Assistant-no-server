#pragma once

#include <Arduino.h>

struct ResponsesProvider;
class PcmReplayBuffer;

// 火山方舟の対話と、豆包のストリーミング音声合成を提供する。
extern const ResponsesProvider doubaoResponses;
bool streamDoubaoSpeech(const String& text, PcmReplayBuffer& replay);
