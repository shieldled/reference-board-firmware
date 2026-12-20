# Hardware

## Pins

| Function | GPIO | Notes |
|---|---|---|
| LED outputs 0–3 | 9, 10, 11, 12 | LCD_CAM i80 data lines 0–3, driven by GDMA |
| LED output enable (OE) | 13 | active low; gates the four outputs |
| Spare | 21 | used during start-up only (see below): leave unconnected |
| Status LED | 5 | active high |
| User button (USR_BTN) | 4 | active low, internal pull-up |
| SD card power | 14 | active low (P-MOSFET) |
| SD card detect | 1 | active low |
| SDMMC CLK / CMD / D0–D3 | 40 / 41 / 39 / 38 / 2 / 42 | 4-bit, falls back to 1-bit |
| OLED SCL / SDA | 17 / 18 | SSD1306 128×64 at 0x3C or 0x3D, optional |

All pins are defined in `main/board.h`. The LCD driver insists on a pin for
data lines 4–7, D/C and WR even though nothing uses them; they are all routed
to GPIO 21 while the bus is created, and the pin is released right after.

## LED outputs

Each output drives one strip. All four outputs carry the same LED type and the
same number of LEDs, set on the control page (**Strips**) or with
`PUT /api/config`:

| LED type | Chip | Bytes on the wire | LEDs per output |
|---|---|---|---|
| `rgb` | WS2812B and compatibles | G, R, B | 1–1024 |
| `rgbw` | SK6812 RGBW | G, R, B, W | 1–768 |

The strips show one of three sources:

- **Controller (default).** ShieldNet PIXEL_FRAMEs are shown as they arrive.
  A frame lists pixels strip by strip: with N LEDs per output, pixel `i` goes
  to LED `i % N` of output `i / N`. So output 0 is pixels 0…N-1, output 1 is
  N…2N-1, and so on. Pixels are always 4 bytes (R, G, B, W) on the wire; W is
  ignored on RGB strips. A frame shorter than 4 × N updates only the pixels it
  carries; the rest keep their colour.
- **Demo mode.** The built-in effects (see [Demo effects](demo-effects.md)).
  While demo mode is on, controller frames are dropped and counted as dropped.
- **Playback.** A `.slr` recording from the SD card, with its recorded timing
  (`PUT /api/playback`, the control page, a 1–5 s press of the button, or the
  start-up recording). Demo mode and playback turn each other off; while
  playback is on, controller frames are dropped and counted as dropped.

What else affects the output:

- **Brightness** (0–255) scales everything sent to the strips, controller
  frames and demo effects alike. The control page slider saves it. A
  controller's SET_BRIGHTNESS applies until the next restart, or until
  brightness is set again with the slider or with `PUT /api/config`.
- **Output enable.** A controller can switch the outputs off (SET_OUTPUT). The
  strips are sent black first, then OE is released, because the LEDs hold their
  last colour. Switching back on restores the picture. This is not saved.
- **Refresh.** A new frame goes out as soon as one arrives, a demo frame is
  due, or a setting changes. With nothing new, the last frame is re-sent every
  second, so a strip that missed a frame (a loose connector, noise) recovers by
  itself.
- **At start-up** OE stays released, so the outputs are quiet while the board
  boots. The first frame goes out about a second after power-up: black, the
  demo effect if demo mode was left on, or the start-up recording (skipped when
  demo mode is on, and after 3 crash or brownout resets while it was playing).
  It replaces whatever the strips showed before a restart, out to the
  longest layout (1024 RGB or 768 RGBW LEDs): LEDs past the configured
  count are sent black, in the first three frames.

Changing the LED type or the LEDs per output clears the frame buffer and ends
the current ShieldNet session, because the controller's `DEVICE_INFO` no longer
describes the strips; the controller reconnects and reads the new layout.
A change that shortens the output (fewer LEDs, or RGBW to RGB) sends the
next three frames at the old length, black past the new end, because LEDs
the data no longer reaches keep their last colour; three, so that a strip
that misses one or two of them still goes dark past the new end. With
nothing new to show, they go out a second apart.

