#pragma once

#include <Arduino.h>

/**
 * 対話リクエストの送信先として選べるモデル。
 */
enum class ChatModel : uint8_t {
  doubao,
  qwen
};

/** 要約の生成と、切り替え先への要約の引き継ぎを区別する。 */
enum class TextRequestPurpose : uint8_t {
  summary,
  handoff
};

/**
 * 音声合成とは独立に、対話モデルから返答と次回用の ID を受け取る。
 */
struct ModelReply {
  String text;
  String id;
};

/**
 * 設定やログに使う API のモデル名を取得する。
 */
const char* chatModelId(ChatModel model);
/**
 * 指定モデルの認証情報と接続先が設定されているか確認する。
 */
bool chatModelConfigured(ChatModel model);

/**
 * 画像・録音を使う対話リクエストを送信し、回答と応答 ID を reply に格納する。
 */
bool requestModelReply(ChatModel model, const uint8_t* jpeg, size_t jpegSize,
                       const int16_t* pcm, size_t pcmSize, const String& previousId,
                       ModelReply& reply, bool& previousIdInvalid);
/**
 * テキストのみのリクエストを送信し、回答と応答 ID を reply に格納する。
 */
bool requestModelText(ChatModel model, const String& previousId, const char* instructions,
                      const String& input, ModelReply& reply, bool& previousIdInvalid,
                      TextRequestPurpose purpose = TextRequestPurpose::summary);
