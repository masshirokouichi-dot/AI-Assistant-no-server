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
 * モデル切り替えボタンの入力を初期化する。通知先のタスク生成後に呼ぶ。
 */
void initModelSwitchButton();
/**
 * モデル切り替えボタンを読み取り、短押しと長押しの要求を送る。
 */
void pollModelSwitchButton();
/**
 * 問いかけ、再生、モデル切り替えを処理する FreeRTOS タスクの入口。
 */
void httpTask(void*);
