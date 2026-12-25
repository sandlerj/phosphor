#pragma once

// Waveshare ESP32-S3-Touch-LCD-3.49 as one object: a 640x172 RGB565 canvas you draw on with the Adafruit GFX calls,
// plus touch, the two back buttons, the backlight and the battery. The speaker is in Speaker.h.
//
//   Bar349 bar;
//   setup():  bar.begin();
//   loop():   InputEvent e = bar.poll();  ...draw...;  bar.show();
//
// Call everything here from setup()/loop() only; setAmp() is the exception.

#include <Arduino.h>
#include <Adafruit_GFX.h>
#include <esp_lcd_panel_ops.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "hw/i2c_bsp.h"

enum class Input : uint8_t { None, Tap, LongPress, SwipeLeft, SwipeRight, SwipeUp, SwipeDown, BootButton, PowerButton };

struct InputEvent {
  Input type = Input::None;
  int x = 0, y = 0;  // where the touch started; 0, 0 for the buttons
};

class Bar349 : public GFXcanvas16 {
 public:
  static constexpr int WIDTH = 640;
  static constexpr int HEIGHT = 172;

  static constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) { return ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3); }

  Bar349() : GFXcanvas16(WIDTH, HEIGHT, false) {}

  // False if there is no memory for the canvas (is PSRAM set to "OPI"?).
  bool begin();

  // Sends the canvas to the panel. Drawing is invisible until this is called.
  void show();

  // Call often (every loop). Returns at most one event; Input::None most of the time.
  // Holding PWR for 3 s is handled here: it calls powerOff().
  InputEvent poll();

  // The finger as of the last poll(): true while touching. For things that must react before the finger lifts.
  bool touching(int &x, int &y) const;

  // 0 = dark, otherwise 5..100.
  void setBrightness(int pct);
  int brightness() const { return brightness_; }

  // Dark screen, then the battery switch opens. On USB power the board keeps running; a PWR tap lights it up again.
  void powerOff();

  float batteryVolts();
  int batteryPercent();

  // "v1" or "v2", detected in begin().
  const char *revision() const { return v2_ ? "v2" : "v1"; }

  // For other drivers on the main bus (RTC 0x51, motion sensor 0x6b). Valid after begin().
  I2cMasterBus &i2c() { return *i2c_; }
  void setAmp(bool on);

 private:
  void initExpander();
  void setExpanderBit(int bit, bool on);
  void setExpanderOutput(int bit);
  void initTouch();
  void initPanel();
  void detectRevision();
  void initBacklight();
  void applyBrightness(int pct);
  bool waitFlush();
  bool readTouch(int &x, int &y);
  Input pollButtons(uint32_t now);
  InputEvent pollTouch(uint32_t now);
  void updateBattery();

  I2cMasterBus *i2c_ = nullptr;        // expander, codec, RTC, motion sensor
  I2cMasterBus *touch_i2c_ = nullptr;  // touch has its own bus
  i2c_master_dev_handle_t expander_ = nullptr;
  i2c_master_dev_handle_t touch_ = nullptr;
  SemaphoreHandle_t expander_mx_ = nullptr;
  esp_lcd_panel_handle_t panel_ = nullptr;
  SemaphoreHandle_t flush_done_ = nullptr;
  uint16_t *dma_[2] = {};
  int flush_fails_ = 0;
  bool v2_ = false;

  int brightness_ = 70;
  bool lit_ = false;  // the light stays off until the first show(), so no garbage is seen at boot
  bool off_ = false;  // after powerOff()

  uint32_t pwr_down_ms_ = 0, boot_down_ms_ = 0;
  bool pwr_held_ = false;
  bool pwr_armed_ = false;  // PWR may still be down from switching the board on: wait for its release first

  uint32_t last_touch_poll_ms_ = 0, touch_down_ms_ = 0;
  bool touching_ = false, long_sent_ = false;
  int x0_ = 0, y0_ = 0, x_ = 0, y_ = 0;

  uint32_t last_battery_ms_ = 0;
};
