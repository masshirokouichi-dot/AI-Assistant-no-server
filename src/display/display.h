#pragma once

#include <esp_camera.h>

/** ST7789 の上端一行に使用中のモデル ID を表示する。 */
void showCurrentModel(const char* modelName);

/** 撮影した JPEG を縮小し、モデル名の下に表示する。 */
void showLatestPhoto(const camera_fb_t& photo);

/** 応答文をコピーし、写真の代わりに表示する。 */
void showModelReply(const char* answer);

/** Arduino ループから呼び出し、次の一行を表示する。 */
void updateReplyDisplay();
