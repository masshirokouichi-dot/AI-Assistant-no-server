#pragma once

#include <Arduino.h>

/**
 * 録音ボタンの押下を扱う割り込み入口。
 */
void startButton();
/**
 * キャッシュ再生ボタンの押下を扱う割り込み入口。
 */
void playerButton();
/**
 * モデル切り替えボタンの押下を扱う割り込み入口。
 */
void modelSwitchButton();
/**
 * 問いかけ、再生、モデル切り替えを処理する FreeRTOS タスクの入口。
 */
void httpTask(void*);
