/* 中国語 MultiNet のデータをアプリの読み取り専用領域に配置する。 */
    .section .rodata.model_switch_speech, "a", @progbits
    .balign 16
    .global modelSwitchSpeechData
    .type modelSwitchSpeechData, @object
modelSwitchSpeechData:
    /* プリプロセッサで同じディレクトリのデータを読み込み、起動ディレクトリに依存させない。 */
#include "mn7_cn_data.h"
    .size modelSwitchSpeechData, . - modelSwitchSpeechData
