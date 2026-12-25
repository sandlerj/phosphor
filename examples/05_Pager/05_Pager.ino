// 5. Pager: a phone sends text over Bluetooth LE; the bar chimes, rings a bell and shows it.
//
// It speaks the "Nordic UART Service", a common way to send text over BLE, so generic phone apps can talk to it.
// The README shows how with nRF Connect. NOTE: there is no pairing, so anyone in range can send a page.
//
//   tap                 acknowledge: stops the alert and sends "ACK" to the phone
//   swipe left / right  older / newer pages (the last 8 are kept until the board restarts)
//   BOOT                test page, no phone needed
//   PWR                 screen on / off

#include <Bar349.h>
#include <Speaker.h>
#include <BLEDevice.h>

const char *const DEVICE_NAME = "Bar Pager";
const char *const SERVICE_UUID = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E";
const char *const RX_UUID = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E";  // phone -> bar
const char *const TX_UUID = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E";  // bar -> phone

const int MAX_TEXT = 240;
const int HISTORY = 8;
const int BRIGHTNESS = 70;
const int CHIMES = 3;
const uint32_t CHIME_EVERY_MS = 3000;
const Note CHIME[] = { { 880, 110 }, { 1175, 110 }, { 1568, 220 } };

struct Page {
  char text[MAX_TEXT + 1];
  uint32_t receivedMs;
  bool acked;
};

Bar349 bar;
Speaker speaker;

Page pages[HISTORY];  // pages[0] is the newest
int pageCount = 0;
int shown = 0;

bool alerting = false;
uint32_t alertStartMs = 0;
int chimesPlayed = 0;

QueueHandle_t inbox;
BLECharacteristic *tx;
volatile bool connected = false;

// ---------- Bluetooth ----------
// These callbacks run on the Bluetooth task, not in loop(). They only copy data; loop() does the drawing and sound.

// Fits the text into a Page: the built-in font is ASCII only, so typographic quotes and dashes are simplified and
// anything else becomes '?'.
void copyText(Page &page, const uint8_t *in, size_t length)
{
  size_t n = 0;
  for (size_t i = 0; i < length && n < MAX_TEXT;) {
    uint8_t c = in[i++];
    if (c < 0x80) {
      if (c >= ' ' && c != 0x7f) page.text[n++] = c;
      else if (c == '\n' || c == '\t') page.text[n++] = c == '\t' ? ' ' : c;
      continue;
    }
    uint32_t code = c >= 0xf0 ? c & 0x07 : c >= 0xe0 ? c & 0x0f : c & 0x1f;
    while (i < length && (in[i] & 0xc0) == 0x80) {
      code = code << 6 | (in[i++] & 0x3f);
    }
    switch (code) {
      case 0x2018: case 0x2019: page.text[n++] = '\''; break;
      case 0x201c: case 0x201d: page.text[n++] = '"'; break;
      case 0x2013: case 0x2014: page.text[n++] = '-'; break;
      case 0x00a0: page.text[n++] = ' '; break;
      default: page.text[n++] = '?';
    }
  }
  while (n > 0 && (page.text[n - 1] == ' ' || page.text[n - 1] == '\n')) n--;
  page.text[n] = 0;
}

class RxCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *rx) override
  {
    String value = rx->getValue();
    Page page = {};
    copyText(page, (const uint8_t *)value.c_str(), value.length());
    if (page.text[0]) xQueueSend(inbox, &page, 0);
  }
};

class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *) override { connected = true; }
  void onDisconnect(BLEServer *) override { connected = false; }
};

