# Flash layout and partitions

The ESP32-S3-WROOM-1 on the reference board has 16 MB of flash, accessed in
QIO mode at 80 MHz (see [LED output engine](led-engine.md#psram-flash-and-the-led-dma) for why
not DIO). The partition table is `partitions.csv`, selected by
`CONFIG_PARTITION_TABLE_CUSTOM` in `sdkconfig.defaults`.

## Map

```
 0x000000 ┌───────────────────────────┐
          │ bootloader                │  21 KiB used (bootloader.bin)
 0x008000 ├───────────────────────────┤
          │ partition table           │  4 KiB
 0x009000 ├───────────────────────────┤
          │ nvs            24 KiB     │  settings, Wi-Fi, k_dev, password hash
 0x00F000 ├───────────────────────────┤
          │ phy_init        4 KiB     │  unused (see below)
 0x010000 ├───────────────────────────┤
          │ factory         3 MiB     │  the application
          │   1.15 MiB used           │
 0x310000 ├───────────────────────────┤
          │ unallocated  12.9 MiB     │
 0x1000000└───────────────────────────┘
```

```csv
# Name,   Type, SubType, Offset,  Size
nvs,      data, nvs,     0x9000,  0x6000
phy_init, data, phy,     0xf000,  0x1000
factory,  app,  factory, 0x10000, 0x300000
```

| Partition | Offset | Size | Contents |
|---|---|---|---|
| (bootloader) | `0x0` | up to `0x8000` | Second-stage bootloader, `build/bootloader/bootloader.bin` |
| (partition table) | `0x8000` | `0x1000` | `build/partition_table/partition-table.bin` |
| `nvs` | `0x9000` | `0x6000` (24 KiB, 6 pages) | All persistent state, see below |
| `phy_init` | `0xF000` | `0x1000` | Reserved for PHY init data. Not read: `CONFIG_ESP_PHY_INIT_DATA_IN_PARTITION` is off, so the data compiled into the app is used |
| `factory` | `0x10000` | `0x300000` (3 MiB) | `build/shieldled_s3.bin` |

The app image is about 1.15 MiB (`idf.py size`: 854 KiB code, 215 KiB
read-only data), leaving 62 % of the partition free. The build checks that the
image fits (`check_sizes.py`).

There is a single factory app and no OTA data partition: updates are made over
USB. 12.9 MiB from `0x310000` up is not allocated.

## NVS contents

NVS is the only writable storage the firmware uses (the SD card holds only
user files). It has two namespaces:

### Namespace `fw`: settings and credentials

| Key | Type | Written by | Contents |
|---|---|---|---|
| `label` | string | provisioning, `PUT /api/config` | Device label (mDNS TXT, OLED) |
| `rgbw` | u8 | `PUT /api/config` | 0 = RGB, 1 = RGBW |
| `leds` | u16 | `PUT /api/config` | LEDs per output |
| `bright` | u8 | `PUT /api/config`, control page | Brightness 0–255 |
| `effect` | u8 | `PUT /api/demo`, control page | Demo effect id |
| `speed` | u8 | `PUT /api/demo`, control page | Demo speed 20–200 % |
| `demo` | u8 | button, `PUT /api/demo`, start of playback | Demo mode on/off |
| `port` | u16 | `PUT /api/config` | ShieldNet UDP port |
| `autoplay` | string | `PUT /api/playback`, control page | Name of the start-up recording (empty: none) |
| `ap_pass` | string | first unprovisioned boot | The unit's 8-digit setup network password |
| `ssid` | string | provisioning, `PUT /api/wifi` | Wi-Fi network |
| `wpass` | string | provisioning, `PUT /api/wifi` | Wi-Fi password |
| `pwhash` | string | provisioning, `PUT /api/password` | Admin password, Argon2id (libsodium `crypto_pwhash_str`, t=3, m=64 KiB) |

A missing or out-of-range setting falls back to its default: the Kconfig
value for `leds` and `port`, RGB, demo off.

### Namespace `sn`: ShieldNet identity

| Key | Type | Contents |
|---|---|---|
| `k_dev` | blob, 32 B | The device key derived from the installation PSK (`sn_provision_kdev`). The PSK itself is never stored |
| `dev_id` | blob, 8 B | The `device_id` the key was derived for: STA MAC ‖ `00 00` |

### Namespace `phy`: radio calibration

With `CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE` (the default), the Wi-Fi
driver stores its RF calibration in NVS. A factory reset erases it, and the
next boot runs a full calibration (it takes slightly longer).

### When a unit counts as provisioned

`config_is_provisioned()` needs `ssid`, `k_dev` and `pwhash`. If any is
missing, the board boots into setup mode.

### Factory reset

A factory reset (button held 5 s, or `POST /api/factory-reset`) calls
`nvs_flash_erase()`: the **whole `nvs` partition** is erased, not just the
namespaces. Deleting keys would only mark the old entries as erased, so a
stale copy of `k_dev` could stay readable in flash. Erasing the pages removes
it.

The erase runs on the task that restarts the chip, after the SD card is
unmounted, and every restart after boot goes through that task's code, so no
restart cuts the erase short. `POST /api/factory-reset` answers before it
erases. A 5 s hold while a restart is already under way still erases, unless
that restart has already checked for a reset (milliseconds before the chip
resets); then the board restarts unchanged: hold the button again.

If the erase itself fails (a flash error), the board logs
`factory reset: erasing NVS failed: <error>` on the serial console and
restarts anyway, with all or part of the old NVS content, `k_dev`
included. `POST /api/factory-reset` has answered 200 by then and the control
page says the device is erasing, so the serial log is the only report. A
board that comes back in setup mode may still hold the old key in a page the
erase did not reach. Before handing such a unit on, erase the partition over
USB: `esptool --chip esp32s3 -p /dev/ttyACM0 erase-region 0x9000 0x6000`
(the `nvs` offset and size above).

`esptool erase-flash` erases everything, including the app. Flashing with
`write-flash @flash_args` writes only the bootloader, the partition table and
the app, so NVS, and the provisioning, survive a reflash.

If `nvs_flash_init` reports that NVS has no free pages (the `nvs` partition
was truncated, for example by a partition table that changed its size) or
was written in a newer format (firmware built with an older ESP-IDF flashed
over a newer one), the firmware erases the partition and starts
unprovisioned. Everything is lost as in a factory reset, and the unit gets a
new setup network password, so a password printed on its label no longer
matches: read the new one on the OLED or the serial console.

### Sizing

NVS stores data in 32-byte entries; strings and blobs take one entry plus
their length rounded up to 32 bytes. The firmware's own data is under 1 KiB. The 6 pages give room for wear levelling, as each
write appends a new entry until a page is full and garbage-collected. Settings
are written only when they change from the API, the control page or the
button, never periodically.

## Flash and PSRAM

NVS writes stall flash and PSRAM (they share the cache). Effects on this
firmware:

- With the default LED DMA buffers in PSRAM, a frame on the wire during a
  settings save can glitch (see [LED output engine](led-engine.md)).
- Code that runs from ISRs during flash writes must be in IRAM. The LED
  transfer-done ISR is `IRAM_ATTR`.

## Changing the table for production

Add partitions after `factory`, or shrink `factory` (the image needs about
1.2 MiB). Typical additions:

| Need | Partition | Notes |
|---|---|---|
| Field updates | `otadata` (`data, ota`, 8 KiB) and `ota_0` / `ota_1` (`app`, 3 MiB each) instead of `factory` | Pair with Secure Boot and `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` |
| NVS encryption | `nvs_keys` (`data, nvs_keys`, 4 KiB) | Not needed with the HMAC-based scheme (`CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC`) |
| Per-board TLS certificate | `tls` (`data, nvs`, 16 KiB) | Written at production; a factory reset does not erase it |
| Core dumps | `coredump` (`data, coredump`, 64 KiB) | `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH` |

For example, with OTA and a core-dump partition:

```csv
# Name,    Type, SubType,  Offset,   Size
nvs,       data, nvs,      0x9000,   0x6000
otadata,   data, ota,      0xf000,   0x2000
phy_init,  data, phy,      0x11000,  0x1000
ota_0,     app,  ota_0,    0x20000,  0x300000
ota_1,     app,  ota_1,    0x320000, 0x300000
coredump,  data, coredump, 0x620000, 0x10000
tls,       data, nvs,      0x630000, 0x4000
```

App partitions must start on a 64 KiB boundary. After changing
`partitions.csv`, run `make clean` (or delete `build/`) and flash all three
images. Provisioning survives only if `nvs` keeps its offset and size; if it
moves, the board starts unprovisioned.
