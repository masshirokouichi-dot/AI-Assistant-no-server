#pragma once

#include <Arduino.h>

constexpr uint32_t startRecording = 1U << 0;
constexpr uint32_t stopRecording = 1U << 1;

// 録音後のバッファは HTTP タスクが引き取り、送信後に解放する。
extern int16_t* recordedPcm;
extern size_t recordedBytes;

/**
 * 録音用の I²S 入力を準備し、初期化の成否を返す。
 */
bool microInit();
/**
 * 録音の開始と停止の通知を処理し、録音結果を HTTP タスクへ渡す。
 */
void microTask(void*);
