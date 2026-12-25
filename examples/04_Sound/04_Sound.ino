// 4. Sound: a touch piano, a melody and a sampled drum.
//
// Sounds are queued and played in the background, so none of these calls hold up the screen.
//   touch a key       one note
//   BOOT              melody
//   PWR               drum sample
//   swipe up / down   volume
//
// Try: write your own melody below, or convert a WAV into an array (see the README) for playSamples().

#include <Bar349.h>
#include <Speaker.h>

Bar349 bar;
Speaker speaker;

const int KEYS = 8;
const int KEY_HZ[KEYS] = { 262, 294, 330, 349, 392, 440, 494, 523 };
const char *const KEY_NAME[KEYS] = { "C", "D", "E", "F", "G", "A", "B", "C" };

// { frequency in Hz, length in ms }; frequency 0 is a rest
const Note MELODY[] = { { 392, 140 }, { 523, 140 }, { 659, 140 }, { 784, 260 }, { 0, 60 }, { 659, 140 }, { 784, 420 } };

const int DRUM_LENGTH = Speaker::SAMPLE_RATE / 4;  // a quarter of a second
int16_t drum[DRUM_LENGTH];

// A falling sine with a burst of noise at the start: a simple kick drum.
void makeDrum()
{
  float phase = 0;
  for (int i = 0; i < DRUM_LENGTH; i++) {
    float left = 1 - (float)i / DRUM_LENGTH;
    phase += 2 * PI * (60 + 140 * left * left * left) / Speaker::SAMPLE_RATE;
    float noise = i < 300 ? random(-3000, 3000) * (1 - i / 300.0f) : 0;
    drum[i] = 18000 * left * left * sinf(phase) + noise;
  }
}

void setup()
{
  Serial.begin(115200);
  if (!bar.begin()) {
    while (true) delay(1000);
  }
  if (!speaker.begin(bar)) {
    Serial.println("no sound");
  }
  makeDrum();
}

void loop()
{
  InputEvent e = bar.poll();
  if (e.type == Input::BootButton) {
    speaker.stop();
    speaker.play(MELODY);
  }
  if (e.type == Input::PowerButton) {
    speaker.stop();
    speaker.playSamples(drum, DRUM_LENGTH);
  }
  if (e.type == Input::SwipeUp) speaker.setVolume(speaker.volume() + 10);
  if (e.type == Input::SwipeDown) speaker.setVolume(speaker.volume() - 10);

  // Play when the finger lands (a Tap event would only come when it lifts).
  static bool wasTouching = false;
  const int keyW = bar.width() / KEYS;
  int x, y, pressed = -1;
  bool touching = bar.touching(x, y);
  if (touching) {
    pressed = x / keyW;
    if (!wasTouching) {
      speaker.stop();
      speaker.tone(KEY_HZ[pressed], 250);
    }
  }
  wasTouching = touching;

  bar.fillScreen(bar.rgb(0, 0, 0));
  bar.setTextSize(2);
  bar.setTextColor(bar.rgb(150, 150, 150));
  bar.setCursor(8, 6);
  bar.printf("volume %d%%   BOOT: melody   PWR: drum", speaker.volume());
  bar.setTextSize(3);
  for (int k = 0; k < KEYS; k++) {
    uint16_t color = k == pressed ? bar.rgb(255, 176, 0) : bar.rgb(235, 235, 235);
    bar.fillRoundRect(k * keyW + 3, 30, keyW - 6, bar.height() - 34, 8, color);
    bar.setTextColor(bar.rgb(0, 0, 0));
    bar.setCursor(k * keyW + keyW / 2 - 8, 134);
    bar.print(KEY_NAME[k]);
  }

  bar.show();
  delay(5);
}
