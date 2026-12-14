#include "replyText.h"

#include <algorithm>

extern "C" const uint16_t replyFontData[];

namespace {
// 半角 ASCII は 8 画素、それ以外は 16 画素の送り幅を使う。
constexpr int fontHeight = 16;
constexpr int asciiWidth = 8;
constexpr int fullWidth = 16;
constexpr uint32_t replacement = '?';

/** UTF-8 を一文字読み、壊れたバイト列は代替文字へ置き換える。 */
uint32_t readCodepoint(const char*& text) {
  const uint8_t lead = static_cast<uint8_t>(*text++);
  if (lead < 0x80) {
    return lead;
  }

  // 先頭バイトから後続バイト数と、過長表現を除くための最小値を決める。
  int remaining;
  uint32_t codepoint;
  uint32_t minimum;
  if (lead >= 0xc2 && lead <= 0xdf) {
    remaining = 1;
    codepoint = lead & 0x1f;
    minimum = 0x80;
  } else if (lead >= 0xe0 && lead <= 0xef) {
    remaining = 2;
    codepoint = lead & 0x0f;
    minimum = 0x800;
  } else if (lead >= 0xf0 && lead <= 0xf4) {
    remaining = 3;
    codepoint = lead & 0x07;
    minimum = 0x10000;
  } else {
    return replacement;
  }

  for (int i = 0; i < remaining; ++i) {
    const uint8_t next = static_cast<uint8_t>(text[i]);
    if ((next & 0xc0) != 0x80) {
      // 次の文字の先頭候補は消費せず、次回の読み取りに残す。
      return replacement;
    }
    codepoint = (codepoint << 6) | (next & 0x3f);
  }
  text += remaining;
  if (codepoint < minimum || codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
    return replacement;
  }
  return codepoint;
}

/** コードポイント順の表から、文字に対応する16行の画素データを探す。 */
const uint16_t* glyphRows(uint32_t codepoint) {
  // 先頭の一語は文字数で、その直後にコードポイント表と字形が並ぶ。
  const uint16_t* first = replyFontData + 1;
  const uint16_t* end = first + replyFontData[0];
  const uint16_t* found = std::lower_bound(first, end, codepoint);
  if (found == end || *found != codepoint) {
    // 収録範囲外の文字も読み飛ばさず、代替字形で表示する。
    found = std::lower_bound(first, end, replacement);
  }
  return end + (found - first) * fontHeight;
}
}

/** 改行を維持し、次の文字が右端に収まらないときは次の行へ送る。 */
void renderReplyLine(uint8_t* bitmap, int width, int margin, const char*& text) {
  const int rowBytes = (width + 7) / 8;
  // スクロール用に再利用する行にも、前の文字が残らないようにする。
  std::fill_n(bitmap, rowBytes * replyLineHeight, 0);

  int x = margin;
  while (*text) {
    const char* start = text;
    auto codepoint = readCodepoint(text);
    if (codepoint == '\r' || codepoint == '\n') {
      // CRLF は一つの改行として扱う。
      if (codepoint == '\r' && *text == '\n') {
        ++text;
      }
      break;
    }
    if (codepoint == '\t') {
      codepoint = ' ';
    }
    if (codepoint < ' ' || codepoint == 0x7f) {
      continue;
    }

    const int advance = codepoint < 0x80 ? asciiWidth : fullWidth;
    if (x + advance > width - margin) {
      text = start;
      break;
    }

    const uint16_t* glyph = glyphRows(codepoint);
    for (int y = 0; y < fontHeight; ++y) {
      // 文字の上下に一画素ずつ余白を残す。
      uint8_t* row = bitmap + (y + 1) * rowBytes;
      for (int column = 0; column < advance; ++column) {
        if (glyph[y] & (0x8000U >> column)) {
          const int pixel = x + column;
          row[pixel / 8] |= 0x80U >> (pixel % 8);
        }
      }
    }
    x += advance;
  }
}
