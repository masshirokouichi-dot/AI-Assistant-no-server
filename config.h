#pragma once

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

constexpr char firmwareVersion[] = "1.3.0";

// 元の ESP32-S3 配線に合わせる。
constexpr int stackCheckButtonPin = 45;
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

constexpr unsigned recordingSampleRate = 16000;
constexpr unsigned playbackSampleRate = 24000;
constexpr char doubaoModel[] = "doubao-seed-2-1-lite-260915";
constexpr char doubaoTtsResourceId[] = "seed-tts-2.0";
constexpr char doubaoSpeaker[] = "zh_female_vv_uranus_bigtts";
