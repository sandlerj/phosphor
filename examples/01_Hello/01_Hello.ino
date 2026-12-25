// 1. Hello: put text and shapes on the screen.
//
// The pattern every sketch here follows: draw everything onto the canvas, then call show() to send it to the panel.
// All drawing calls are Adafruit GFX: https://learn.adafruit.com/adafruit-gfx-graphics-library
//
// Try: change the text and colours, or draw a circle with bar.fillCircle(x, y, radius, colour).

#include <Bar349.h>

Bar349 bar;

void setup()
{
  Serial.begin(115200);
  if (!bar.begin()) {
    while (true) delay(1000);  // the reason is on the serial monitor
  }
}

void loop()
{
  // Always poll, even if you ignore the result: it also handles "hold PWR for 3 s to switch off".
  bar.poll();

  bar.fillScreen(bar.rgb(0, 0, 0));

  // Text size 1 is 6x8 pixels a letter; size 5 is 30x40.
  bar.setTextSize(5);
  bar.setTextColor(bar.rgb(255, 176, 0));
  bar.setCursor(20, 20);
  bar.print("Hello, world!");

  bar.setTextSize(2);
  bar.setTextColor(bar.rgb(150, 150, 150));
  bar.setCursor(20, 80);
  bar.printf("board %s   up %lu s", bar.revision(), millis() / 1000);
  bar.setCursor(20, 104);
  bar.printf("battery %d%%  %.2f V", bar.batteryPercent(), bar.batteryVolts());

  // A stripe fading from red through green to blue.
  for (int x = 0; x < bar.width(); x++) {
    uint8_t phase = x * 255 / bar.width();
    uint8_t r = phase < 128 ? 255 - phase * 2 : 0;
    uint8_t g = phase < 128 ? phase * 2 : 510 - phase * 2;
    uint8_t b = phase < 128 ? 0 : phase * 2 - 255;
    bar.drawFastVLine(x, 148, 12, bar.rgb(r, g, b));
  }

  bar.show();
  delay(20);
}
