# RAM layout

The ESP32-S3 has 512 KiB of internal SRAM. The module adds octal PSRAM, run at
80 MHz (`CONFIG_SPIRAM_SPEED_80M`) and mapped into the heap
(`CONFIG_SPIRAM_USE_MALLOC`). The firmware keeps the large, mostly sequential
buffers in PSRAM and leaves internal RAM for stacks, drivers and anything DMA
or ISR code touches.

## Static use

From `idf.py size` on the current build:

| Region | Used | Total | Notes |
|---|---|---|---|
| DIRAM `.text` | 65 KiB | | Code that must run from RAM (ISRs, flash-write paths) |
| DIRAM `.data` + `.bss` | 61 KiB | | Static variables |
| DIRAM total | 126 KiB | 334 KiB | The rest is heap |
| IRAM | 16 KiB | 16 KiB | Vectors and IRAM code: full |
| Flash code / rodata | 854 / 215 KiB | | Run from flash through the cache |

Static buffers of note: the 2 KiB datagram buffer in `sn_rx` and the 1 KiB
response scratch (`SHIELDNET_MAX_RESPONSE_BODY`) are in `.bss`.

## Heap allocation policy

- `CONFIG_SPIRAM_USE_MALLOC`: `malloc` requests of 16 KiB or more
  (`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL`) go to PSRAM; smaller ones go to
  internal RAM first. 32 KiB of internal RAM is reserved for DMA and drivers
  (`CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL`).
- `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`: Wi-Fi and lwIP buffers go to PSRAM.
- The firmware asks for PSRAM explicitly (falling back to internal RAM) for
  the LED frame buffers, the ShieldNet agent buffers and KCP segments.
- FreeRTOS task stacks are in internal RAM.

## Buffers

| Buffer | Size | Region | Source |
|---|---|---|---|
| LED DMA buffers, `NBUF` × `BUF_MAX` | 2 × 99264 B | PSRAM | `main/leds.c` |
| … with `CONFIG_FW_LED_DMA_INTERNAL` | 1 × 99264 B | internal, DMA-capable | `main/leds.c` |
| Frame buffer `s_fb` | 16384 B | PSRAM | `main/leds.c` |
| Render copy `s_out` | 16384 B | PSRAM | `main/leds.c` |
| Agent `g_raw`, `g_dec`, `g_decomp` | 3 × 16512 B | PSRAM | `main/sn_server.c` |
| Agent `g_enc` (responses) | 1280 B | PSRAM | `main/sn_server.c` |
| KCP segments | up to 64 × ~1.4 KiB receive, 6 KiB send queue | PSRAM | libshieldnet, `ikcp_allocator` |
| Wi-Fi RX buffers | 16 static + up to 64 dynamic | PSRAM | `sdkconfig.defaults` |
| lwIP UDP mailbox | 64 datagrams | pbufs in PSRAM | `CONFIG_LWIP_UDP_RECVMBOX_SIZE` |
| Argon2id work area (login, password change) | 64 KiB, while hashing | PSRAM (above 16 KiB) | libsodium |
| Recorder slots and encode buffer (`slr_rec`) | 24 × 16 KiB + ≈ 16.1 KiB, allocated on the first recording and kept until reboot | PSRAM | `main/slr_rec.c` |
| Player state buffer (`slr_play`, with a card, also in setup mode) | 16384 B, permanent | PSRAM | `main/slr_play.c` |
| Player payload buffer (while playing) | ≈ 16.1 KiB | internal, DMA-capable (PSRAM if internal RAM is short) | `main/slr_play.c` |
| Controller pixels saved during playback | 16384 B | PSRAM | `main/leds.c` |
| Recorder LZ4 state (while recording) | 16 KiB | PSRAM (internal if PSRAM is short) | `main/slr_rec.c` |
| Recorder staging (while recording) | 16 KiB | internal, DMA-capable | `main/slr_rec.c` |
| Wi-Fi scan results (setup portal) | 20 records | internal | `main/portal.c` |

Recording refuses to start (503 `not enough memory to record`) below 48 KiB
plus the 32 KiB reserve of free internal RAM, plus 6.5 KiB on the first
recording after boot. The check runs after the 16 KiB staging buffer (and an
internal LZ4 state, if PSRAM was short) is allocated, so about 96 KiB must be
free before the PUT (plus 6.5 KiB on the first recording after boot).

The [frame layout](frame-layout.md) page describes what each frame buffer
holds, byte by byte.

## Tasks

| Task | Stack | Priority | Created by | Role |
|---|---|---|---|---|
| `main` | 8 KiB | 1 | ESP-IDF | Start-up, then returns |
| `sn_rx` | 8 KiB | 7 | `sn_server.c` | Receives datagrams, admission, prefix table |
| `leds` | 4 KiB | 6 | `leds.c` | Render, encode, queue DMA transfers |
| `sn_agent` | 12 KiB | 5 | `sn_server.c` | Opens messages, runs commands, publishes frames |
| `v3tick` | 8 KiB | 5 | libshieldnet | KCP and session timers (every 5 ms) |
| `httpd` | 16 KiB | 5 | `http_api.c` / `portal.c` | HTTP API or setup portal (Argon2id needs more than 8 KiB) |
| `dns_server` | 4 KiB | 5 | `portal.c` | Captive DNS, setup mode only |
| `button` | 4 KiB | 5 | `button.c` | Button debounce and actions |
| `slr_rec` | 6144 B | 4 | `slr_rec.c` | Writes the recording to the SD card; created on the first recording and kept until reboot |
| `slr_play` | 6144 B | 5 | `slr_play.c` | Plays the recording: reads the file, waits for each frame's time, publishes it; created with a card and kept |
| `status_led` | 3 KiB | 2 | `status_led.c` | Status LED patterns |
| `oled` | 4 KiB | 2 | `oled.c` | Display refresh, if a display is found |
| `tiT` (lwIP) | 3 KiB | 18 | ESP-IDF | TCP/IP stack |
| `sys_evt` | 2.3 KiB | 20 | ESP-IDF | Default event loop |
| `esp_timer` | 3.5 KiB | 22 | ESP-IDF | High-resolution timers |
| Wi-Fi | driver default | 23 | ESP-IDF | Wi-Fi driver |

Tasks are not pinned to a core, except where ESP-IDF pins its own. `sn_rx`
runs above the agent so datagrams are drained even while a frame is being
processed.

In setup mode the ShieldNet tasks do not run (with a card, the `slr_play` task and its 16 KiB state buffer do, for the button). Once the board is provisioned it
restarts as a station, so the setup portal, its DNS task and the AP's buffers
are not in memory during normal operation.

## Checking the headroom

- `GET /api/status` reports `free_internal`, `min_free_internal` (the lowest
  since boot) and `free_psram`.
- The boot log prints the same three figures after start-up
  (`free heap: internal …`).
- With `CONFIG_FW_LED_DMA_INTERNAL`, expect about 97 KiB less internal heap.

Keep `min_free_internal` well above the 32 KiB DMA reserve under load (a soak
test with full-size frames and an open control page). See the production
checklist in [security.md](security.md).
