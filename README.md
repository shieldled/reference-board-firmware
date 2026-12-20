# ShieldLED S3 reference firmware

[![CI](https://github.com/shieldled/reference-board-firmware/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/shieldled/reference-board-firmware/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/tag/shieldled/reference-board-firmware?label=release&sort=semver)](https://github.com/shieldled/reference-board-firmware/tags)
[![License: Apache-2.0](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![ESP-IDF v6.0](https://img.shields.io/badge/ESP--IDF-v6.0-e7352c.svg)](https://github.com/espressif/esp-idf)
[![Target: ESP32-S3](https://img.shields.io/badge/target-ESP32--S3-f39c12.svg)](docs/hardware.md)
[![SBOM: SPDX](https://img.shields.io/badge/SBOM-SPDX%202.2-4c9a2a.svg)](docs/release.md)

Firmware for the **ESP32-S3-WROOM-1 reference board**: a
[ShieldNet](docs/shieldnet.md) LED device with four outputs, set up from a
phone and controlled from a browser.

Part of [ShieldLED](https://shieldled.com), made by
[BlackShield LDA](https://blackshield.pt).

| | |
|---|---|
| **Documentation** | [oss.shieldled.com](https://oss.shieldled.com): guides, the ShieldNet protocol and the open source libraries |
| **Reference hardware** | [shieldled/reference-board](https://github.com/shieldled/reference-board): the KiCad design this firmware runs on |
| **ShieldNet library** | [shieldled/libshieldnet](https://github.com/shieldled/libshieldnet): the C implementation used here |

---

## Features

**LED output**
- Four outputs driven by LCD_CAM and GDMA: WS2812B (RGB, up to 1024 LEDs
  each) or SK6812 (RGBW, up to 768 each), at about 32 fps at full length.
- Global brightness, and a clean blank of LEDs past a shorter frame, with
  output off or at a restart.

**ShieldNet**
- Streams pixel frames from a ShieldNet controller over UDP, encrypted and
  authenticated with the installation's PSK.
- Found on the network by mDNS (`_sled_s3._udp`), with a stable device name.

**Set-up and control**
- Phone set-up: a setup Wi-Fi network with a captive portal picks the network,
  the PSK (paste or generate) and an admin password.
- A control page and an [HTTP API](docs/http-api.md): status, strips,
  brightness, demo, recordings, SD files, Wi-Fi, PSK, restart and factory
  reset.
- 16 built-in [demo effects](docs/demo-effects.md) with adjustable speed.

**Recording and playback**
- Records the controller's stream to the SD card as `.slr` files
  ([format](docs/slr-format.md)) and plays them back, looped or once.
- A start-up recording plays at power-on; uploads that replace a file survive
  a power cut.

**On the board**
- One button: a short press toggles the demo, two presses open a login
  window, a 1–5 s hold starts or stops playback, a 5 s hold resets to factory
  settings.
- A status LED for every state, and an optional SSD1306 OLED that shows the
  setup network, the address and the state.

**Security**
- A per-client login throttle with a shared guess budget, so one client
  cannot lock the admin out.
- Requests with a foreign `Host` or `Origin` are refused (DNS rebinding).
- A Wi-Fi, PSK or admin password change and a factory reset need the admin
  password again. See [Security and production](docs/security.md).

**Verified**
- Host tests of the codec, the recorder, the SD replace, the LED tail rules,
  the login throttle, the captive DNS and more, under ASan and UBSan.
- [TLA+ models](verification) of the restart owner, the SD card users, the
  recorder and the playback arbitration, checked in CI.

---

## Quick start

1. [Build and flash](#build-from-source) the firmware.
2. Power the board. The status LED blinks fast (4 Hz): it is in setup mode.
   The OLED, if fitted, and the serial console show the setup network and its
   password.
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
7. Point the controller at the board with the same PSK. A short press of the
   board button toggles the built-in demo at any time.

---

## Build from source

### Requirements

| | |
|---|---|
| git | to clone the repository and its `libshieldnet` submodule |
| Docker | the `espressif/idf:v6.0` image, **or** a local [ESP-IDF v6.0](https://docs.espressif.com/projects/esp-idf/en/v6.0/esp32s3/get-started/) install |
| esptool 5.x | to flash after a Docker build (`pip install esptool`) |
| Internet | on the first build: the component manager fetches `mdns`, `cjson` and `libsodium` (pinned in `dependencies.lock`) |

### 1. Check out

```sh
git clone --recursive https://github.com/shieldled/reference-board-firmware.git
cd reference-board-firmware
```

In a clone made without `--recursive`, fetch the submodule with
`git submodule update --init` (the make targets also do it when it is
missing).

### 2. Build

With Docker, no ESP-IDF install needed:

```sh
make docker-build
```

The Makefile assumes rootless Docker. With rootful Docker, see
[Build and flash](docs/build.md#compile) so `build/` keeps your ownership.

With a local ESP-IDF v6.0:

```sh
make build                                   # sources ~/esp/esp-idf-v6.0/export.sh
make build IDF_EXPORT=/path/to/export.sh     # another install
```

The images land in `build/`: `bootloader/bootloader.bin`,
`partition_table/partition-table.bin` and `shieldled_s3.bin`.

### 3. Flash

Connect the board's USB port. After a Docker build:

```sh
cd build && esptool --chip esp32s3 -p /dev/ttyACM0 -b 921600 write-flash @flash_args
```

With a local ESP-IDF:

```sh
make flash PORT=/dev/ttyACM0
make monitor PORT=/dev/ttyACM0               # Ctrl+] quits
```

If the port does not appear, hold **BOOT**, press **RESET**, then release
**BOOT**. Flashing keeps the provisioning; a factory reset clears it.

### 4. Test

```sh
make host-test                               # host cc + python3; ShieldNet tests need libsodium >= 1.0.19
sh verification/restart/check.sh             # each TLA+ model; Java 11+
```

---

## Documentation

| | |
|---|---|
| **Using the board** | [Hardware](docs/hardware.md) · [Provisioning](docs/provisioning.md) · [Demo effects](docs/demo-effects.md) · [Other boards](docs/other-boards.md) |
| **Interfaces** | [HTTP API](docs/http-api.md) · [ShieldNet](docs/shieldnet.md) · [SLR recordings](docs/slr-format.md) |
| **Internals** | [LED output engine](docs/led-engine.md) · [Frame memory layout](docs/frame-layout.md) · [RAM layout](docs/memory.md) · [Flash layout and partitions](docs/partitions.md) |
| **Building and shipping** | [Build and flash](docs/build.md) · [Making a release](docs/release.md) · [Changelog](CHANGELOG.md) · [Security and production](docs/security.md) |

More guides and the other ShieldLED projects are at
[oss.shieldled.com](https://oss.shieldled.com). The source layout is in
[docs/README.md](docs/README.md). Report
vulnerabilities as [SECURITY.md](SECURITY.md) describes.

## License

Copyright (c) 2025-2026 [BlackShield LDA](https://blackshield.pt).
[Apache License 2.0](LICENSE). Third-party code and its licences are listed in
[NOTICE](NOTICE); libshieldnet and the managed components carry their own
licences.
