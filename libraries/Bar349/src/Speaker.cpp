#include "Speaker.h"

#define I2S_MCLK_PIN 7
#define I2S_BCLK_PIN 15
#define I2S_LRC_PIN 46
#define I2S_DOUT_PIN 45
#define ES8311_ADDR 0x18
#define CODEC_VOLUME 80  // loud and still clean on this speaker; setVolume() scales the samples below it

#define OUTPUT_RATE 48000
#define UPSAMPLE (OUTPUT_RATE / Speaker::SAMPLE_RATE)
#define FRAMES 480  // 10 ms
#define FADE_FRAMES 240
#define TONE_PEAK 9000
#define QUEUE_LENGTH 64
#define AMP_OFF_AFTER_MS 2000

bool Speaker::begin(Bar349 &bar)
{
  if (queue_) {
    return true;
  }
  bar_ = &bar;
  if (!initCodec()) {
    Serial.println("speaker: ES8311 not answering");
    return false;
  }
  if (!initI2s()) {
    Serial.println("speaker: I2S failed");
    return false;
  }
  queue_ = xQueueCreate(QUEUE_LENGTH, sizeof(Clip));
  if (!queue_) {
    return false;
  }
  auto task = [](void *self) { static_cast<Speaker *>(self)->run(); };
  return xTaskCreatePinnedToCore(task, "speaker", 4096, this, 3, nullptr, 0) == pdPASS;
}

// Register sequence of the vendor driver, fixed at 48 kHz / 16 bit with MCLK = 256 fs.
bool Speaker::initCodec()
{
  I2cMasterBus &bus = bar_->i2c();
  i2c_device_config_t cfg = {};
  cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  cfg.device_address = ES8311_ADDR;
  cfg.scl_speed_hz = 300000;
  if (i2c_master_bus_add_device(bus.Get_I2cBusHandle(), &cfg, &codec_) != ESP_OK) {
    return false;
  }
  auto write = [&](uint8_t reg, uint8_t val) { return bus.i2c_write_buff(codec_, reg, &val, 1) == ESP_OK; };
  auto read = [&](uint8_t reg) {
    uint8_t val = 0;
    bus.i2c_read_buff(codec_, reg, &val, 1);
    return val;
  };

  bool ok = write(0x00, 0x1F);  // reset
  delay(20);
  ok &= write(0x00, 0x00);
  ok &= write(0x00, 0x80);  // power on
  ok &= write(0x01, 0x3F);  // all clocks
  ok &= write(0x06, read(0x06) & ~(1 << 5));
  ok &= write(0x02, read(0x02) & 0x07);  // clock dividers for 12.288 MHz MCLK
  ok &= write(0x03, 0x10);
  ok &= write(0x04, 0x10);
  ok &= write(0x05, 0x00);
  ok &= write(0x06, (read(0x06) & 0xE0) | 3);
  ok &= write(0x07, read(0x07) & 0xC0);
  ok &= write(0x08, 0xFF);
  ok &= write(0x09, read(0x09) | (3 << 2));  // 16 bit in
  ok &= write(0x0A, read(0x0A) | (3 << 2));  // 16 bit out
  ok &= write(0x0D, 0x01);                   // analog power
  ok &= write(0x0E, 0x02);
  ok &= write(0x12, 0x00);  // DAC on
  ok &= write(0x13, 0x10);  // output driver
  ok &= write(0x1C, 0x6A);
  ok &= write(0x37, 0x08);  // DAC EQ bypass
  ok &= write(0x32, CODEC_VOLUME * 256 / 100 - 1);
  return ok;
}

bool Speaker::initI2s()
{
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan.dma_desc_num = 8;
  chan.dma_frame_num = FRAMES;
  chan.auto_clear = true;  // silence, not a repeated buffer, when nothing is written
  if (i2s_new_channel(&chan, &tx_, nullptr) != ESP_OK) {
    return false;
  }
  i2s_std_config_t cfg = {};
  cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(OUTPUT_RATE);
  cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;
  cfg.gpio_cfg.mclk = (gpio_num_t)I2S_MCLK_PIN;
  cfg.gpio_cfg.bclk = (gpio_num_t)I2S_BCLK_PIN;
  cfg.gpio_cfg.ws = (gpio_num_t)I2S_LRC_PIN;
  cfg.gpio_cfg.dout = (gpio_num_t)I2S_DOUT_PIN;
  cfg.gpio_cfg.din = I2S_GPIO_UNUSED;
  return i2s_channel_init_std_mode(tx_, &cfg) == ESP_OK && i2s_channel_enable(tx_) == ESP_OK;
}

bool Speaker::enqueue(Clip clip)
{
  if (!queue_) {
    return false;
  }
  clip.epoch = epoch_;
  pending_++;
  if (xQueueSend(queue_, &clip, 0) != pdTRUE) {
    pending_--;
    return false;
  }
  return true;
}

bool Speaker::tone(int hz, int ms)
{
  if (ms <= 0) {
    return false;
  }
  return enqueue({ nullptr, (uint32_t)ms, (uint16_t)constrain(hz, 0, 20000), 0 });
}

bool Speaker::play(const Note *notes, size_t count)
{
  for (size_t i = 0; i < count; i++) {
    if (!tone(notes[i].hz, notes[i].ms)) {
      return false;
    }
  }
  return true;
}

bool Speaker::playSamples(const int16_t *samples, size_t count)
{
  if (!samples || !count) {
    return false;
  }
  return enqueue({ samples, (uint32_t)count, 0, 0 });
}

void Speaker::stop() { epoch_++; }

void Speaker::run()
{
  bool amp_on = false;
  for (;;) {
    Clip clip;
    if (xQueueReceive(queue_, &clip, amp_on ? pdMS_TO_TICKS(AMP_OFF_AFTER_MS) : portMAX_DELAY) != pdTRUE) {
      if (amp_on) bar_->setAmp(false);
      amp_on = false;
      continue;
    }
    if (clip.epoch == epoch_) {
      if (!amp_on) {
        bar_->setAmp(true);
        amp_on = true;
        delay(30);
      }
      render(clip);
    }
    pending_--;
  }
}

void Speaker::render(const Clip &clip)
{
  static int16_t out[FRAMES * 2];
  const uint32_t total = clip.samples ? clip.length * UPSAMPLE : clip.length * (OUTPUT_RATE / 1000);
  const float step = 2 * PI * clip.hz / OUTPUT_RATE;
  float phase = 0;
  for (uint32_t pos = 0; pos < total && clip.epoch == epoch_;) {
    const float v = volume_ / 100.0f;
    const float gain = v * v;  // closer to how loudness is heard than a straight line
    int n = 0;
    for (; n < FRAMES && pos < total; n++, pos++) {
      float s;
      if (clip.samples) {
        uint32_t i = pos / UPSAMPLE;
        float frac = (float)(pos % UPSAMPLE) / UPSAMPLE;
        float a = clip.samples[i], b = i + 1 < clip.length ? clip.samples[i + 1] : 0;
        s = a + (b - a) * frac;
      } else {
        uint32_t edge = min(pos, total - 1 - pos);  // short fades, or every note clicks
        s = clip.hz ? sinf(phase) * TONE_PEAK * min(1.0f, (float)edge / FADE_FRAMES) : 0;
        phase += step;
        if (phase > 2 * PI) phase -= 2 * PI;
      }
      out[n * 2] = out[n * 2 + 1] = (int16_t)(s * gain);
    }
    size_t written = 0;
    i2s_channel_write(tx_, out, n * 2 * sizeof(int16_t), &written, 200);
  }
}
