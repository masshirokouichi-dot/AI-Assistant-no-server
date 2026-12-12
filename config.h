#pragma once

#include <stddef.h>
#include <stdint.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

// 旧版の secrets.h では千問を未設定として扱う。
#ifndef QWEN_API_KEY
#define QWEN_API_KEY ""
#endif
#ifndef QWEN_RESPONSES_URL
#define QWEN_RESPONSES_URL ""
#endif

constexpr char firmwareVersion[] = "1.4.0";

// 元の ESP32-S3 配線に合わせる。
constexpr int modelSwitchButtonPin = 45;
constexpr int startButtonPin = 2;
constexpr int RGBLedPin = 48;
constexpr int BCLK = 38;
constexpr int LRC = 14;
constexpr int DIN = 21;
constexpr int playerButtonPin = 47;
constexpr int volumePin = 1;
constexpr int MIC_WS = 39;
constexpr int MIC_SCK = 40;
constexpr int MIC_SD = 41;

// 録音バッファの容量を録音タスクと音声キャッシュで共有する。
constexpr unsigned recordingSampleRate = 16000;
constexpr unsigned maxRecordingSeconds = 60;
constexpr size_t maxRecordingSamples = recordingSampleRate * maxRecordingSeconds;
constexpr size_t recordingBufferBytes = maxRecordingSamples * sizeof(int16_t);
constexpr unsigned playbackSampleRate = 24000;
constexpr char doubaoModel[] = "doubao-seed-2-1-lite-260915";
constexpr char qwenModel[] = "qwen3.8-omni-flash";
constexpr char doubaoTtsResourceId[] = "seed-tts-2.0";
constexpr char doubaoSpeaker[] = "zh_female_vv_uranus_bigtts";
