# SLR recordings

The `.slr` (ShieldLED recording) format holds the pixel stream the controller
sent to the LEDs, so the device can record it to its SD card and play it back
later. It is not `.slrc` (ShieldLED Rendering Container): that format bundles a
media project, is valid only once finalized, and targets a PC-class player.

A device appends to an `.slr` file one frame at a time, and the file stays
readable up to the last intact frame after a power cut. The codec is the C
component `components/slr/` (portable, also built on the host); the reference
tool is `tools/slr.py`; `make host-test` checks both against each other.

Little-endian throughout. CRC-32 is CRC-32/ISO-HDLC, the zlib one
(`zlib.crc32` in Python); its check value is `crc32("123456789") = 0xCBF43926`.

A file is one file header, then records, back to back. Writers only add
records at the end (a writer may rewrite the partial last sector it already
wrote, as FatFs does on every append), so a file cut anywhere is a valid file
up to its last record that is intact on the medium. A file under 32 bytes (for
example what a power cut in a recording's first second leaves) has no readable
header: tools report it as unreadable, players refuse it.

## 1. File header, 32 bytes

```
 offset  size  field
      0     4  magic        53 4C 52 1A   ("SLR", 0x1A)
      4     1  version      1
      5     1  header_size  32 when written; readers refuse < 32 and start the first
                            record at this offset (bytes 32 .. header_size-1 are
                            ignored and not covered by the CRC)
      6     1  strips       outputs, 1-255 (this board: 4)
      7     1  led_type     0 = RGB (WS2812B), 1 = RGBW (SK6812); other values: refuse
      8     2  leds         LEDs per strip when recorded, 1-65535
     10     2  flags        0 in v1; readers ignore it
     12     8  created_us   int64, Unix time in microseconds; 0 = unknown
     20     4  file_id      uint32, random per file (writers: a fresh random value;
                            tests may fix it); seeds every record CRC
     24     4  reserved     0
     28     4  crc          CRC-32 of bytes 0-27
```

Short files: under 32 bytes the header is unreadable (`SLR_E_SHORT`); from 32
bytes up to `header_size - 1` the file is `truncated` with 0 frames,
`bad_offset = header_size`, `SLR_E_SHORT`; exactly `header_size` bytes is
`clean` with 0 frames.

A header decodes from its first 32 bytes, checked in this order: fewer than 32
bytes: short; magic; `version != 1` or `header_size < 32`: version; CRC;
`strips == 0`, `leds == 0` or `led_type > 1`: range. `flags`, `created_us` and
the reserved bytes are not checked.

## 2. Record, 28-byte header then payload

```
 offset  size  field
      0     4  magic         53 52 45 43   ("SREC")
      4     1  type          1 = FRAME, 2 = END, 3 = PAD; any other value: skip the record
      5     1  codec         FRAME: 0 = raw, 1 = LZ4 block; any other value: stop
                             (range); END: 0
      6     2  reserved      0
      8     8  t_us          uint64, microseconds, below 2^62; never decreasing. Writers write 0 in
                             the first record. Playback time is t_us minus the
                             first record's t_us, whatever that is
     16     4  num_pixels    FRAME: 1 .. strips × leds; END: 0
     20     4  payload_size  FRAME raw: num_pixels × 4
                             FRAME LZ4: 1 .. LZ4_COMPRESSBOUND(num_pixels × 4),
                             where LZ4_COMPRESSBOUND(n) = n + n // 255 + 16
                             END: 0
     24     4  crc           CRC-32 of the file's file_id (4 bytes, little-endian, as in
                             the header), then record header bytes 0-23, then the
                             payload. So a record copied from another file (stale
                             data in reused clusters) fails its CRC
```

## 3. Record types and codecs

- FRAME payload decodes to exactly `num_pixels × 4` bytes, 4 per pixel R, G, B,
  W, strip-major exactly as `leds_publish` takes them. A FRAME with fewer
  pixels than `strips × leds` updates only the first `num_pixels`; the others
  keep their value. **Every pixel is 0 at the start of playback and again at
  the start of each loop pass.** LZ4 is the raw block format
  (`LZ4_decompress_safe`), no LZ4 frame header, with LZ4's end-of-block rules
  enforced by every reader: the block ends with a literals-only sequence, the
  last 5 bytes of output are literals, and the last match starts at least 12
  bytes before the end of the output. A match with offset 0 is invalid too
  (the vendored `LZ4_decompress_safe` accepts it and writes zeros, other LZ4
  decoders refuse it; the codec checks it itself so every reader agrees). A
  writer stores LZ4 only when it is strictly smaller than raw; readers accept
  any LZ4 `payload_size` within the bound.
- END is written on a clean stop. Its `t_us` is the stop time, raised to the
  previous record's `t_us` when lower (so equal to the last FRAME's when the
  stop time is unknown, and 0 in a file with no record before it), so a player
  knows how long the last frame was shown. After END a reader stops, whatever
  follows.
