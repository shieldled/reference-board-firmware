# ShieldLED S3 reference firmware

Firmware for the ESP32-S3-WROOM-1 reference board. It is a ShieldNet LED
device driving four outputs: WS2812B (RGB, up to 1024 LEDs each) or SK6812
(RGBW, up to 768 each). You provision it from a phone, and once it is on the
network it has an HTTP API and a control page.

## Quick start

1. Build and flash (see [Build](docs/build.md)).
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
## Documentation

- [Build and flash](docs/build.md)
- [Making a release](docs/release.md) and the [changelog](CHANGELOG.md)
- [Hardware](docs/hardware.md): pins, LED outputs, button, status LED, OLED, SD card
- [Other boards](docs/other-boards.md): running the firmware on ESP32-S3 development boards
- [Provisioning](docs/provisioning.md)
- [Demo effects](docs/demo-effects.md)
- [LED output engine](docs/led-engine.md)
- [Frame memory layout](docs/frame-layout.md)
- [SLR recordings](docs/slr-format.md): the recording file format
- [RAM layout](docs/memory.md)
- [Flash layout and partitions](docs/partitions.md)
- [ShieldNet](docs/shieldnet.md)
- [HTTP API](docs/http-api.md)
- [Security and production checklist](docs/security.md)

See [docs/README.md](docs/README.md) for the source layout.

## License

Apache License 2.0, see [LICENSE](LICENSE). libshieldnet and the managed components carry their own licences.
