#include "Bar349.h"

// Pins, panel setup and timings come from Phosphor (which followed Waveshare's Arduino demos), where they are known to
// work on the V2 board. Change them with care.

#include <driver/gpio.h>
#include <driver/ledc.h>
#include <driver/spi_master.h>
#include <esp_lcd_io_spi.h>
#include <esp_lcd_panel_io.h>
#include "ExternLib/axs15231b/esp_lcd_axs15231b.h"
#include "hw/adc_bsp.h"

#define LCD_HOST SPI3_HOST
#define LCD_CS_PIN 9
#define LCD_SCK_PIN 10
#define LCD_D0_PIN 11
#define LCD_D1_PIN 12
#define LCD_D2_PIN 13
#define LCD_D3_PIN 14
#define SPI_CLOCK_HZ (40 * 1000 * 1000)
// V1 and V2 (PCB "Rev1.1") swap two pairs: backlight <-> expander INT, panel reset <-> panel TE.
#define V1_LCD_RST_PIN 21
#define V1_LCD_BL_PIN 8
#define V2_LCD_BL_PIN 42

#define I2C_SCL_PIN 48
#define I2C_SDA_PIN 47
#define TOUCH_SCL_PIN 18
#define TOUCH_SDA_PIN 17
#define TOUCH_ADDR 0x3b
#define BOOT_BTN_PIN 0
#define PWR_BTN_PIN 16

// TCA9554 I/O expander
#define TCA9554_ADDR 0x20
#define TCA_REG_OUTPUT 0x01
#define TCA_REG_CONFIG 0x03
#define EXIO_V2_BACKLIGHT 1
#define EXIO_BATTERY_LATCH 6
#define EXIO_AMP 7

// The panel itself is portrait, 172 wide and 640 tall; show() rotates. Rows go out in chunks of this many native rows.
#define NATIVE_W 172
#define CHUNK_ROWS 32
#define FLUSH_TIMEOUT_MS 500
#define FLUSH_MAX_FAILS 2

#define BRIGHTNESS_MIN_PCT 5
#define BL_DUTY_DIMMEST 150

#define TOUCH_POLL_MS 30
#define SWIPE_MIN_PX 50
#define VSWIPE_MIN_PX 34
#define LONG_PRESS_MS 700
#define DEBOUNCE_MS 30
#define POWER_OFF_HOLD_MS 3000
#define BATTERY_SAMPLE_MS 5000

bool Bar349::begin()
{
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  pinMode(PWR_BTN_PIN, INPUT_PULLUP);
  pwr_armed_ = digitalRead(PWR_BTN_PIN) == HIGH;

  // First, so the board stays on when it runs from the battery and PWR is let go.
  i2c_ = new I2cMasterBus(I2C_SCL_PIN, I2C_SDA_PIN, 0);
  initExpander();

  buffer = (uint16_t *)ps_calloc((size_t)WIDTH * HEIGHT, sizeof(uint16_t));
  for (auto &buf : dma_) {
    buf = (uint16_t *)heap_caps_malloc(NATIVE_W * CHUNK_ROWS * sizeof(uint16_t), MALLOC_CAP_DMA);
  }
  if (!buffer || !dma_[0] || !dma_[1]) {
    Serial.println("bar349: no memory for the canvas (is PSRAM set to OPI?)");
    return false;
  }

  touch_i2c_ = new I2cMasterBus(TOUCH_SCL_PIN, TOUCH_SDA_PIN, 1);
  initTouch();
  Adc_PortInit();
  initPanel();
  initBacklight();
  return true;
}

// ---------- expander: battery switch, amplifier, V2 backlight ----------

void Bar349::initExpander()
{
  expander_mx_ = xSemaphoreCreateMutex();
  i2c_device_config_t cfg = {};
  cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  cfg.device_address = TCA9554_ADDR;
  cfg.scl_speed_hz = 300000;
  if (i2c_master_bus_add_device(i2c_->Get_I2cBusHandle(), &cfg, &expander_) != ESP_OK) {
    expander_ = nullptr;
    Serial.println("bar349: no I/O expander");
    return;
  }
  // Levels first, then make them outputs. The battery switch only stays closed while its bit is high.
  setExpanderBit(EXIO_BATTERY_LATCH, true);
  setExpanderBit(EXIO_AMP, false);
  setExpanderOutput(EXIO_BATTERY_LATCH);
  setExpanderOutput(EXIO_AMP);
}

