#pragma once

#include <stdint.h>

constexpr int replyLineHeight = 18;

/** UTF-8 の回答から一行分を読み、左端が上位ビットの白黒ビットマップを作る。 */
void renderReplyLine(uint8_t* bitmap, int width, int margin, const char*& text);
