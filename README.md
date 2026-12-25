# Bar349 starter

A small starting point for your own firmware on the **Waveshare ESP32-S3-Touch-LCD-3.49** (640×172 touch bar with
speaker): one board library and five short example sketches, from "Hello, world!" to a Bluetooth pager.

It is taken from [Phosphor](https://github.com/melihkoray/phosphor), a complete app for the same board. That app is still
on the `main` branch of this repository.

> **Status:** all sketches compile, but this cut-down version has not been run on a real board yet. The pins and driver
> code come from Phosphor, which was tested on the **V2** board (V2 sticker, "Rev1.1" on the PCB). V1 is detected and
> supported in code, but was never tested there either.

## Get started

You need the board, a USB-C **data** cable and [arduino-cli](https://arduino.github.io/arduino-cli/latest/installation/).

```sh
./build.sh setup                              # once: ESP32 core and libraries (a big download)
arduino-cli board list                        # find the port: /dev/ttyACM0, /dev/cu.usbmodem101, ...
./build.sh examples/01_Hello /dev/ttyACM0     # compile and upload
arduino-cli monitor -p /dev/ttyACM0           # what Serial.print() writes; Ctrl-C to leave
```

`build.sh` is a Bash script; on Windows use WSL, Git Bash or the Arduino IDE. Uploading replaces the firmware now on the
board.

**No port, or the upload fails?** Try another cable (many only charge). Otherwise hold BOOT while plugging the cable in,
upload, then press RESET.

<details>
<summary><b>With the Arduino IDE instead</b></summary>

1. Settings: set *Sketchbook location* to this folder, and add
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json` to *Additional boards manager URLs*.
2. Boards Manager: install **esp32 by Espressif Systems** 3.3.12. Library Manager: install **Adafruit GFX Library** with its
   dependencies.
3. Select the board **ESP32S3 Dev Module**, and in *Tools*:

| Setting | Value |
| --- | --- |
| Flash Size | 16MB |
| Partition Scheme | 16M Flash (3MB APP/9.9MB FATFS) |
| PSRAM | OPI PSRAM |
| USB CDC On Boot | Enabled |

4. Open a sketch from `examples/` and press Upload.

</details>

## The examples

Work through them in order. Each is one file, explains itself at the top and ends with something to try.

| Sketch | Shows |
| --- | --- |
| [01_Hello](examples/01_Hello/01_Hello.ino) | text, colours, battery level |
| [02_Touch](examples/02_Touch/02_Touch.ino) | taps, swipes, long presses, buttons |
| [03_Animation](examples/03_Animation/03_Animation.ino) | a smooth loop, sprites drawn as text |
| [04_Sound](examples/04_Sound/04_Sound.ino) | notes, melodies, samples (a touch piano) |
| [05_Pager](examples/05_Pager/05_Pager.ino) | receive text over Bluetooth, chime, animate, acknowledge |

To start your own, copy the closest example. The `.ino` file must have the same name as its folder:

```sh
cp -r examples/03_Animation examples/MyThing
mv examples/MyThing/03_Animation.ino examples/MyThing/MyThing.ino
```

## The pager

After uploading `05_Pager`, press BOOT for a test page. Then send one from a phone:

1. Install a BLE app such as **nRF Connect for Mobile** (Android, iOS). Connect in the app, not in the phone's
   Bluetooth settings.
2. Scan, find **Bar Pager** and connect.
3. Open **Nordic UART Service**. To receive the acknowledgement, enable notifications on the **TX** characteristic.
4. On the **RX** characteristic choose write, type *text* / *UTF-8*, and send. Tap the bar: `ACK` arrives on TX.

Each write is one page, up to 240 characters. Things to know before building on it:

- **Bluetooth LE only.** The ESP32-S3 has no Bluetooth Classic: it cannot be a Bluetooth speaker or a classic serial port.
- **No pairing.** Anyone in range can send a page, and the text is not encrypted. Before relying on it, see the
  `Server_secure_static_passkey` example of the ESP32 core's BLE library.
- **Range is about a room or two**, and the phone app has to be connected.
- Pages live in memory and are gone after a restart. The built-in font is ASCII, so other letters and emoji show as `?`.

## The library

[`libraries/Bar349`](libraries/Bar349/src) hides the hardware. The headers list everything:
[Bar349.h](libraries/Bar349/src/Bar349.h), [Speaker.h](libraries/Bar349/src/Speaker.h).

```cpp
#include <Bar349.h>
#include <Speaker.h>

Bar349 bar;
Speaker speaker;

void setup() {
  bar.begin();
  speaker.begin(bar);
}

void loop() {
  InputEvent e = bar.poll();               // touch and buttons; call it in every loop
  if (e.type == Input::Tap) speaker.tone(880, 100);
  bar.fillScreen(bar.rgb(0, 0, 40));       // any Adafruit GFX drawing call
  int x, y;
  if (bar.touching(x, y)) bar.fillCircle(x, y, 20, bar.rgb(255, 176, 0));
  bar.show();                              // now it is on the screen
}
```

- Drawing: all of [Adafruit GFX](https://learn.adafruit.com/adafruit-gfx-graphics-library), including its
  [fonts](https://learn.adafruit.com/adafruit-gfx-graphics-library/using-fonts) and `drawRGBBitmap()` for pictures.
- Avoid long `delay()`s in `loop()`: touches are missed meanwhile. Compare `millis()` instead, as the pager does.
- **To play a recording**, turn it into an array and pass it to `speaker.playSamples()`. One second takes 32 KB of flash:

```sh
ffmpeg -i sound.wav -ac 1 -ar 16000 -f s16le sound.raw
python3 -c "import array; a=array.array('h', open('sound.raw','rb').read()); print('const int16_t SOUND[] = {' + ','.join(map(str,a)) + '};')" > examples/MyThing/sound.h
```

```cpp
#include "sound.h"
speaker.playSamples(SOUND, sizeof(SOUND) / sizeof(SOUND[0]));
```

## The board

<img src="docs/buttons.jpg" width="600" alt="The back edge of the board: the BOOT, PWR and RESET buttons on the left, the speaker in the middle">

BOOT and PWR are yours to use; RESET restarts. Holding PWR for 3 s switches off on battery. On USB it only darkens the
screen, and a PWR tap brings it back.

| Part | Chip | Pins |
| --- | --- | --- |
| Display | AXS15231B, QSPI | CS 9, SCK 10, D0–D3 11–14; backlight 42 (V1: 8), TE 21 (V1: reset) |
| Touch | in the AXS15231B, I²C 0x3B | SCL 18, SDA 17 |
| Main I²C bus | | SCL 48, SDA 47 |
| I/O expander | TCA9554, 0x20 | bit 1 V2 backlight, bit 6 battery switch, bit 7 amplifier |
| Speaker | ES8311, 0x18, I²S | MCLK 7, BCLK 15, LRC 46, DOUT 45 |
| Buttons | | BOOT 0, PWR 16 (low when pressed) |
| Battery voltage | | 4 (through a 3:1 divider) |
| Clock | PCF85063, 0x51 | main I²C, not in the library |
| Motion sensor | QMI8658, 0x6B | main I²C, not in the library |

For the clock, the motion sensor, Wi-Fi or internet radio, look at how `firmware/src` on the `main` branch does it.

## Credits and license

GPL-3.0, see [LICENSE](LICENSE). Based on [Phosphor](https://github.com/melihkoray/phosphor) by Melih Koray. The AXS15231B
display and touch drivers are by Espressif (Apache-2.0). Drawing uses
[Adafruit GFX](https://github.com/adafruit/Adafruit-GFX-Library) (BSD).
