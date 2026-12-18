# Build and flash

## Requirements

- ESP-IDF **v6.0**, either:
  - the `espressif/idf:v6.0` Docker image (no local install needed), or
  - a local ESP-IDF v6.0 install.
- git, to fetch the libshieldnet submodule.
- Internet access on the first build: the ESP-IDF component manager downloads
  `mdns`, `cjson` and `libsodium` into `managed_components/`. The versions are
  pinned in `dependencies.lock`.

## Get the sources

```sh
git clone --recursive <this repo>
# or, in a clone made without --recursive:
git submodule update --init
```

libshieldnet is the submodule `components/shieldnet/libshieldnet`, pinned to
1.1.0. `components/shieldnet` turns it into an ESP-IDF component through the
library's `shieldnet.cmake`. The make targets fetch the submodule if it is
missing.

## Compile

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
size (80 MHz, 16 MB). The flash runs in QIO mode: `flash_args` says `dio`,
because the bootloader switches the chip to QIO itself (its log shows
`SPI Mode : QIO`). Do not change it to DIO; see
[LED output engine](led-engine.md#psram-flash-and-the-led-dma).

`make clean` deletes `build/`.

## Configuration

The project settings are in `sdkconfig.defaults`:

- target `esp32s3`, 16 MB flash, octal PSRAM, 240 MHz;
- the custom partition table (`partitions.csv`, see [Flash layout and partitions](partitions.md));
- flash in QIO mode, which the LED outputs depend on (see [LED output engine](led-engine.md#psram-flash-and-the-led-dma));
- lwIP and Wi-Fi buffer sizes (see [ShieldNet](shieldnet.md)).

`sdkconfig` is generated from `sdkconfig.defaults` on the first build and is
not committed. **If you change `sdkconfig.defaults`, delete `sdkconfig`** (or
run `make clean`) before building again: an existing `sdkconfig` takes
precedence over the defaults.

Firmware options are under `idf.py menuconfig` → **ShieldLED S3 firmware**:

- the ShieldNet port (default 7700);
- the LEDs per output on first boot;
- where the LED DMA buffer lives (see [LED output engine](led-engine.md));
- an open provisioning AP (development only);
- the OLED, the SD card and its upload limit;
- whether the PSK can be changed over HTTP (on by default).

To run menuconfig in Docker:

```sh
docker run --rm -it -v "$PWD":/project -w /project espressif/idf:v6.0 idf.py -B build menuconfig
```

## Flash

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

Flashing does not erase NVS, so the provisioning survives a reflash, unless
the new firmware cannot read it (see [Flash layout](partitions.md#factory-reset)).
To start from scratch:

- hold the button for 5 s (factory reset), or
- run `esptool --chip esp32s3 -p /dev/ttyACM0 erase-flash` before flashing.