// The speaker task and loop() both get here, hence the lock around the read-modify-write.
void Bar349::setExpanderBit(int bit, bool on)
{
  if (!expander_) {
    return;
  }
  xSemaphoreTake(expander_mx_, portMAX_DELAY);
  uint8_t value = 0xff;
  i2c_->i2c_read_buff(expander_, TCA_REG_OUTPUT, &value, 1);
  value = on ? value | (1 << bit) : value & ~(1 << bit);
  i2c_->i2c_write_buff(expander_, TCA_REG_OUTPUT, &value, 1);
  xSemaphoreGive(expander_mx_);
}

void Bar349::setExpanderOutput(int bit)
{
  if (!expander_) {
    return;
  }
  uint8_t config = 0xff;
  i2c_->i2c_read_buff(expander_, TCA_REG_CONFIG, &config, 1);
  config &= ~(1 << bit);
  i2c_->i2c_write_buff(expander_, TCA_REG_CONFIG, &config, 1);
}

void Bar349::setAmp(bool on) { setExpanderBit(EXIO_AMP, on); }

// ---------- panel ----------

static bool onFlushDone(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *ctx)
{
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR((SemaphoreHandle_t)ctx, &woken);
  return woken == pdTRUE;
}

void Bar349::initPanel()
{
  // Counts finished transfers; up to two chunks can be in flight (one per DMA buffer).
  flush_done_ = xSemaphoreCreateCounting(2, 0);

  pinMode(V1_LCD_RST_PIN, INPUT_PULLUP);  // an output of the panel on V2; driven only once V1 is known

  spi_bus_config_t bus = {};
  bus.data0_io_num = LCD_D0_PIN;
  bus.data1_io_num = LCD_D1_PIN;
  bus.sclk_io_num = LCD_SCK_PIN;
  bus.data2_io_num = LCD_D2_PIN;
  bus.data3_io_num = LCD_D3_PIN;
  bus.max_transfer_sz = NATIVE_W * CHUNK_ROWS * sizeof(uint16_t);
  ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO));

  esp_lcd_panel_io_handle_t io = nullptr;
  esp_lcd_panel_io_spi_config_t io_cfg = {};
  io_cfg.cs_gpio_num = LCD_CS_PIN;
  io_cfg.dc_gpio_num = -1;
  io_cfg.spi_mode = 3;
  io_cfg.pclk_hz = SPI_CLOCK_HZ;
  io_cfg.trans_queue_depth = 10;
  io_cfg.on_color_trans_done = onFlushDone;
  io_cfg.user_ctx = flush_done_;
  io_cfg.lcd_cmd_bits = 32;
  io_cfg.lcd_param_bits = 8;
  io_cfg.flags.quad_mode = true;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(LCD_HOST, &io_cfg, &io));

  static const uint8_t no_param[] = { 0x00 };
  static const axs15231b_lcd_init_cmd_t init_cmds[] = {
    { 0x11, no_param, 0, 100 },  // sleep out
    { 0x29, no_param, 0, 100 },  // display on
    { 0x35, no_param, 1, 0 },    // TE on, for detectRevision()
  };
  axs15231b_vendor_config_t vendor = {};
  vendor.flags.use_qspi_interface = 1;
  vendor.init_cmds = init_cmds;
  vendor.init_cmds_size = sizeof(init_cmds) / sizeof(init_cmds[0]);

  esp_lcd_panel_dev_config_t panel_cfg = {};
  panel_cfg.reset_gpio_num = -1;
  panel_cfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
  panel_cfg.bits_per_pixel = 16;
  panel_cfg.vendor_config = &vendor;
  ESP_ERROR_CHECK(esp_lcd_new_panel_axs15231b(io, &panel_cfg, &panel_));
  ESP_ERROR_CHECK(esp_lcd_panel_init(panel_));

  detectRevision();
  if (v2_) {
    setExpanderBit(EXIO_V2_BACKLIGHT, true);
    setExpanderOutput(EXIO_V2_BACKLIGHT);
    return;
  }
  // V1 needs a hardware reset, then the setup again. Pin and timing as in Waveshare's V1 demo.
  const gpio_num_t rst = (gpio_num_t)V1_LCD_RST_PIN;
  digitalWrite(rst, HIGH);
  pinMode(rst, OUTPUT);
  gpio_set_level(rst, 1);
  delay(30);
  gpio_set_level(rst, 0);
  delay(250);
  gpio_set_level(rst, 1);
  delay(30);
  pinMode(rst, INPUT_PULLUP);  // let go, so a misdetected V2 does not fight its own output
  ESP_ERROR_CHECK(esp_lcd_panel_init(panel_));
}

