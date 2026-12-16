# Other boards

The firmware runs on many ESP32-S3 development boards, not only the reference
board: wire your strips to four pins, add a level shifter, and flash it. Some
boards work as they are, some need a rebuild, and some can't run it at all.

## What a board needs

| Need | Why |
|---|---|
| **An ESP32-S3** | The LED outputs use the S3's LCD_CAM peripheral |
| **PSRAM** | The LED and ShieldNet buffers live in it. Built for **octal** PSRAM; quad PSRAM needs a rebuild. No PSRAM: it can't run |
| **Quad (QIO) flash, 4 MB or more** | The app partition is 3 MB. The LED timing relies on QIO flash, so octal flash is not supported |
| **GPIO 9, 10, 11, 12 free and on the headers** | The four LED outputs (output 0 is GPIO 9) |
| GPIO 4 *(optional)* | The button: a push button to GND (the internal pull-up is on) |
| GPIO 5 *(optional)* | The status LED: an LED and resistor to GND |
| GPIO 21 left unconnected | Driven briefly at start-up |

The OLED and the microSD card are optional. GPIO 13 enables the reference
board's level shifter; on another board, leave it unconnected.

Don't move an output to GPIO 33 to 37 (octal PSRAM), 26 to 32 (flash), 19 and
20 (USB), or the strapping pins 0, 3, 45 and 46.

The module's marking gives its memory: in **ESP32-S3-WROOM-1-N16R8**, N16 is
16 MB of flash and R8 is 8 MB of octal PSRAM. R2 is 2 MB of quad PSRAM. No R
means no PSRAM.

## Common boards

From the manufacturers' documentation; none has been tested with the firmware
yet. "Works" means it meets every need above.

| Board | Flash and PSRAM | Verdict |
|---|---|---|
| Espressif ESP32-S3-DevKitC-1 **N8R8, N16R8** | 8 or 16 MB quad flash, 8 MB octal PSRAM | **Works.** Set the flash size. Its RGB LED is on GPIO 48 (v1.0) or 38 (v1.1) |
| YD-ESP32-S3 (VCC-GND) and "N16R8" clones | WROOM-1 N8R8 or N16R8 | **Works** with a genuine WROOM-1 module. Set the flash size |
| Waveshare ESP32-S3-DEV-KIT-N8R8 | WROOM-1 N8R8 | **Should work.** Check that GPIO 9 to 12 reach the headers |
| ESP32-S3-DevKitC-1 **N8R2** | 8 MB quad flash, 2 MB quad PSRAM | **Rebuild** for quad PSRAM |
| Adafruit ESP32-S3 Feather, 4 MB / 2 MB PSRAM | 4 MB flash, 2 MB PSRAM | **Rebuild** for quad PSRAM; GPIO 21 powers its NeoPixel |
| Unexpected Maker FeatherS3, ProS3 | 16 MB flash, 8 MB quad PSRAM | **Rebuild** for quad PSRAM and move output 0: GPIO 9 is their I2C |
| Seeed Studio XIAO ESP32S3 | 8 MB flash, 8 MB octal PSRAM | **Pin changes:** GPIO 10 to 13 aren't broken out, GPIO 21 is its LED |
| Waveshare ESP32-S3-Zero | 4 MB flash, 2 MB quad PSRAM | **Rebuild and pin changes:** its WS2812 is on GPIO 21 |
| DevKitC-1 **N8**, DevKitM-1, Adafruit Feather 8 MB, M5Stack AtomS3 | No PSRAM | **Unsuitable** |
| DevKitC-1 **N32R16V** | Octal flash (WROOM-2) | **Unsuitable** |
| LILYGO T-Display-S3 | 16 MB flash, 8 MB octal PSRAM | **Unsuitable:** its display uses GPIO 5 and 9 |

## Build for your board

Put what differs from the reference board in a file next to
`sdkconfig.defaults`, say `sdkconfig.board`. For a DevKitC-1 N8R8:

```text
CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y
# CONFIG_FW_SD_ENABLE is not set
# CONFIG_FW_OLED_ENABLE is not set
```

- **Flash size:** the defaults are for 16 MB. Use `_4MB`, `_8MB` or `_16MB` to
  match the board; firmware built for more flash than the board has won't
  start.
- **No SD card, no OLED:** turning them off keeps the firmware off their pins
  (the DevKitC-1 v1.1's RGB LED shares GPIO 38 with the card).
- **Quad PSRAM** (R2 modules and the "Rebuild" boards): add
  `CONFIG_SPIRAM_MODE_QUAD=y`.

Then build with your file after the defaults. Delete `sdkconfig` first: an
existing one takes precedence over the defaults.

```sh
rm -f sdkconfig
docker run --rm -v "$PWD":/project -w /project espressif/idf:v6.0 \
  idf.py -B build -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.board" build
```

With a local ESP-IDF, run the same `idf.py` line. Flash as in
[Build and flash](build.md); on the DevKitC-1, the port marked UART shows the
console.

## Wiring

The S3's pins are 3.3 V and 5 V WS2812B strips want close to 5 V on their
data line, so add a level shifter, such as a 74AHCT125 powered from 5 V:

| Board | 74AHCT125 | To |
|---|---|---|
| GPIO 9 | 1A → 1Y | Output 0 strip, DIN |
| GPIO 10 | 2A → 2Y | Output 1 strip, DIN |
| GPIO 11 | 3A → 3Y | Output 2 strip, DIN |
| GPIO 12 | 4A → 4Y | Output 3 strip, DIN |
| GND | GND (pin 7) and the four OE pins | Strip GND and the supply's GND |

Pin 14 goes to 5 V, with a 100 nF capacitor to ground. Power the strips from
their own supply and join every ground. Schematic and breadboard pictures:
[Using other boards](https://oss.shieldled.com/hardware/other-boards/) on the
portal.

## Other pins

Every pin is in `main/board.h`. To move the outputs (for a XIAO ESP32S3, say),
change `BOARD_STRIP_GPIOS` and move `BOARD_LCD_SPARE_GPIO` to a pin nothing is
connected to, then rebuild. The button, the status LED, the OLED and the SD
card pins are there too.