## User button

| Press | Action |
|---|---|
| Short press (under 1 s) | Toggle demo mode, 0.4 s after the release (the board waits that long for a second press). The setting is saved, so it survives a restart |
| Two short presses, the second within 0.4 s of the first one's release | Open the login window for 2 minutes: a device that the login budget keeps out (wrong passwords from other addresses have spent it) can log in. It closes at the first right password from such a device, or after 3 wrong ones from such devices, whoever sends them first. The status LED gives two short flashes every second while it is open. Demo mode does not change. See [Security](security.md) |
| Hold 1–5 s, then release | Start or stop playback of the start-up recording, or else the last `.slr` file by name (needs a card) |
| Hold 5 s or more, then release | Factory reset: erases all settings (Wi-Fi, ShieldNet key, admin password, LED settings) and restarts in setup mode |

- After 5 s the status LED flickers fast: release the button to reset, or keep
  holding and nothing changes until you let go.
- A short press just before a hold does nothing: only the hold counts.
- Where there is no login (setup mode, or Wi-Fi or the HTTP API did not
  start), the login window changes only the status LED.
- A button held while the board boots is ignored until it is released, so a
  stuck button cannot reset the board.
- The button works in setup mode and in normal operation.

## Status LED

| Pattern | Meaning |
|---|---|
| Fast blink (4 Hz) | Setup mode: join the setup network |
| Slow blink (1 Hz) | Connecting to Wi-Fi (retries every 1–30 s if the network is unavailable) |
| Short flash every 2 s | Online, no ShieldNet controller connected |
| On, with a short blink off every 2 s | A controller is connected |
| Two short flashes every second | Login window open (two short presses of the button): for 2 minutes, or until the first right password from a device that had not logged in, or 3 wrong passwords |
| Fast flicker | Button held for 5 s: release to factory reset |
| Off | Wi-Fi did not start: the board runs without a network and the serial log says why; the button still works. Also off for a moment at power-on |

## OLED display

An SSD1306 128×64 display on the I2C header is detected at start-up (address
0x3C or 0x3D); without one the firmware runs the same. It refreshes twice a
second.

| Mode | Lines shown |
|---|---|
| Setup | `SETUP MODE`, the setup network name and password, the setup page address |
| Normal | Label; Wi-Fi state (`Online`, `Connecting` or `Wi-Fi off`) and network; IP address and ShieldNet port; controller (frames per second, or `none`); outputs × LEDs, type and brightness; demo effect or `off`, or `Play: on`; `Output disabled` when a controller switched the outputs off |

## SD card

A microSD card (FAT) is mounted at start-up if one is inserted; insert or swap
cards with the board off. Files in the card's root can be listed, downloaded,
uploaded and deleted from the control page or the API (`/api/sd`). Names are
1–64 characters of `A–Z a–z 0–9 . _ -`; files with other names are listed but
cannot be fetched or deleted. Uploads are limited to
`CONFIG_FW_SD_MAX_UPLOAD_KB` (1 MiB by default). The firmware writes `.slr`
recordings of the controller's pixel frames (`PUT /api/record`, format in
[slr-format.md](slr-format.md)); it plays `.slr` files back (`PUT /api/playback`) and does not read other
files. File names for recording and playback must end in lower-case `.slr`.
Playback needs a recording made for the same strips (4 outputs, the same LED
type and LEDs per output); starting it turns demo mode off and switches the
LED output back on if a controller had turned it off. The start-up recording
is set from the control page or `PUT /api/playback` (station mode), so in setup
mode only the button plays. A show that browns out the supply fully (a power-on
reset) resets the crash count, so it can keep boot-looping. After a power
cut the recording up to its last sync (about a second) is normally readable,
but a cut during a write can still damage the FAT or other files. A
controller's SET_BRIGHTNESS and SET_OUTPUT are not recorded. Deleting or
replacing a large file while recording can make the recorder drop frames.
Recording is not yet verified on quad-PSRAM boards. Pixels the board showed
before the first recorded frame are not recorded, so a recording that starts
in a stream of partial frames plays back with the untouched tail black.
