#pragma once

#include <Arduino.h>

bool playerInit();
void playerTask(void*);

// 受信側で分割境界を吸収し、I2S には常に 16 bit サンプル単位で渡す。
class PcmStream {
 public:
  bool write(const uint8_t* data, size_t size);
  bool finish(bool complete);

 private:
  static constexpr size_t blockSize = 1024;
  uint8_t buffer[blockSize];
  size_t used = 0;
};
