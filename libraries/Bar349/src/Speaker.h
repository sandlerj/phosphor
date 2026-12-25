#pragma once

// Tones and short samples on the bar's speaker (ES8311 codec + amplifier). Sounds are queued and played by a
// background task, so every call returns at once and animations keep running.

#include <Arduino.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <driver/i2s_std.h>
#include "Bar349.h"

struct Note {
  uint16_t hz;  // 0 = silence
  uint16_t ms;
};

class Speaker {
 public:
  static constexpr int SAMPLE_RATE = 16000;  // what playSamples() expects

  // After bar.begin().
  bool begin(Bar349 &bar);

  // These add to the queue (64 sounds, each note is one) and return false when it is full.
  bool tone(int hz, int ms);
  bool play(const Note *notes, size_t count);
  template <size_t N> bool play(const Note (&notes)[N]) { return play(notes, N); }
  // 16-bit mono at SAMPLE_RATE. The samples are not copied: keep them in a static or const array.
  bool playSamples(const int16_t *samples, size_t count);

  void stop();  // silences the current sound and drops the queue
  bool playing() const { return pending_ > 0; }

  void setVolume(int pct) { volume_ = constrain(pct, 0, 100); }
  int volume() const { return volume_; }

 private:
  struct Clip {
    const int16_t *samples;  // nullptr = tone
    uint32_t length;         // samples, or milliseconds for a tone
    uint16_t hz;
    uint32_t epoch;
  };

  bool initCodec();
  bool initI2s();
  bool enqueue(Clip clip);
  void run();
  void render(const Clip &clip);

  Bar349 *bar_ = nullptr;
  i2c_master_dev_handle_t codec_ = nullptr;
  i2s_chan_handle_t tx_ = nullptr;
  QueueHandle_t queue_ = nullptr;
  std::atomic<int> pending_{ 0 };
  std::atomic<uint32_t> epoch_{ 0 };  // stop() moves it on; clips queued before that are skipped
  std::atomic<int> volume_{ 60 };
};
