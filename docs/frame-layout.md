# Frame memory layout

This page follows one pixel frame from the network to the LED data lines. It
gives the byte layout at each step and the buffer that holds it.

```
 Wi-Fi ─► lwIP ─► sn_rx ─► KCP ─► sn_agent ─────────────────────► leds_publish
          pbuf    2 KiB    seg-   raw ─► dec ─► (decomp) ─► frame      │
                  static   ments  AEAD   LZ4    PIXEL_FRAME parse      ▼
                  buffer   PSRAM  open   (opt.) zero-copy        frame buffer s_fb
                                                                  16 KiB, PSRAM
                                                                       │ memcpy
                                                                       ▼
 GPIO 9–12 ◄── LCD_CAM i80 ◄── GDMA ◄── DMA buffer ◄── encode ◄── s_out (render task)
                                         97 KiB × 2    brightness   16 KiB, PSRAM
                                         PSRAM                     (demo effects
                                                                    write here too)
```

| Step | Buffer | Size | Where | Owner |
|---|---|---|---|---|
| 1. Datagram | `buf` in `rx_task` | 2048 B | internal `.bss` | `sn_rx` task |
| 2. KCP reassembly | KCP segments | 1356 B payload each, up to `rcv_wnd` 64 | PSRAM (`ikcp_allocator`) | libshieldnet |
| 3. Sealed payload | `g_raw` | 16512 B (`NET_BUF`) | PSRAM | `sn_agent` task |
| 4. Plaintext | `g_dec` | 16512 B | PSRAM | `sn_agent` task |
| 5. Decompressed (when the message is compressed) | `g_decomp` | 16512 B | PSRAM | `sn_agent` task |
| 6. Frame buffer | `s_fb` | 16384 B | PSRAM, internal if PSRAM is full | `s_fb_lock` |
| 7. Render copy | `s_out` | 16384 B | PSRAM, internal if PSRAM is full | render task |
| 8. DMA buffer | `s_bufs[0..NBUF-1]` | 99264 B each | PSRAM (2) or internal (1) | render task / GDMA |

## 1. On the wire: the ShieldNet message

A PIXEL_FRAME travels as one ShieldNet message on the session's KCP byte
stream. Everything is big-endian.

```
 offset  size   field
 ──────  ─────  ─────────────────────────────────────────────────────────
      0      4  Size          payload bytes that follow (ciphertext + tag)
      4      4  OriginalSize  plaintext size before compression
      8      4  MessageType   low bits: command kind (PIXEL_FRAME = 0x00)
                              bit 31:   compressed (LZ4)
     12      8  MessageNum    starts at 1, strictly increasing;
                              also the AEAD nonce (never sent separately)
 ──────  ─────  ─────────────────────────────────────── 20-byte header = AAD
     20      N  ciphertext    XChaCha20-Poly1305 of the payload below
   20+N     16  tag           Poly1305
```

The 20-byte header is the AEAD's associated data, so it cannot be altered. The
nonce is `8 zero bytes | MessageNum | 8 zero bytes` and is not on the wire.

### The plaintext: PIXEL_FRAME

```
 offset  size   field
 ──────  ─────  ─────────────────────────────────────────────────────────
      0      8  FrameNumber   int64
      8      8  NotBefore     int64, Unix ns (0 = off; ignored: no pts)
     16      8  NotAfter      int64, Unix ns (0 = off; ignored: no pts)
     24      4  BufferLength  int32, bytes of pixel data
 ──────  ─────  ───────────────────────────────────────── 28-byte header
     28    4·P  pixels        P pixels, 4 bytes each: R, G, B, W
```

Pixels are always 4 bytes, whatever the LED type. On RGB strips W is ignored.
The device advertises `led_bpp` 3 or 4 in DEVICE_INFO so the controller knows
what the strips can show, but the wire format does not change.

### Sizes of a full frame

| | RGB, 4 × 1024 | RGBW, 4 × 768 |
|---|---|---|
| Pixels | 4096 | 3072 |
| Pixel data | 16384 B | 12288 B |
| PIXEL_FRAME plaintext | 16412 B | 12316 B |
| + tag | 16428 B | 12332 B |
| + message header | **16448 B** | 12352 B |
| KCP segments (MSS 1356 B) | 13 | 10 |
| UDP datagrams | 13 | 10 |

16448 bytes is the device's envelope (`ENVELOPE` in `main/sn_server.c`,
reported as `max_payload` in DEVICE_INFO and `envelope` in `/api/info`). A full
RGB frame fills it exactly, and a static assertion checks that both full frames
fit.

