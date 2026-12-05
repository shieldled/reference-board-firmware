# ShieldLED S3 reference firmware

Firmware for the ESP32-S3-WROOM-1 reference board. It is a ShieldNet LED
device driving four outputs: WS2812B (RGB, up to 1024 LEDs each) or SK6812
(RGBW, up to 768 each). You provision it from a phone, and once it is on the network it has an
HTTP API and a control page.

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
- where the LED DMA buffer lives (see [LED output](#led-output));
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

## Pins

| Function | GPIO | Notes |
|---|---|---|
| Status LED | 5 | active high |
| USR_BTN | 4 | active low |
| LED outputs 0–3 | 9, 10, 11, 12 | LCD_CAM i80 data lines 0–3, GDMA |
| Spare (i80 D4–D7, D/C, WR) | 21 | routed at init, then released: leave unconnected |
| LED output enable | 13 | active low, driven low once the strips are cleared |
| SD_VDD enable | 14 | active low (P-MOSFET) |
| SD card detect | 1 | active low |
| SDMMC CLK/CMD/D0–D3 | 40/41/39/38/2/42 | 4-bit, falls back to 1-bit |
| OLED SCL/SDA | 17/18 | SSD1306 at 0x3C/0x3D, optional |

All of them are defined in `main/board.h`.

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

## Button and status LED

| USR_BTN | Action |
|---|---|
| Short press (< 1 s) | Toggle demo mode (the setting is saved) |
| Hold ≥ 5 s, release | Factory reset: erases NVS (settings, Wi-Fi, `k_dev`, password) and restarts in setup mode |

A button held down while the board boots does nothing until it is released.

| Status LED | State |
|---|---|
| 4 Hz blink | Setup mode (access point) |
| 1 Hz blink | Connecting to Wi-Fi |
| Short flash every 2 s | Online, no ShieldNet client |
| On, short blip off every 2 s | A ShieldNet client is connected |
| Fast flicker | Button held long enough: release to factory reset |

## LED output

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

The LED type and LEDs per output are set from the control page or with
`PUT /api/config`. A change ends the current ShieldNet session, because the
controller's `DEVICE_INFO` no longer describes the strips.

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
