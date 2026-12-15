#pragma once

#include <Arduino.h>

struct ResponsesProvider;
class PcmReplayBuffer;

// 火山方舟の対話と、豆包のストリーミング音声合成を提供する。
extern const ResponsesProvider doubaoResponses;
/**
 * 指定した話者でテキストを音声合成し、その場で再生しながら次の再生用の PCM を保存する。
 */
bool streamDoubaoSpeech(const String& text, const char* speaker, PcmReplayBuffer& replay);
