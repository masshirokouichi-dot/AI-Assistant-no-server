/* 液晶用のフォントをフラッシュの読み取り専用領域に配置する。 */
    .section .rodata.lcd_reply_font, "a", @progbits
    .balign 4
    .global replyFontData
    .type replyFontData, @object
replyFontData:
#include "replyFontData.h"
    .size replyFontData, . - replyFontData