// On V2 the panel pulses GPIO21 once a frame (TE); on V1 that pin is the panel's reset input and stays still.
void Bar349::detectRevision()
{
  int edges = 0, last = digitalRead(V1_LCD_RST_PIN);
  const uint32_t t0 = micros();
  while (micros() - t0 < 150000) {
    int v = digitalRead(V1_LCD_RST_PIN);
    if (v != last) edges++;
    last = v;
  }
  // 9 frames at 60 Hz = about 18 edges; far more would be noise
  v2_ = edges >= 6 && edges <= 80;
  Serial.printf("bar349: board %s (te=%d)\n", revision(), edges);
}

// Landscape (x, y) maps to native (171 - y, x). Two DMA buffers take turns: the next chunk is rotated into one while
// the other is still on its way to the panel.
void Bar349::show()
{
  if (!panel_ || !buffer) {
    return;
  }
  while (xSemaphoreTake(flush_done_, 0) == pdTRUE) {
  }  // drop stale "done" counts from a frame that was cut short
  int pending = 0;
  for (int x0 = 0, n = 0; x0 < WIDTH; x0 += CHUNK_ROWS, n++) {
    uint16_t *buf = dma_[n & 1];
    if (pending == 2) {
      if (!waitFlush()) {
        return;
      }
      pending--;
    }
    for (int y = 0; y < HEIGHT; y++) {
      const uint16_t *src = buffer + y * WIDTH + x0;
      uint16_t *dst = buf + (NATIVE_W - 1 - y);
      for (int i = 0; i < CHUNK_ROWS; i++) {
        dst[i * NATIVE_W] = __builtin_bswap16(src[i]);  // the panel wants the high byte first
      }
    }
    esp_lcd_panel_draw_bitmap(panel_, 0, x0, NATIVE_W, x0 + CHUNK_ROWS, buf);
    pending++;
  }
  while (pending-- > 0) {
    if (!waitFlush()) {
      return;
    }
  }
  if (!lit_) {
    lit_ = true;
    if (!off_) applyBrightness(brightness_);
  }
}

// A chunk takes milliseconds. If its "done" never comes, give up on the frame, and restart when that repeats.
bool Bar349::waitFlush()
{
  if (xSemaphoreTake(flush_done_, pdMS_TO_TICKS(FLUSH_TIMEOUT_MS)) == pdTRUE) {
    flush_fails_ = 0;
    return true;
  }
  Serial.println("bar349: display timeout");
  if (++flush_fails_ >= FLUSH_MAX_FAILS) {
    delay(50);
    ESP.restart();
  }
  return false;
}

// ---------- backlight ----------

void Bar349::initBacklight()
{
  ledc_timer_config_t timer = {};
  timer.speed_mode = LEDC_LOW_SPEED_MODE;
  timer.duty_resolution = LEDC_TIMER_8_BIT;
  timer.timer_num = LEDC_TIMER_3;
  timer.freq_hz = 50 * 1000;
  timer.clk_cfg = LEDC_USE_RC_FAST_CLK;
  ledc_timer_config(&timer);

  ledc_channel_config_t channel = {};
  channel.gpio_num = v2_ ? V2_LCD_BL_PIN : V1_LCD_BL_PIN;
  channel.speed_mode = LEDC_LOW_SPEED_MODE;
  channel.channel = LEDC_CHANNEL_1;
  channel.intr_type = LEDC_INTR_DISABLE;
  channel.timer_sel = LEDC_TIMER_3;
  channel.duty = 256;  // active low: dark
  channel.hpoint = 0;
  ledc_channel_config(&channel);
}

void Bar349::setBrightness(int pct)
{
  brightness_ = pct <= 0 ? 0 : constrain(pct, BRIGHTNESS_MIN_PCT, 100);
  if (lit_ && !off_) applyBrightness(brightness_);
}

// Active low: duty 0 is full light, and everything above about 165 of 256 is dark on this LED driver. The curve
// spreads the low levels, where the eye sees the steps.
void Bar349::applyBrightness(int pct)
{
  int duty = 256;
  if (pct > 0) {
    float t = (pct - BRIGHTNESS_MIN_PCT) / (100.0f - BRIGHTNESS_MIN_PCT);
    duty = lroundf(BL_DUTY_DIMMEST * (1 - powf(t, 1.7f)));
  }
  ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, duty);
  ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
}

// ---------- power ----------

void Bar349::powerOff()
{
  off_ = true;
  applyBrightness(0);
  setExpanderBit(EXIO_BATTERY_LATCH, false);
}

void Bar349::updateBattery()
{
  uint32_t now = millis();
  if (!last_battery_ms_ || now - last_battery_ms_ >= BATTERY_SAMPLE_MS) {
    last_battery_ms_ = now;
    Adc_Update();
  }
}

float Bar349::batteryVolts()
{
  updateBattery();
  return Adc_GetSmoothedVoltage();
}

int Bar349::batteryPercent()
{
  updateBattery();
  return Adc_GetBatteryLevel();
}