Each datagram is at most `SN_WIRE_MTU` (1400 bytes): 1356 bytes of KCP
payload and 44 bytes of KCP and ShieldNet framing. Datagrams never fragment at
the IP layer, and IP reassembly is turned off in lwIP.

## 2. Receive path

1. **Datagram.** `sn_rx` receives each datagram into a 2 KiB static buffer
   with `recvfrom`. It classifies the datagram (admission, or envelope for
   the current session) and passes envelopes to the transport.
2. **KCP.** KCP keeps out-of-order segments until the gap is filled. Segments
   are allocated with `ikcp_allocator`, which prefers PSRAM. The device
   advertises a receive window of 64 segments, about four full frames.
3. **Sealed payload (`g_raw`).** The agent task reads the 20-byte header from
   the stream, then `Size` bytes into `g_raw`.
4. **Plaintext (`g_dec`).** `sn_app_open` checks MessageNum (it must be higher
   than the last one) and opens the AEAD into `g_dec`.
5. **Decompressed (`g_decomp`).** If bit 31 of MessageType is set, the payload
   is LZ4-decompressed into `g_decomp`, and the result must be exactly
   `OriginalSize` bytes. Otherwise this step is skipped.
6. **Parse.** `frame_parse` reads the 28-byte header and points at the pixel
   data inside `g_dec` or `g_decomp`, without copying it. `BufferLength` must
   equal the bytes that follow the header. The command core then checks that it
   is a multiple of 4, at least one pixel, and no more than 4 × N pixels.
   A frame that fails is counted in STATUS `dropped` and never reaches the
   firmware.

The three agent buffers are `NET_BUF` = envelope + 64 bytes each. They are
allocated once at start-up and reused for every message.

## 3. The frame buffer (`s_fb`)

`op_publish` passes the pixels to `leds_publish`, which copies them into the
frame buffer while holding `s_fb_lock`. While demo mode is on, frames are
dropped here instead, and counted in STATUS `dropped`.

The frame buffer is an array of 4-byte pixels, `uint8_t s_fb[4][1024][4]`,
grouped by output. The row stride is 1024 pixels (`BOARD_MAX_LEDS_PER_STRIP`)
whatever the configured length, so changing the LEDs per output never moves
an output's base address.

```
 byte offset     contents
 ─────────────   ───────────────────────────────────
 0x0000          output 0, LED 0     R G B W
 0x0004          output 0, LED 1     R G B W
 ...
 0x0FFC          output 0, LED 1023  R G B W
 0x1000          output 1, LED 0
 ...
 0x2000          output 2, LED 0
 0x3000          output 3, LED 0
 0x3FFC          output 3, LED 1023  (end: 16384 bytes)

 address of (output s, LED i) = (s × 1024 + i) × 4
 channel offset               = R 0, G 1, B 2, W 3
```

Wire pixel `j` of a frame, with `N` LEDs per output configured:

```
 s = j / N        output
 i = j % N        LED on that output
 s_fb[s × 1024 + i] = pixels[4j .. 4j+3]
```

- Pixels `0 … N-1` go to output 0, `N … 2N-1` to output 1, and so on.
- LEDs `N … 1023` of each row are not sent to the strips.
- A frame with `P < 4N` pixels updates only the first `P`. The other pixels
  keep their last value.
- A frame with more than `4N` pixels never gets here: the command core drops
  it (step 6).
- Changing the LED type or count clears the whole buffer.

Values are stored as received. Brightness is applied later, when the frame is
encoded.

## 4. The render copy (`s_out`)

The render task wakes when a frame arrives, a setting changes, a demo frame is
due, or 1 s has passed with nothing new. It then fills `s_out`, which has the
same layout as `s_fb`:

- **Controller mode:** it copies the whole of `s_fb` into `s_out` under the
  lock (16 KiB `memcpy`). The lock is held only for the copy, so the encoder
  never blocks `leds_publish`.
- **Demo mode:** `effects_render` writes the effect straight into `s_out`, and
  `s_fb` is left untouched. When demo mode ends, the controller's last frame
  is still there.

## 5. The DMA buffer

`encode` turns `s_out` into the bit stream for all four outputs at once. The
LCD_CAM peripheral clocks out one byte every 312.5 ns (3.2 MHz). Bit `n` of
each byte drives data line `n`:

| Byte bit | LCD data line | GPIO | Output |
|---|---|---|---|
| 0 | D0 | 9 | 0 |
| 1 | D1 | 10 | 1 |
| 2 | D2 | 11 | 2 |
| 3 | D3 | 12 | 3 |
| 4–7 | D4–D7 | – | unused, always 0 |

