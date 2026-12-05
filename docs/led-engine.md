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

A shorter strip sends a proportionally shorter transfer.

By default there are two DMA buffers in PSRAM, so the next frame is encoded
while the current one is on the wire. The catch is that a frame on the wire
while NVS is being written (a settings save) may glitch, because flash writes
cut off PSRAM. `CONFIG_FW_LED_DMA_INTERNAL` uses one buffer in internal RAM
instead: no such glitch, but 98 KiB less internal heap and about 28 fps at full
length. `GET /api/status` reports free internal RAM, so you can check the
headroom on your build.

The byte layout of the frame buffer and the DMA buffer, and the path a frame
takes from the network to the strips, are in [Frame memory layout](frame-layout.md).
The RAM budget is in [RAM layout](memory.md).
