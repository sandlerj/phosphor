// 3. Animation: a walking pixel-art sprite over a scrolling starfield.
//
// Two ideas to take away:
//  - Move things by speed * elapsed time, not by a fixed step per frame. Then a slower frame does not slow them down.
//  - A sprite can be plain text: one letter per pixel, looked up in a small palette. Several pictures make an animation.
//
// Try: draw your own sprite below. Tap turns the walker around, PWR pauses.

#include <Bar349.h>

Bar349 bar;

const int SPRITE_W = 12, SPRITE_H = 10;
const int SCALE = 8;  // each letter becomes an 8x8 block
const char *const FRAMES[2][SPRITE_H] = {
  {
    "..G......G..",
    "...G....G...",
    "..GGGGGGGG..",
    ".GGWKGGWKGG.",
    ".GGWWGGWWGG.",
    "GGGGGGGGGGGG",
    "G.GGGGGGGG.G",
    "G.G......G.G",
    "..GG....GG..",
    "............",
  },
  {
    "..G......G..",
    "G..G....G..G",
    "G.GGGGGGGG.G",
    "GGGWKGGWKGGG",
    ".GGWWGGWWGG.",
    ".GGGGGGGGGG.",
    "..GGGGGGGG..",
    "...G....G...",
    "..G......G..",
    ".G........G.",
  },
};

uint16_t colorOf(char c)
{
  switch (c) {
    case 'G': return bar.rgb(80, 230, 90);
    case 'W': return bar.rgb(255, 255, 255);
    case 'K': return bar.rgb(20, 20, 60);
    default: return 0;
  }
}

void drawSprite(const char *const *rows, int x, int y)
{
  for (int r = 0; r < SPRITE_H; r++) {
    for (int c = 0; c < SPRITE_W; c++) {
      if (rows[r][c] != '.') {  // '.' is transparent
        bar.fillRect(x + c * SCALE, y + r * SCALE, SCALE, SCALE, colorOf(rows[r][c]));
      }
    }
  }
}

struct Star {
  float x;
  int y;
  float speed;  // pixels per second
};
Star stars[60];

float walkerX = 0;
float direction = 1;
bool paused = false;
uint32_t lastUs;
float fps = 0;

void setup()
{
  Serial.begin(115200);
  if (!bar.begin()) {
    while (true) delay(1000);
  }
  for (Star &s : stars) {
    s = { (float)random(bar.width()), (int)random(bar.height()), (float)random(20, 160) };
  }
  lastUs = micros();
}

void loop()
{
  uint32_t now = micros();
  float dt = (now - lastUs) / 1e6f;  // seconds since the last frame
  lastUs = now;
  fps += (1 / dt - fps) * 0.05f;  // smoothed, or it flickers too much to read

  InputEvent e = bar.poll();
  if (e.type == Input::Tap) direction = -direction;
  if (e.type == Input::PowerButton) paused = !paused;

  if (!paused) {
    for (Star &s : stars) {
      s.x -= s.speed * dt;
      if (s.x < 0) {
        s.x += bar.width();
        s.y = random(bar.height());
      }
    }
    const int right = bar.width() - SPRITE_W * SCALE;
    walkerX += direction * 120 * dt;
    if (walkerX < 0) direction = 1;
    if (walkerX > right) direction = -1;
    walkerX = constrain(walkerX, 0, right);
  }

  bar.fillScreen(bar.rgb(0, 0, 16));
  for (const Star &s : stars) {
    uint8_t level = 60 + s.speed;  // faster looks nearer, so brighter too
    bar.fillRect(s.x, s.y, 2, 2, bar.rgb(level, level, level));
  }
  int frame = (int)(walkerX / 24) % 2;  // steps follow the distance walked, so the feet do not slide
  drawSprite(FRAMES[frame], walkerX, 60);

  bar.setTextSize(2);
  bar.setTextColor(bar.rgb(150, 150, 150));
  bar.setCursor(8, 8);
  bar.printf("%.0f fps", fps);

  bar.show();
}