### One WS281x bit = 4 bytes

Each WS281x bit lasts 1.25 µs, i.e. 4 bus cycles, so it takes 4 bytes:

```
 slot     0      1      2      3
        ┌──────┬──────┬──────┬──────┐
        │ 0x0F │ mask │ 0x00 │ 0x00 │      mask bit s = data bit for output s
        └──────┴──────┴──────┴──────┘

 output s, data bit 0:   ‾‾‾‾|____|____|____     312 ns high, 938 ns low
 output s, data bit 1:   ‾‾‾‾|‾‾‾‾|____|____     625 ns high, 625 ns low
```

Slot 0 is always high on all four lines and slots 2–3 are always low. These
three bytes are the *template*: they are written once, when a buffer is first
used with a given frame length (`write_template`). After that, `encode` only
rewrites slot 1 of every bit, a quarter of the buffer.

### Bit order

All four outputs send in parallel, so LED `i` of every output goes out at the
same time. On each LED the channels are sent in the chip's order, G, R, B
(then W on RGBW), each MSB first:

```
 bpp = 3 (RGB) or 4 (RGBW)
 wire channel c:  0 = G, 1 = R, 2 = B, 3 = W

 bit index  k = (i × bpp + c) × 8 + (7 − b)       b = bit within the byte, 7 = MSB
 byte       slot 1 of bit k is at offset 4k + 1

 mask bit s = bit b of  (s_out[s × 1024 + i][channel] × (brightness + 1)) >> 8
```

For RGB, LED 0 uses bytes 0–95: G7…G0 at 1, 5, …, 29, then R7…R0 at 33…61,
then B7…B0 at 65…93. LED 1 starts at byte 96.

### The whole buffer

```
 0                                      4 · bits                 len
 ├──────────── bit stream ────────────────┼──── latch ─────┼─pad─┤
 │ [0F m 00 00][0F m 00 00] …              │ 960 × 0x00     │ 0s  │
 └────────────────────────────────────────┴────────────────┴─────┘

 bits = N × 24 (RGB) or N × 32 (RGBW)
 len  = align64(4 × bits + 960)
```

- **Latch.** 960 zero bytes = 300 µs low on every line, so the strips latch
  the frame. This is more than the WS2812B's 280 µs and the SK6812's 80 µs.
- **Padding.** The transfer is rounded up to 64 bytes for the GDMA burst size.
  The padding is zeros as well.
- **Template changes.** A buffer remembers the bit count its template was
  written for (`s_buf_layout`). When the LED type or count changes, it is
  cleared and re-templated before its next use.

| Configuration | Bits per output | Bit stream | Transfer `len` | Time on the wire |
|---|---|---|---|---|
| RGB × 1024 (maximum) | 24576 | 98304 B | 99264 B | 30.72 ms + 0.3 ms |
| RGBW × 768 (maximum) | 24576 | 98304 B | 99264 B | 30.72 ms + 0.3 ms |
| RGB × 300 | 7200 | 28800 B | 29760 B | 9.0 ms + 0.3 ms |
| RGBW × 144 | 4608 | 18432 B | 19392 B | 5.76 ms + 0.3 ms |

The buffer is allocated for the maximum, `BUF_MAX` = 99264 bytes. The two
maximum layouts take the same number of bits; a static assertion in
`main/leds.c` checks this.

### Buffers and transfers

```
          s_dma_free (counting semaphore, NBUF)
 render ──take──► encode into s_bufs[k] ──tx_color──► GDMA queue ──done ISR──give──┐
   ▲                                                                            │
   └────────────────────────────────────────────────────────────────────────────┘
                        k = 0, 1, 0, 1 … (transfers complete in order)
```

- **Two buffers in PSRAM (default).** Frame `n+1` is encoded while frame `n`
  is on the wire. The cost: flash writes (NVS saves) briefly stall PSRAM, and
  a transfer running at that moment can glitch.
- **One buffer in internal RAM** (`CONFIG_FW_LED_DMA_INTERNAL`). There is no
  flash-write glitch, but encoding waits for the previous transfer, and it
  costs 97 KiB of internal heap. About 28 fps at full length instead of 32.
- **Output disabled (SET_OUTPUT off).** The render task encodes with scale 0
  (all black), waits until every queued transfer has finished, then releases
  OE (GPIO 13 high). OE is enabled again before the next frame with output on.
- **Transfer errors.** If a transfer cannot be queued, the buffer is given
  back and `refresh_errors` in `/api/status` goes up.

Every queued transfer counts as one refresh (`leds.refreshes` in
`/api/status`, STATUS `frames`), whatever drove it.
