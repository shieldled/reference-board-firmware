# ShieldLED S3 reference firmware

Firmware for the ESP32-S3-WROOM-1 reference board. It is a ShieldNet LED
device driving four outputs: WS2812B (RGB, up to 1024 LEDs each) or SK6812
(RGBW, up to 768 each). You provision it from a phone, and once it is on the
network it has an HTTP API and a control page.

## Quick start

1. Build and flash (see [Build](#build)).
2. Power the board. The status LED blinks fast (4 Hz): the board is in setup
   mode. The OLED, if fitted, shows the setup network and its password; so does
   the serial console.
3. On a phone, join **`ShieldLED-XXXX`** with that password. The setup page
   opens by itself; if not, go to `http://192.168.4.1/`.
4. Pick your Wi-Fi network and enter its password. Paste your installation's
   ShieldNet PSK, or press **Generate** and **Copy** to create one for the
   controller. Choose an admin password and press **Save and connect**.
5. The board restarts and joins your network. The status LED flashes briefly
   every 2 s once it is online.
6. Open `http://shieldled-<mac>.local/` (or the address shown on the OLED and
   in your router), log in, and set the LED type and LEDs per output in the
   **Strips** card.
7. Point the controller at the board (it advertises `_sled_s3._udp` over mDNS)
   with the same PSK. A short press of the board button toggles the built-in
   demo effects at any time.

## Build

### Requirements

- ESP-IDF **v6.0**, either:
  - the `espressif/idf:v6.0` Docker image (no local install needed), or
  - a local ESP-IDF v6.0 install.
- git, to fetch the libshieldnet submodule.
- Internet access on the first build: the ESP-IDF component manager downloads
  `mdns`, `cjson` and `libsodium` into `managed_components/`. The versions are
  pinned in `dependencies.lock`.

### Get the sources

```sh
git clone --recursive <this repo>
# or, in a clone made without --recursive:
git submodule update --init
```

libshieldnet is the submodule `components/shieldnet/libshieldnet`, pinned to
1.1.0. `components/shieldnet` turns it into an ESP-IDF component through the
library's `shieldnet.cmake`. The make targets fetch the submodule if it is
missing.

### Compile

With Docker:

```sh
make docker-build
```

This runs `idf.py -B build build` in `espressif/idf:v6.0`, with the project
mounted at `/project`. The Makefile assumes rootless Docker, so the container
runs as root and files under `build/` keep your ownership. With rootful
Docker, add `-u $(id -u):$(id -g) -e HOME=/tmp` to the `docker run` line in
the Makefile, or `build/` ends up owned by root.

With a local ESP-IDF:

```sh
make build                                   # sources ~/esp/esp-idf-v6.0/export.sh
make build IDF_EXPORT=/path/to/export.sh     # another install
```

If `idf.py` is already on your `PATH` (`export.sh` sourced),
`idf.py build` works too.

The output is in `build/`:

| File | Flash offset |
|---|---|
| `bootloader/bootloader.bin` | `0x0` |
| `partition_table/partition-table.bin` | `0x8000` |
| `shieldled_s3.bin` (the application) | `0x10000` |

`build/flash_args` lists the same offsets with the flash mode, frequency and
size (DIO, 80 MHz, 16 MB).

`make clean` deletes `build/`.

### Configuration

The project settings are in `sdkconfig.defaults`:

- target `esp32s3`, 16 MB flash, octal PSRAM, 240 MHz;
- the custom partition table (`partitions.csv`);
- lwIP and Wi-Fi buffer sizes (see [ShieldNet](#shieldnet)).

`sdkconfig` is generated from `sdkconfig.defaults` on the first build and is
not committed. **If you change `sdkconfig.defaults`, delete `sdkconfig`** (or
run `make clean`) before building again: an existing `sdkconfig` takes
precedence over the defaults.

Firmware options are under `idf.py menuconfig` → **ShieldLED S3 firmware**:

- the ShieldNet port (default 7700);
- the LEDs per output on first boot;
- where the LED DMA buffer lives (see [LED output engine](#led-output-engine));
- an open provisioning AP (development only);
- the OLED, the SD card and its upload limit;
- whether the PSK can be changed over HTTP (on by default).

To run menuconfig in Docker:

```sh
docker run --rm -it -v "$PWD":/project -w /project espressif/idf:v6.0 idf.py -B build menuconfig
```

### Flash

Connect the board's USB port. With a local ESP-IDF:

```sh
make flash PORT=/dev/ttyACM0
make monitor PORT=/dev/ttyACM0               # Ctrl+] quits
```

After a Docker build, flash with esptool 5.x (`pip install esptool`). Rootless
Docker cannot open the serial port, so this runs on the host:

```sh
cd build && esptool --chip esp32s3 -p /dev/ttyACM0 -b 921600 write-flash @flash_args
```

If the port does not appear or flashing does not start, hold BOOT, press
RESET, then release BOOT to enter the ROM bootloader.

Flashing does not erase NVS, so the provisioning survives a reflash. To start
from scratch:

- hold the button for 5 s (factory reset), or
- run `esptool --chip esp32s3 -p /dev/ttyACM0 erase-flash` before flashing.

## Hardware

### Pins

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

### LED outputs

Each output drives one strip. All four outputs carry the same LED type and the
same number of LEDs, set on the control page (**Strips**) or with
`PUT /api/config`:

| LED type | Chip | Bytes on the wire | LEDs per output |
|---|---|---|---|
| `rgb` | WS2812B and compatibles | G, R, B | 1–1024 |
| `rgbw` | SK6812 RGBW | G, R, B, W | 1–768 |

The strips show one of two sources:

- **Controller (default).** ShieldNet PIXEL_FRAMEs are shown as they arrive.
  A frame lists pixels strip by strip: with N LEDs per output, pixel `i` goes
  to LED `i % N` of output `i / N`. So output 0 is pixels 0…N-1, output 1 is
  N…2N-1, and so on. Pixels are always 4 bytes (R, G, B, W) on the wire; W is
  ignored on RGB strips. A frame shorter than 4 × N updates only the pixels it
  carries; the rest keep their colour.
- **Demo mode.** The built-in effects (see [Demo effects](#demo-effects)).
  While demo mode is on, controller frames are dropped and counted as dropped.

What else affects the output:

- **Brightness** (0–255) scales everything sent to the strips, controller
  frames and demo effects alike. The control page slider saves it. A
  controller's SET_BRIGHTNESS applies until the next restart.
- **Output enable.** A controller can switch the outputs off (SET_OUTPUT). The
  strips are sent black first, then OE is released, because the LEDs hold their
  last colour. Switching back on restores the picture. This is not saved.
- **Refresh.** A new frame goes out as soon as one arrives, a demo frame is
  due, or a setting changes. With nothing new, the last frame is re-sent every
  second, so a strip that missed a frame (a loose connector, noise) recovers by
  itself.
- **At start-up** OE stays released, so the outputs are quiet while the board
  boots. The first frame goes out about a second after power-up: black, or the
  demo effect if demo mode was left on. It replaces whatever the strips showed
  before a restart.

Changing the LED type or the LEDs per output clears the frame buffer and ends
the current ShieldNet session, because the controller's `DEVICE_INFO` no longer
describes the strips; the controller reconnects and reads the new layout.

### User button

| Press | Action |
|---|---|
| Short press (under 1 s) | Toggle demo mode. The setting is saved, so it survives a restart |
| Hold 5 s or more, then release | Factory reset: erases all settings (Wi-Fi, ShieldNet key, admin password, LED settings) and restarts in setup mode |

- Presses between 1 s and 5 s do nothing.
- After 5 s the status LED flickers fast: release the button to reset, or keep
  holding and nothing changes until you let go.
- A button held while the board boots is ignored until it is released, so a
  stuck button cannot reset the board.
- The button works in setup mode and in normal operation.

### Status LED

| Pattern | Meaning |
|---|---|
| Fast blink (4 Hz) | Setup mode: join the setup network |
| Slow blink (1 Hz) | Connecting to Wi-Fi (retries every 1–30 s if the network is unavailable) |
| Short flash every 2 s | Online, no ShieldNet controller connected |
| On, with a short blink off every 2 s | A controller is connected |
| Fast flicker | Button held for 5 s: release to factory reset |

### OLED display

An SSD1306 128×64 display on the I2C header is detected at start-up (address
0x3C or 0x3D); without one the firmware runs the same. It refreshes twice a
second.

| Mode | Lines shown |
|---|---|
| Setup | `SETUP MODE`, the setup network name and password, the setup page address |
| Normal | Label; Wi-Fi state and network; IP address and ShieldNet port; controller (frames per second, or `none`); outputs × LEDs, type and brightness; demo effect or `off`; `Output disabled` when a controller switched the outputs off |

### SD card

A microSD card (FAT) is mounted at start-up if one is inserted; insert or swap
cards with the board off. Files in the card's root can be listed, downloaded,
uploaded and deleted from the control page or the API (`/api/sd`). Names are
1–64 characters of `A–Z a–z 0–9 . _ -`; files with other names are listed but
cannot be fetched or deleted. Uploads are limited to
`CONFIG_FW_SD_MAX_UPLOAD_KB` (1 MiB by default). The firmware does not read the
files itself.

## Provisioning

On first boot, or after a factory reset, the board opens the access point
**`ShieldLED-XXXX`**.

- The AP uses WPA2/WPA3 mixed mode with a random 8-digit password generated for
  that unit. The password is printed on the serial console at every boot in
  setup mode and shown on the OLED.
- Join the AP and the setup page opens as a captive portal. If it does not, go
  to `http://192.168.4.1/`.

The page shows the device ID and the firmware version. The form asks for:

- the Wi-Fi network and its password. Nearby networks are listed when the page
  opens; for a hidden network, type its name.
- the **ShieldNet PSK**, as 64 hex digits. **Generate** creates a random key in
  the browser, and **Copy** copies it so you can give it to the controller.
  Keep a copy before saving: the device stores only the derived `k_dev` and
  cannot show the PSK again. On plain HTTP some browsers block the clipboard;
  the page then selects the key so you can copy it by hand.
- a label;
- the **admin password** for the HTTP API (8–128 characters).

The device derives `k_dev` from the PSK with `sn_provision_kdev`, for the
`device_id` STA-MAC‖`0000`, and wipes every copy of the PSK before it stores
anything. Only `k_dev` and that `device_id` are kept (transport 3.2). The admin
password is stored as an Argon2id hash. The board then restarts as a station.

The same flow as an API call:

```sh
curl -X POST http://192.168.4.1/api/provision -H 'Content-Type: application/json' \
  -d '{"ssid":"MyWiFi","wifi_password":"...","psk":"<64 hex>","label":"Stage left","admin_password":"..."}'
```

## Demo effects

Demo mode is switched by a short press of the button, the control page or
`PUT /api/demo`, never automatically. The effect, speed and on/off state are
saved.

| # | Effect | What it does |
|---|---|---|
| 0 | Off | All LEDs dark |
| 1 | Rainbow | A full rainbow along each strip, scrolling |
| 2 | Chase | One bright LED with a short tail runs along the strip; the colour drifts |
| 3 | Breathe | The whole strip fades in and out in cyan (a 3 s cycle at 100 %) |
| 4 | Strobe | White flashes, 100 ms on and 100 ms off at 100 % |
| 5 | Sparkle | Random white twinkles that fade out |
| 6 | Wipe | The strip fills LED by LED with one colour, then starts over in the next |
| 7 | Theater | Every third LED lit, marching along |
| 8 | Fire | Flickering red and orange |
| 9 | Bounce | A dot with a short tail bounces from end to end |

Each output runs the effect with a slightly different hue, so the four strips
can be told apart. **Speed** (20–200 %) scales the frame rate: 50 frames/s at
100 %, 10 at 20 %. At high speeds long strips are limited by the time a frame
takes on the wire (30.7 ms at 1024 RGB LEDs).

## LED output engine

The ESP32-S3's RMT has DMA on TX channel 3 only, so the four outputs use the
LCD_CAM peripheral as an 8-bit i80 bus. One GDMA transfer drives all four lines
in parallel.

Each WS281x bit is 4 bus cycles at 3.2 MHz:

- a 0 is `1000`: 312 ns high, 938 ns low;
- a 1 is `1100`: 625 ns high, 625 ns low.

Both are within WS2812B and SK6812 timing. Bytes go out in G,R,B order, plus W
for RGBW strips. Each frame ends with 300 µs low to latch it.

| LED type | Per output | Bits per output | DMA buffer | Time on the wire |
|---|---|---|---|---|
| RGB (WS2812B) | 1–1024 | 24 per LED | 98 KiB at full length | 30.7 ms (≈32 fps) |
| RGBW (SK6812) | 1–768 | 32 per LED | 98 KiB at full length | 30.7 ms (≈32 fps) |

A shorter strip sends a proportionally shorter transfer.

By default there are two DMA buffers in PSRAM, so the next frame is encoded
while the current one is on the wire. The catch is that a frame on the wire
while NVS is being written (a settings save) may glitch, because flash writes
cut off PSRAM. `CONFIG_FW_LED_DMA_INTERNAL` uses one buffer in internal RAM
instead: no such glitch, but 98 KiB less internal heap and about 28 fps at full
length. `GET /api/status` reports free internal RAM, so you can check the
headroom on your build.


## ShieldNet

- **Socket:** UDP on the station address, port `CONFIG_FW_SN_PORT` (default 7700).
- **mDNS service:** `_sled_s3._udp`. The TXT record has `type=LedMatrix`,
  `label` and `caps`. The HTTP API is advertised as `_http._tcp`.
  - The instance name is a UUID whose last 12 hex digits are the MAC, for
    example `3f9a1c2e-7b40-8d15-a6e2-24ec4a1b2c3d`. A controller takes the
    `device_id` from it, `MAC || 00 00`, as application 8 specifies. The other
    digits are a hash of the MAC, so the name is stable across restarts.
  - The host name is `shieldled-<mac>`.
- **Geometry:** 4 strips × the configured LEDs per output, with `bpp` 3 (RGB)
  or 4 (RGBW).
- **Buffers:**
  - The envelope is 16448 bytes. A full frame, 4 × 1024 pixels × 4 bytes plus
    the 28-byte header and the 16-byte tag (16428 bytes), fits in one message.
  - The agent's receive buffers (`raw`, `dec`, `decomp`) are that size each and
    live in PSRAM.
  - A full frame is 13 KCP segments. The device advertises `rcv_wnd` 64, about
    four frames in flight, with a 10 ms KCP interval and a 5 ms tick. KCP
    segments are allocated in PSRAM.
  - `SN_SEND_QUEUE_MAX` is 6144, the value transport 11 gives for a constrained
    board: the device only sends small responses.
- **UDP and Wi-Fi buffers:** lwIP's UDP mailbox holds 64 datagrams, matching
  `rcv_wnd`. Wi-Fi has 16 static and 64 dynamic RX buffers and a block-ack
  window of 16. Wi-Fi and lwIP buffers are allocated in PSRAM, and there are
  16 lwIP sockets. Datagrams are at most `SN_WIRE_MTU` (1400), so they never
  fragment.
- **Pixel frames:** shown on arrival (no `pts`). A short frame keeps the pixels
  after it. STATUS `frames` counts output refreshes, whatever drove them. `SET_BRIGHTNESS` scales the output live and is not saved.
  `SET_OUTPUT` (output enabled) sends black, then releases the OE line.
- **Tasks:** one receives datagrams (admission and envelopes), one runs the agent
  (commands and frames), and libshieldnet's tick task drives the timers.
- **Start-up:** the device starts once the station has an address, with fresh
  `cookie_secret` and `admission_epoch` from the hardware RNG.
- **Socket and addresses:** one UDP socket stays open for the device's lifetime
  (in station mode the STA interface is the only one), and the prefix table
  follows the station address. A new address ends the session.

Demo mode is switched only by the button or the HTTP API, never automatically.
While it is on, the output is not the controller's: its PIXEL_FRAMEs are dropped
and counted in STATUS `dropped`.

## HTTP API

The API is JSON on port 80, and request bodies must be `application/json`.

Request bodies are limited by `Content-Length`, checked before any of the body
is read:

| Route | Body limit |
|---|---|
| JSON endpoints | 2 KiB (most handlers accept 512 bytes) |
| SD uploads | `CONFIG_FW_SD_MAX_UPLOAD_KB` |
| Every other route | none allowed |

An oversized body gets `413`. Any request with a body that is refused (`401`,
`413`, `415`, …) gets `Connection: close`, and the device closes the connection
instead of reading the rest. A body must arrive within 10 s plus 1 s per 8 KiB,
and the server waits at most 1 s for each receive or send on a connection.
Authenticated calls send
`Authorization: Bearer <token>`, using the token from `/api/login`. Tokens are
kept in RAM: there are 4 slots, each valid for 12 h, and a restart logs everyone
out. After 3 wrong passwords, the wait before each further attempt doubles, up
to 5 minutes. The same throttle applies to the current-password check in
`PUT /api/password`.

| Method and path | Auth | Body → response |
|---|---|---|
| `GET /` | – | Control page |
| `GET /api/info` | – | firmware, device_id, hostname, label, mDNS service and instance, port, caps, envelope, `max_leds` per type |
| `GET /api/status` | – | Wi-Fi, IP, RSSI, uptime, free internal RAM and PSRAM, ShieldNet counters, LEDs (type, count, refreshes), demo, SD |
| `GET /api/effects` | – | `{"effects":[{"id","name"}],"speed_min","speed_max"}` |
| `POST /api/login` | – | `{"password"}` → `{"token","expires_in"}` (429 + `Retry-After` when throttled) |
| `POST /api/logout` | ✓ | Ends this token |
| `GET /api/config` | ✓ | `{"label","led_type","leds","max_leds","brightness","port","psk_change"}` |
| `PUT /api/config` | ✓ | Any subset of `label`, `led_type` (`"rgb"` or `"rgbw"`), `leds`, `brightness`, `port` → the new config and `restart_required` (the port takes effect after a restart). A new `led_type` without `leds` clamps the count to that type's maximum |
| `GET /api/demo` | ✓ | `{"on","effect","name","speed"}` |
| `PUT /api/demo` | ✓ | Any subset of `{"on","effect","speed"}` |
| `PUT /api/wifi` | ✓ | `{"ssid","password"}`, then restart |
| `PUT /api/psk` | ✓ | `{"psk":"<64 hex>"}`: new `k_dev`, then restart. The control page's ShieldNet key card uses it. `CONFIG_FW_API_ALLOW_PSK_CHANGE` turns it off (`GET /api/config` reports `psk_change`) |
| `PUT /api/password` | ✓ | `{"current","new"}`, then every session is logged out |
| `POST /api/reboot` | ✓ | Restart |
| `POST /api/factory-reset` | ✓ | Erase NVS and restart in setup mode |
| `GET /api/sd` | ✓ | `{"files":[{"name","dir","size"}],"total","free"}` |
| `GET /api/sd/<name>` | ✓ | File download |
| `PUT /api/sd/<name>` | ✓ | Raw body upload (written to a temporary file, then renamed). Limit `CONFIG_FW_SD_MAX_UPLOAD_KB` |
| `DELETE /api/sd/<name>` | ✓ | Delete |

SD file names must be 1–64 characters of `[A-Za-z0-9._-]` with no leading dot,
and only the card's root directory is reachable. Without a card, these calls
answer 503.

```sh
T=$(curl -s -X POST http://shieldled-xxxxxxxxxxxx.local/api/login \
      -H 'Content-Type: application/json' -d '{"password":"..."}' | jq -r .token)
curl -X PUT http://shieldled-xxxxxxxxxxxx.local/api/demo -H "Authorization: Bearer $T" \
     -H 'Content-Type: application/json' -d '{"on":true,"effect":1,"speed":120}'
```

## Security notes

- The station-mode API is **plain HTTP**. On a network you do not trust, the
  login password can be read in transit. So can a PSK set from the control
  page (`/api/psk`): anyone who captures it can control every device that
  uses it. Set a key only on a network you trust, or build with
  `CONFIG_FW_API_ALLOW_PSK_CHANGE` off and re-key through a factory reset and
  the provisioning AP.
- The firmware wipes the PSK and passwords from its own buffers. Copies in
  esp_http_server's receive buffers and lwIP's packet buffers are freed
  without being wiped.
- The login throttle is per device, not per client: a host on the LAN can keep
  the admin locked out by sending wrong passwords.
- NVS is not encrypted by default, so anyone who can read the flash can read
  `k_dev`. For production, enable flash encryption and NVS encryption. That
  burns eFuses, which is why it is not on by default here.
- The provisioning AP password is stored for each unit so that it can be
  printed on a label. A factory reset generates a new one.
- That password is 8 digits, chosen to be easy to type. A WPA2 client's
  handshake, once captured, can be brute-forced offline in minutes, which
  exposes the PSK typed into the setup form. WPA3 clients are not exposed to
  this. Provision where nobody can listen in, or from a WPA3-capable phone.
- ICMP and IP reassembly are disabled in lwIP (transport 9.4, 5.7).

## Production checklist

This firmware is a reference design. It is built for development: the flash is
readable, the control page is plain HTTP and the logs are verbose. Work through
this list before you ship units. Items marked **(not implemented)** need code;
the others are configuration, tooling or testing.

### Security

- [ ] **Flash encryption (release mode).** Without it, anyone holding a board
  can read `k_dev`, the Wi-Fi password and the admin password hash over USB
  with esptool. `k_dev` lets them impersonate the device, and the Argon2id
  hash can be attacked offline. Enable `CONFIG_SECURE_FLASH_ENC_ENABLED` in
  release mode. This burns eFuses and cannot be undone: try it on a few
  boards first.
- [ ] **NVS encryption.** Turn on `CONFIG_NVS_ENCRYPTION` with the HMAC-based
  scheme (`CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC`), so NVS keys are derived
  from an eFuse key rather than stored in a keys partition.
- [ ] **Secure Boot V2.** Only images signed with your key boot
  (`CONFIG_SECURE_BOOT`). Keep the signing key off the build machines, in an
  HSM or an offline machine. Release mode also disables JTAG.
- [ ] **Lock down the ROM download mode.** Choose
  `CONFIG_SECURE_ENABLE_SECURE_ROM_DL_MODE` (secure download mode: flashing
  only, no reading back) or `CONFIG_SECURE_DISABLE_ROM_DL_MODE`, so a board in
  the field cannot be read out or freely reflashed over USB.
- [ ] **HTTPS for the control page (not implemented).** Today passwords, login
  tokens and a PSK set from the control page cross the LAN in clear text. The
  intended design:
  - Generate an RSA-2048 key and an X.509 certificate for each board **at
    flashing time** on the production station, not on the board. Use the name
    `shieldled-<mac>.local`, with the MAC read through esptool.
  - Sign it with your own CA, and install the CA on the devices that open the
    control page. They then get no browser warning. Self-signed certificates
    also work, but every browser warns once.
  - Store the key and certificate in their own NVS partition (for example
    `tls`, after the app), written with `nvs_partition_gen.py` and esptool.
    Factory reset erases only `nvs`, so the certificate survives it.
  - Serve the API with `esp_https_server` on 443, with mbedTLS buffers in
    PSRAM (`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`). Port 80 only redirects
    (`308` keeps the method of API calls). Fall back to HTTP when no
    certificate is present.
  - Show the certificate's SHA-256 fingerprint on the OLED, on `/api/info`
    and on the setup page, so users can check it.
  - Keep the setup portal on HTTP: phones only detect captive portals over
    HTTP, and the setup network is WPA2/WPA3-protected.
  - Do not send HSTS: with private certificates on `.local` names, it can lock
    users out after a re-key.
  - Without flash encryption, the TLS key is as readable as `k_dev`.
- [ ] **PSK changes over HTTP.** Until HTTPS is in place, build with
  `CONFIG_FW_API_ALLOW_PSK_CHANGE` off, so re-keying goes through a factory
  reset and the WPA-protected setup network.
- [ ] **Setup network password.** 8 digits can be brute-forced offline from a
  captured WPA2 handshake. Use a longer random password (print it on the unit
  label or show it as a QR code on the OLED), or run the setup network
  WPA3-only (`WIFI_AUTH_WPA3_PSK`).
- [ ] **Open setup network off.** `CONFIG_FW_PROV_AP_OPEN` must be `n`.
- [ ] **Quiet the console.** The setup network password is logged at WARN on
  every unprovisioned boot (`main/app_main.c`). Remove that line, or set the
  log level to ERROR (`CONFIG_LOG_DEFAULT_LEVEL_ERROR`), if anyone can attach
  to the USB port.
- [ ] **Login throttling per client (not implemented).** The throttle is per
  device: any LAN host can keep the admin locked out. Throttle per source
  address, or accept the risk on trusted networks.
- [ ] **Unauthenticated endpoints.** `/api/info` and `/api/status` show the
  SSID, IP, device ID and counters to anyone on the LAN. Put them behind login
  if that matters for your installations.
- [ ] **DNS rebinding (not implemented).** Check the `Host` header against the
  device's hostname and IP, so a malicious web page cannot reach the API
  through the user's browser.
- [ ] **Firmware updates (not implemented).** There is no OTA: the partition
  table has a single factory app. If units must be updated in the field, add
  `ota_0`/`ota_1` partitions, signed images (Secure Boot), and rollback
  (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`).
- [ ] **Physical factory reset.** Anyone who can hold the button for 5 s can
  wipe a unit and take it over through the setup network. Mount the board so
  the button is not reachable, if that matters.
- [ ] **Key management.** Generate each installation's PSK on a trusted
  machine and keep it in a password manager or vault. Re-key the installation
  if a unit is lost without flash encryption.

### Quality and reliability

- [ ] **LED signal on the real hardware.** Measure T0H, T1H and the bit
  period with a scope on all four outputs, through the level shifter, at the
  end of the longest cable. The targets are 312 ns, 625 ns and 1.25 µs. Check
  colour order and a full-length 1024 (RGB) or 768 (RGBW) strip.
- [ ] **Power.** Inject power along long strips. Confirm the supply holds at
  full white at the brightness you allow, and that the board does not brown
  out when every LED turns on at once.
- [ ] **Outputs at power-up.** Confirm OE keeps the strips dark from power-on
  until the first frame (about 1 s), with a scope on the data lines.
- [ ] **Soak test.** Stream full-size frames (4 × 1024 RGB at 30 fps) from a
  real controller for 24 h or more. Watch for crashes and resets, and check
  `refresh_errors`, `dropped` and `min_free_internal` in `/api/status`.
- [ ] **Open issue: GDMA link error.** `gdma_link_mount_buffers ... lli full`
  was logged once during bring-up. Find out why before shipping (see
  `main/leds.c` and esp_lcd's i80 driver).
- [ ] **Stack and heap margins.** The HTTP task overflowed at 8 KB (Argon2id)
  and now has 16 KB. Measure every task's high-water mark under load
  (`uxTaskGetStackHighWaterMark`) and keep at least 25 % free. Run a build with
  `CONFIG_HEAP_POISONING_COMPREHENSIVE` and
  `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` through the soak test.
- [ ] **Network faults.** Restart the access point, move it to another
  channel, give the board a new DHCP lease, and take Wi-Fi away for minutes and
  hours. The board must come back by itself, and the controller must
  reconnect.
- [ ] **Hostile input.** Fuzz the HTTP API (oversized and malformed bodies,
  slow clients), and send ShieldNet frames that are malformed, out of order or
  replayed.
- [ ] **Interoperability.** Run the libshieldnet and goshieldnet controller
  test suites against a unit.
- [ ] **Watchdogs and crash data.** Review the task watchdog timeout (30 s
  here) and keep the brownout detector on. Store core dumps in flash
  (`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH`, encrypted under flash encryption) so
  field crashes can be analysed.
- [ ] **Wi-Fi country.** The firmware does not set a regulatory domain. Set it
  for your markets with `esp_wifi_set_country_code`.
- [ ] **Releases.** Build from a git tag, so the version reads `v1.2.0`
  rather than a `-dirty` hash. Pin the build image by digest
  (`espressif/idf@sha256:…`), and keep `dependencies.lock` and the
  libshieldnet submodule pinned. Archive the ELF of every release to decode
  field backtraces.
- [ ] **Production flashing.** Script the station: flash the bootloader,
  partition table and app (and the TLS partition once HTTPS exists). Read the
  MAC, record it with the unit's serial number, then boot once and record the
  setup network password for the label.
- [ ] **SD card.** FAT can be corrupted by a power cut during a write. If the
  card holds anything important, write files only when needed and test pulling
  the power mid-upload.

## Layout

```
main/app_main.c     boot: setup mode or station mode
main/board.h        pins
main/config.c       NVS: settings, Wi-Fi, k_dev + device_id, password hash
main/net.c          SoftAP (+DHCP captive URI) and station with reconnect
main/portal.c       provisioning HTTP + captive DNS (dns_server.c, Espressif example)
main/sn_server.c    ShieldNet device: rx/agent tasks, ops table, mDNS
main/leds.c         4 outputs over LCD_CAM + GDMA: render task, frame buffer, OE
main/effects.c      demo effects
main/http_api.c     station HTTP API; auth.c sessions; http_util.c helpers
main/button.c, status_led.c, sd_card.c, oled.c
main/www/           provision.html, index.html (embedded)
components/shieldnet/  libshieldnet submodule + IDF component
```
