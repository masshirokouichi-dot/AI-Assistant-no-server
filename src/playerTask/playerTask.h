#pragma once

#include <Arduino.h>

/**
 * I²S 出力と再生データの受け渡しに必要な資源を確保する。
 */
bool playerInit();
/**
 * 再生キューから音声を取り出し、I²S に送るタスクの入口。
 */
void playerTask(void*);

/**
 * 受信側で分割境界を吸収し、I2S には常に 16 bit サンプル単位で渡す。
 * 受信した音声とキャッシュした音声で共用する。書き込みの最後は finish() で終端を通知する。
 */
class PcmStream {
 public:
  /**
   * PCM を書き込み、再生キューに送り切れなければ false を返す。
   */
  bool write(const uint8_t* data, size_t size);
  /**
   * 残りの PCM を送って再生終了を待つ。complete には入力が正常に終了したかを渡す。
   */
  bool finish(bool complete);

 private:
  static constexpr size_t blockSize = 1024;
  uint8_t buffer[blockSize];
  size_t used = 0;
};

/**
 * 起動中に最後の合成音声を PSRAM に保持し、同じ再生キューへ送り直す。
 * キャッシュは応答ごとに入れ替える。保存した PCM は元の音量のまま保持する。
 */
class PcmReplayBuffer {
 public:
  /**
   * 音声をまだ保存していない空のキャッシュを作る。
   */
  PcmReplayBuffer() = default;
  /**
   * キャッシュが所有する PSRAM を解放する。
   */
  ~PcmReplayBuffer();

  /**
   * PSRAM のブロック列は一つのタスクだけが所有する。
   * 同じ PCM ブロックを二つのキャッシュが所有しないよう、コピー構築を禁止する。
   */
  PcmReplayBuffer(const PcmReplayBuffer&) = delete;
  /**
   * コピー代入を禁止し、ブロックの所有権を元のキャッシュに保つ。
   */
  PcmReplayBuffer& operator=(const PcmReplayBuffer&) = delete;

  /**
   * 保存済み音声を破棄し、次の音声用にキャッシュを空にする。
   */
  void clear();
  /**
   * 次の再生用として指定バイト数の PCM を保存する。
   */
  void append(const uint8_t* data, size_t size);
  /**
   * 保存済み音声を再生し、再生結果を返す。
   */
  bool play() const;

 private:
  struct Chunk;
  Chunk* first = nullptr;
  Chunk* last = nullptr;
  bool accepting = true;
};