// ---------- input ----------

InputEvent Bar349::poll()
{
  uint32_t now = millis();
  InputEvent e;
  e.type = pollButtons(now);
  if (e.type != Input::None) {
    return e;
  }
  return pollTouch(now);
}

bool Bar349::touching(int &x, int &y) const
{
  if (!touching_) {
    return false;
  }
  x = x_;
  y = y_;
  return true;
}

// Buttons act on release, so holding PWR to power off never also counts as a press.
Input Bar349::pollButtons(uint32_t now)
{
  Input result = Input::None;

  bool pwr = digitalRead(PWR_BTN_PIN) == LOW;
  if (!pwr_armed_) {
    pwr_armed_ = !pwr;
  } else if (pwr) {
    if (!pwr_down_ms_) {
      pwr_down_ms_ = now;
      pwr_held_ = false;
    }
    if (!pwr_held_ && now - pwr_down_ms_ >= POWER_OFF_HOLD_MS) {
      pwr_held_ = true;
      powerOff();
    }
  } else if (pwr_down_ms_) {
    bool pressed = !pwr_held_ && now - pwr_down_ms_ > DEBOUNCE_MS;
    pwr_down_ms_ = 0;
    if (pressed && off_) {
      off_ = false;
      setExpanderBit(EXIO_BATTERY_LATCH, true);
      applyBrightness(brightness_);
    } else if (pressed) {
      return Input::PowerButton;  // a BOOT release in the same poll is picked up by the next one
    }
  }

  bool boot = digitalRead(BOOT_BTN_PIN) == LOW;
  if (boot) {
    if (!boot_down_ms_) boot_down_ms_ = now;
  } else if (boot_down_ms_) {
    if (now - boot_down_ms_ > DEBOUNCE_MS && !off_) result = Input::BootButton;
    boot_down_ms_ = 0;
  }
  return result;
}

void Bar349::initTouch()
{
  i2c_device_config_t cfg = {};
  cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  cfg.device_address = TOUCH_ADDR;
  cfg.scl_speed_hz = 300000;
  if (i2c_master_bus_add_device(touch_i2c_->Get_I2cBusHandle(), &cfg, &touch_) != ESP_OK) {
    touch_ = nullptr;
    Serial.println("bar349: no touch controller");
  }
}

bool Bar349::readTouch(int &x, int &y)
{
  if (!touch_) {
    return false;
  }
  uint8_t cmd[11] = { 0xb5, 0xab, 0xa5, 0x5a, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x00 };
  uint8_t buf[32] = { 0 };
  if (touch_i2c_->i2c_master_write_read_dev(touch_, cmd, sizeof(cmd), buf, sizeof(buf)) != ESP_OK) {
    return false;
  }
  if (!(buf[1] > 0 && buf[1] < 5)) {  // number of touch points
    return false;
  }
  // Long edge first (0..639), then the short one (0..171), both mirrored against the landscape canvas.
  int along = ((buf[2] & 0x0f) << 8) | buf[3];
  int across = ((buf[4] & 0x0f) << 8) | buf[5];
  x = constrain(WIDTH - 1 - along, 0, WIDTH - 1);
  y = constrain(HEIGHT - 1 - across, 0, HEIGHT - 1);
  return true;
}

InputEvent Bar349::pollTouch(uint32_t now)
{
  InputEvent e;
  if (now - last_touch_poll_ms_ < TOUCH_POLL_MS) {
    return e;
  }
  last_touch_poll_ms_ = now;

  int x = 0, y = 0;
  bool down = !off_ && readTouch(x, y);
  if (down && !touching_) {
    x0_ = x_ = x;
    y0_ = y_ = y;
    touch_down_ms_ = now;
    long_sent_ = false;
  } else if (down) {
    x_ = x;
    y_ = y;
    if (!long_sent_ && abs(x - x0_) + abs(y - y0_) < 20 && now - touch_down_ms_ >= LONG_PRESS_MS) {
      long_sent_ = true;
      e.type = Input::LongPress;
    }
  } else if (touching_ && !long_sent_ && !off_) {
    int dx = x_ - x0_, dy = y_ - y0_;
    if (abs(dx) >= SWIPE_MIN_PX && abs(dx) > abs(dy) * 6 / 5) {
      e.type = dx < 0 ? Input::SwipeLeft : Input::SwipeRight;
    } else if (abs(dy) >= VSWIPE_MIN_PX && abs(dy) > abs(dx)) {
      e.type = dy < 0 ? Input::SwipeUp : Input::SwipeDown;
    } else {
      e.type = Input::Tap;
    }
  }
  touching_ = down;
  e.x = x0_;
  e.y = y0_;
  return e;
}
