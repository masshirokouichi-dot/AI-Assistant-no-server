#pragma once

#include <stddef.h>
#include <stdint.h>

/** 撮影と録音を始める前に、HTTP タスクで認識器を一度だけ準備する。 */
void prepareModelSwitchRecognizer();

/**
 * 録音済みの単一発話が「切换模型」と認識できた場合だけ true を返す。
 * 音声データの所有権は呼び出し元に残り、認識処理では元の PCM を変更しない。
 */
bool isModelSwitchCommand(const int16_t* pcm, size_t byteCount);
