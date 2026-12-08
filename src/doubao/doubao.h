#pragma once

#include <Arduino.h>

// 音声合成とは独立に、対話モデルから返答と次回用の ID を受け取る。
struct DoubaoReply {
  String text;
  String id;
};

bool requestDoubaoReply(const uint8_t* jpeg, size_t jpegSize, const int16_t* pcm,
                        size_t pcmSize, const String& previousId, DoubaoReply& reply,
                        bool& previousIdInvalid);
class PcmReplayBuffer;
bool streamDoubaoSpeech(const String& text, PcmReplayBuffer& replay);
