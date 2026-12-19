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

constexpr char firmwareVersion[] = "1.6.4";

// マイクの信号線は基板右側の上から WS、SCK、SD の順に並ぶ。
constexpr int MIC_WS = 2;
constexpr int MIC_SCK = 42;
constexpr int MIC_SD = 41;

// アンプの信号線はマイクの直下に LRC、BCLK、DIN の順に並ぶ。
constexpr int LRC = 40;
constexpr int BCLK = 39;
constexpr int DIN = 38;

// 録音と再生のボタンを使う。
constexpr int startButtonPin = 21;
constexpr int playerButtonPin = 47;

// SPI 液晶の信号線。BLK は 3.3 V に直結する。
constexpr int lcdClockPin = 19;
constexpr int lcdMosiPin = 20;
constexpr int lcdResetPin = 14;
constexpr int lcdDataCommandPin = 3;
constexpr int lcdChipSelectPin = 46;

// ボリュームは ADC1 で読み取り、状態は基板上の RGB LED で表示する。
constexpr int volumePin = 1;
constexpr int RGBLedPin = 48;

// 録音バッファの容量を録音タスクと音声キャッシュで共有する。
constexpr unsigned recordingSampleRate = 16000;
constexpr unsigned maxRecordingSeconds = 60;
constexpr size_t maxRecordingSamples = recordingSampleRate * maxRecordingSeconds;
constexpr size_t recordingBufferBytes = maxRecordingSamples * sizeof(int16_t);
constexpr unsigned playbackSampleRate = 24000;
constexpr char doubaoModel[] = "doubao-seed-2-1-lite-260915";
constexpr char qwenModel[] = "qwen3.8-omni-flash";
constexpr char doubaoTtsResourceId[] = "seed-tts-2.0";
// 豆包 TTS の話者を回答元ごとに指定する。豆包は Vivi 2.0、千問は云舟 2.0 を使う。
constexpr char doubaoSpeaker[] = "zh_female_vv_uranus_bigtts";
constexpr char qwenSpeaker[] = "zh_male_m191_uranus_bigtts";