void startBluetooth()
{
  BLEDevice::init(DEVICE_NAME);
  BLEDevice::setMTU(517);  // allows long pages in one write

  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ServerCallbacks());
  server->advertiseOnDisconnect(true);

  BLEService *service = server->createService(SERVICE_UUID);
  tx = service->createCharacteristic(TX_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  BLECharacteristic *rx = service->createCharacteristic(
      RX_UUID, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  rx->setCallbacks(new RxCallbacks());
  service->start();

  BLEAdvertising *advertising = BLEDevice::getAdvertising();
  advertising->addServiceUUID(SERVICE_UUID);
  advertising->setScanResponse(true);  // the name does not fit next to the long UUID
  BLEDevice::startAdvertising();
}

// ---------- pages ----------

void addPage(const Page &page)
{
  memmove(&pages[1], &pages[0], sizeof(Page) * (HISTORY - 1));
  pages[0] = page;
  pages[0].receivedMs = millis();
  if (pageCount < HISTORY) pageCount++;
  shown = 0;
  alerting = true;
  alertStartMs = millis();
  chimesPlayed = 0;
  speaker.stop();
  bar.setBrightness(BRIGHTNESS);
}

void acknowledge()
{
  if (!pageCount || pages[shown].acked) return;
  pages[shown].acked = true;
  alerting = false;
  speaker.stop();
  if (connected) {
    tx->setValue("ACK\n");
    tx->notify();
  }
}

void updateAlert()
{
  if (!alerting) return;
  uint32_t elapsed = millis() - alertStartMs;
  if (chimesPlayed < CHIMES && elapsed >= chimesPlayed * CHIME_EVERY_MS) {
    speaker.play(CHIME);
    chimesPlayed++;
  }
  if (elapsed >= CHIMES * CHIME_EVERY_MS) alerting = false;
}

// ---------- drawing ----------

// Breaks the text at spaces so that it fits `columns` letters a line. Returns the number of lines; draws when asked.
int wrapText(const char *text, int columns, int x, int y, int lineHeight, bool draw)
{
  int lines = 0;
  while (*text) {
    int length = 0, lastSpace = -1;
    while (text[length] && text[length] != '\n' && length < columns) {
      if (text[length] == ' ') lastSpace = length;
      length++;
    }
    bool wordCut = text[length] && text[length] != '\n' && text[length] != ' ';
    if (wordCut && lastSpace > 0) length = lastSpace;
    if (draw) {
      bar.setCursor(x, y + lines * lineHeight);
      bar.write((const uint8_t *)text, length);
    }
    lines++;
    text += length;
    if (*text == ' ' || *text == '\n') text++;
  }
  return lines;
}

void drawBell(int cx, int top, float swing, uint16_t color)
{
  int shift = lroundf(swing * 10);  // the bottom moves, the top stays: looks like swinging
  bar.fillCircle(cx, top + 6, 6, color);
  bar.fillCircle(cx + shift / 3, top + 28, 20, color);
  bar.fillTriangle(cx + shift / 3 - 20, top + 28, cx + shift / 3 + 20, top + 28, cx + shift - 34, top + 66, color);
  bar.fillTriangle(cx + shift / 3 + 20, top + 28, cx + shift + 34, top + 66, cx + shift - 34, top + 66, color);
  bar.fillCircle(cx + shift * 2, top + 74, 8, color);
}

void draw()
{
  const uint16_t amber = bar.rgb(255, 176, 0), grey = bar.rgb(130, 130, 130), white = bar.rgb(255, 255, 255);
  bar.fillScreen(0);

  bar.setTextSize(2);
  bar.setTextColor(connected ? bar.rgb(80, 160, 255) : grey);
  bar.setCursor(8, 6);
  bar.print(connected ? "connected" : "waiting for phone");
  bar.setTextColor(grey);
  bar.setCursor(bar.width() - 56, 6);
  bar.printf("%3d%%", bar.batteryPercent());

  if (!pageCount) {
    bar.setTextSize(4);
    bar.setTextColor(amber);
    bar.setCursor(20, 60);
    bar.print(DEVICE_NAME);
    bar.setTextSize(2);
    bar.setTextColor(grey);
    bar.setCursor(20, 110);
    bar.print("No pages yet. BOOT sends a test page.");
    return;
  }

  const Page &page = pages[shown];
  bar.setCursor(250, 6);
  bar.printf("%d/%d  %lu min ago%s", shown + 1, pageCount, (millis() - page.receivedMs) / 60000, page.acked ? "  ok" : "");

  int left = 8;
  if (alerting && shown == 0) {
    float t = (millis() - alertStartMs) / 1000.0f;
    drawBell(56, 50, sinf(t * 14), amber);
    left = 116;
  }

  // The largest text size that fits; size 1 always does.
  const int top = 32;
  for (int size = 4; size >= 1; size--) {
    int columns = (bar.width() - left - 8) / (6 * size), lineHeight = 8 * size + 3;
    if (size > 1 && wrapText(page.text, columns, left, top, lineHeight, false) * lineHeight > bar.height() - top) continue;
    bar.setTextSize(size);
    bar.setTextColor(white);
    wrapText(page.text, columns, left, top, lineHeight, true);
    break;
  }
}

// ---------- main ----------

void setup()
{
  Serial.begin(115200);
  if (!bar.begin()) {
    while (true) delay(1000);
  }
  bar.setBrightness(BRIGHTNESS);
  bar.setTextWrap(false);  // wrapText() does it
  speaker.begin(bar);
  inbox = xQueueCreate(4, sizeof(Page));
  startBluetooth();
}

void loop()
{
  Page incoming;
  while (xQueueReceive(inbox, &incoming, 0) == pdTRUE) {
    addPage(incoming);
  }

  InputEvent e = bar.poll();
  if (e.type != Input::None && bar.brightness() == 0) {
    bar.setBrightness(BRIGHTNESS);  // in the dark, any input only wakes the screen
  } else if (e.type == Input::Tap) {
    acknowledge();
  } else if (e.type == Input::SwipeLeft && shown < pageCount - 1) {
    shown++;
  } else if (e.type == Input::SwipeRight && shown > 0) {
    shown--;
  } else if (e.type == Input::PowerButton) {
    bar.setBrightness(0);
  } else if (e.type == Input::BootButton) {
    Page test = {};
    strlcpy(test.text, "Test page: dinner is ready, come downstairs!", sizeof(test.text));
    addPage(test);
  }

  updateAlert();
  draw();
  bar.show();
  delay(5);
}
