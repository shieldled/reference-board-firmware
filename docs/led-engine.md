# LED output engine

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

A shorter strip sends a proportionally shorter transfer. When the layout
shrinks, the next three frames are sent at the old length with a black
tail, since LEDs past the new end would keep their last colour.

By default there are two DMA buffers in PSRAM, so the next frame is encoded
while the current one is on the wire. The catch is that a frame on the wire
while NVS is being written (a settings save) may glitch, because flash writes
cut off PSRAM. `CONFIG_FW_LED_DMA_INTERNAL` uses one buffer in internal RAM
instead: no such glitch, but 98 KiB less internal heap and about 23 fps at 1000
LEDs (measured). `GET /api/status` reports free internal RAM, so you can check the
headroom on your build.

The byte layout of the frame buffer and the DMA buffer, and the path a frame
takes from the network to the strips, are in [Frame memory layout](frame-layout.md).
The RAM budget is in [RAM layout](memory.md).

## PSRAM, flash and the LED DMA

The default DMA buffers are in PSRAM, and the GDMA reads them while the
strips are lit. Two facts about the ESP32-S3 make that fragile:

- **The LCD treats an empty FIFO as the end of the transfer.** Its output FIFO
  holds only a few microseconds of data at 3.2 MHz. If the GDMA cannot fetch
  from PSRAM for longer than that, the LCD raises "transfer done" early.
- **Flash and PSRAM share one bus (MSPI).** Every instruction or constant
  the CPU fetches from flash on a cache miss holds that bus, and PSRAM waits.
  Cache write-backs to PSRAM, like the one esp_lcd does on each 97 KiB buffer
  before queuing it, compete for the same bus.

When the "transfer done" comes early, esp_lcd's interrupt tries to load the
next queued frame while the DMA still owns the first descriptor. That fails,
and gdma-link logs:

```
E (51264) gdma-link: gdma_link_mount_buffers(195): lli full start=0 need=24 avail=0
```

esp_lcd ignores the error (`esp_lcd_panel_io_i80.c`, the transaction ISR) and
restarts the DMA on the previous chain. The new frame is lost, and the strips
may latch a partial or mixed frame until the next one. `tx_color` has already
returned `ESP_OK` by then, so the firmware cannot see the failure through the
API. Nothing hangs, and the frames after it are normal.

### What was measured

On the reference board (1000 RGB LEDs per output, demo mode at about 33
frames/s, PSRAM at 80 MHz), with flash in DIO mode, about one transfer every
40 s finished early:

| Build (6 min each unless noted) | Early transfers |
|---|---|
| 2 DMA buffers in PSRAM, flash DIO (old default) | 5 (about 1.7 per minute over 30 min of runs) |
| 1 DMA buffer in PSRAM (no write-back during a transfer) | 1 in 5 min (about 3× fewer per minute on the wire) |
| Frame buffers `s_fb`/`s_out` in internal RAM | 8 |
| Wi-Fi and lwIP buffers in internal RAM | 5 |
| Larger CPU caches (32 KiB I, 64 KiB D, 64-byte lines) | 5 |
| 1 DMA buffer in internal RAM | 0 in 5.5 min |
| **2 DMA buffers in PSRAM, flash QIO (new default)** | **0 in 21 min (42 000 frames)** |

Network load (HTTP polling, a UDP flood) and PSRAM traffic from the CPU made
no measurable difference. The flash mode did: in DIO, each cache-line fill
from flash holds the bus about twice as long as in QIO, which was long
enough to drain the LCD's FIFO.

### What the firmware does

- The flash runs in **QIO** (`CONFIG_ESPTOOLPY_FLASHMODE_QIO` in
  `sdkconfig.defaults`). Do not switch it back to DIO, and check that the
  bootloader log reads `SPI Mode : QIO` on new hardware or with another flash
  chip.
- **Every transfer is timed.** The transfer-done interrupt checks that each
  transfer took at least 90 % of its time on the wire. A shorter one is
  counted in `refresh_errors` (`/api/status`, and STATUS for the controller),
  and the render task logs:

  ```
  W (51264) leds: LED transfer finished early (1 so far): a frame was lost or torn
  ```

QIO removes the problem by shortening the stalls, not by preventing them.
More code running from flash (a controller streaming, HTTPS in future) uses
up some of that margin. If `refresh_errors` starts climbing:

- build with `CONFIG_FW_LED_DMA_INTERNAL`, which has no PSRAM reads at all, at
  the cost of 97 KiB of internal RAM and about 23 fps at full length;
- or move the DMA to small internal bounce buffers that the encoder fills
  chunk by chunk (not implemented).

