// 2. Touch: taps, swipes, long presses and the two back buttons.
//
// poll() reports each finished gesture once. touching() tells where the finger is right now, for dragging and for
// things that must react before the finger lifts.
//
// Try: make a swipe up or down change the brightness with bar.setBrightness(5..100).

#include <Bar349.h>

Bar349 bar;
InputEvent last;
int count = 0;

const char *nameOf(Input type)
{
  switch (type) {
    case Input::Tap: return "Tap";
    case Input::LongPress: return "Long press";
    case Input::SwipeLeft: return "Swipe left";
    case Input::SwipeRight: return "Swipe right";
    case Input::SwipeUp: return "Swipe up";
    case Input::SwipeDown: return "Swipe down";
    case Input::BootButton: return "BOOT button";
    case Input::PowerButton: return "PWR button";
    default: return "Touch me";
  }
}

void setup()
{
  Serial.begin(115200);
  if (!bar.begin()) {
    while (true) delay(1000);
  }
}

void loop()
{
  InputEvent e = bar.poll();
  if (e.type != Input::None) {
    last = e;
    count++;
    Serial.printf("%s at %d,%d\n", nameOf(e.type), e.x, e.y);
  }

  bar.fillScreen(bar.rgb(0, 0, 0));

  bar.setTextSize(5);
  bar.setTextColor(bar.rgb(0, 220, 160));
  bar.setCursor(20, 40);
  bar.print(nameOf(last.type));

  bar.setTextSize(2);
  bar.setTextColor(bar.rgb(150, 150, 150));
  bar.setCursor(20, 110);
  bar.printf("event %d, started at %d,%d", count, last.x, last.y);

  int x, y;
  if (bar.touching(x, y)) {
    bar.drawCircle(x, y, 40, bar.rgb(255, 255, 255));
    bar.fillCircle(x, y, 8, bar.rgb(255, 80, 80));
  }

  bar.show();
  delay(5);
}