- PAD (type 3) aligns what follows: `codec`, `num_pixels` 0, payload
  `payload_size` zero bytes (0..65536), `t_us` equal to the previous record's.
  Readers treat it exactly like an unknown type (skip it, check its CRC, count
  it in `skipped`); writers may add it anywhere.
- Unknown record types are skipped by `payload_size`. Their `payload_size`
  must not exceed 65536, whatever the layout (range otherwise), so later
  versions can add metadata records old readers skip. Every reader checks
  their CRC (a device reads the payload in chunks: start with
  `slr_record_crc_start`, which is the file_id little-endian then header bytes
  0-23, then `slr_crc32` over each chunk) and applies the `t_us` order rule to
  them. A file may start with unknown records before its first FRAME; a player
  may refuse a file whose first FRAME is not among its first 64 records.
- `t_us` must be below 2^62 in every record, the first included (range
  otherwise), so a player's time arithmetic cannot overflow.

Per-field reader rules for every record: `t_us` must not be lower than the
previous record's, whatever the types (END and unknown types included); the
first record is exempt from the order rule only (the 2^62 bound still
applies); the reserved bytes 6-7 are ignored. END must have `codec`,
`num_pixels` and `payload_size` all 0. For an unknown type `codec` and
`num_pixels` are ignored. A FRAME needs `num_pixels >= 1`.

## 4. End of data

Check order for one record, first failure wins: fewer than 28 bytes left
(short); magic; `type`/`codec`/`num_pixels`/`payload_size`/`t_us` bounds and
order (range); payload past the end of the file (short); CRC; LZ4 decode.

A reader stops at the first of: end of file exactly at a record boundary
(`clean`, no END), an END record (`complete`), or anything that does not
parse: fewer than 28 bytes left, bad magic, bad CRC, a payload running past
the end of the file, a size out of the bounds above, `t_us` lower than the
previous record's, LZ4 output not exactly `num_pixels × 4` bytes (`truncated`,
with the byte offset of the bad record). Everything before that point is
valid. A `truncated` file is not an error for a player; it is what a power cut
leaves. The error each cause gives:

| Cause | Error |
|---|---|
| fewer than 28 bytes left, or a payload running past the end of the file | `SLR_E_SHORT` |
| bad record magic | `SLR_E_MAGIC` |
| bad CRC | `SLR_E_CRC` |
| a size, codec or the unknown-type cap out of bounds, END fields not 0, `t_us` >= 2^62 or lower than the previous record's | `SLR_E_RANGE` |
| an invalid LZ4 block, or LZ4 output not exactly `num_pixels × 4` bytes | `SLR_E_DECODE` |

## 5. Sizes

- Record overhead: 28 bytes.
- A full RGB frame (4 outputs × 1024 LEDs) raw is 16384 bytes of payload, so
  16412 bytes with its record header.
- FAT32 caps a file at 4 GiB - 1.

## 6. Golden file

Raw codec only, so it does not depend on the LZ4 compressor. 128 bytes: header
with strips 4, RGB, leds 2, created 0, file_id 0x11223344; FRAME t=0, 1 pixel
`01 02 03 00`; FRAME t=40000, 2 pixels `ff 00 00 00 00 00 ff 10`; END t=40000.
Record CRC = `zlib.crc32(file_id_le + rec[0:24] + payload)`.

```
0000: 53 4c 52 1a 01 20 04 00 02 00 00 00 00 00 00 00
0010: 00 00 00 00 44 33 22 11 00 00 00 00 d0 f0 41 5c
0020: 53 52 45 43 01 00 00 00 00 00 00 00 00 00 00 00
0030: 01 00 00 00 04 00 00 00 db ac 94 47 01 02 03 00
0040: 53 52 45 43 01 00 00 00 40 9c 00 00 00 00 00 00
0050: 02 00 00 00 08 00 00 00 1b 03 82 88 ff 00 00 00
0060: 00 00 ff 10 53 52 45 43 02 00 00 00 40 9c 00 00
0070: 00 00 00 00 00 00 00 00 00 00 00 00 19 65 cd 90
```
