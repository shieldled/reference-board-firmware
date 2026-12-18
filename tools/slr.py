#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Reference reader/writer for .slr (ShieldLED recording) files; see docs/slr-format.md.

Standard library only. The pure-Python LZ4 block decoder is slow; it is for checking
files, not for playing them.

usage:
  slr.py info <file>                       one JSON object
  slr.py verify <file>                     exit 0 complete/clean, 2 truncated, 1 unreadable
  slr.py extract <file> <out.raw>          all decoded frames, concatenated
  slr.py synth <out.slr> --strips 4 --leds 300 [--rgbw] --frames 100 --fps 30
"""
import argparse
import json
import math
import os
import secrets
import struct
import sys
import zlib

HEADER_MAGIC = b"SLR\x1a"
REC_MAGIC = b"SREC"
HEADER_SIZE = 32
REC_HEADER_SIZE = 28
TYPE_FRAME, TYPE_END, TYPE_PAD = 1, 2, 3
T_LIMIT = 1 << 62
MAX_UNKNOWN = 65536
MAX_PIXELS = 255 * 65535


def lz4_bound(n):
    return n + n // 255 + 16


def lz4_decompress(block, expected):
    """LZ4 block decoder with the spec's strictness: no offset 0, no output past
    `expected`, and the end-of-block rules."""
    out = bytearray()
    ip = 0
    n = len(block)
    last_match = None  # (start, end) of the last match in the output
    while True:
        if ip >= n:
            raise ValueError("block ends on a match")
        token = block[ip]
        ip += 1
        lit = token >> 4
        if lit == 15:
            while True:
                if ip >= n:
                    raise ValueError("truncated literal length")
                s = block[ip]
                ip += 1
                lit += s
                if s != 255:
                    break
        if lit > n - ip:
            raise ValueError("literals past the input")
        out += block[ip:ip + lit]
        ip += lit
        if len(out) > expected:
            raise ValueError("output past the expected size")
        if ip == n:
            break
        if n - ip < 2:
            raise ValueError("truncated offset")
        offset = block[ip] | (block[ip + 1] << 8)
        ip += 2
        if offset == 0:
            raise ValueError("match offset 0")
        if offset > len(out):
            raise ValueError("match offset past the output")
        mlen = token & 15
        if mlen == 15:
            while True:
                if ip >= n:
                    raise ValueError("truncated match length")
                s = block[ip]
                ip += 1
                mlen += s
                if s != 255:
                    break
        mlen += 4
        if len(out) + mlen > expected:
            raise ValueError("output past the expected size")
        start = len(out)
        for _ in range(mlen):
            out.append(out[-offset])
        last_match = (start, len(out))
    if len(out) != expected:
        raise ValueError("output size differs from the expected one")
    if last_match is not None:
        if last_match[1] > expected - 5:
            raise ValueError("last 5 bytes are not literals")
        if last_match[0] > expected - 12:
            raise ValueError("last match starts less than 12 bytes before the end")
    return bytes(out)


def lz4_literal_block(data):
    """A valid LZ4 block of one literal-only sequence. Larger than raw: for tests."""
    n = len(data)
    if n < 15:
        head = bytes([n << 4])
    else:
        head = bytes([0xF0]) + b"\xff" * ((n - 15) // 255) + bytes([(n - 15) % 255])
    return head + bytes(data)


def encode_header(strips, rgbw, leds, created_us=0, file_id=0, header_size=HEADER_SIZE):
    body = struct.pack("<4sBBBBHHqII", HEADER_MAGIC, 1, header_size, strips, 1 if rgbw else 0,
                       leds, 0, created_us, file_id, 0)
    return body + struct.pack("<I", zlib.crc32(body)) + b"\x00" * (header_size - HEADER_SIZE)


def encode_record(type, codec, t_us, num_pixels, payload, file_id):
    """One record with a correct CRC and no validation."""
    payload_size = len(payload)
    head = struct.pack("<4sBBHQII", REC_MAGIC, type, codec, 0, t_us, num_pixels, payload_size)
    crc = zlib.crc32(payload, zlib.crc32(head, zlib.crc32(struct.pack("<I", file_id))))
    return head + struct.pack("<I", crc) + bytes(payload)


def write_file(path, strips, rgbw, leds, frames, end=True, lz4_literal=False,
               created_us=0, end_t_us=None, file_id=None):
    """frames: list of (t_us, pixel_bytes). Validates nothing."""
    if file_id is None:
        file_id = secrets.randbits(32)
    with open(path, "wb") as f:
        f.write(encode_header(strips, rgbw, leds, created_us, file_id))
        last_t = 0
        for t_us, px in frames:
            if lz4_literal:
                rec = encode_record(TYPE_FRAME, 1, t_us, len(px) // 4, lz4_literal_block(px), file_id)
            else:
                rec = encode_record(TYPE_FRAME, 0, t_us, len(px) // 4, px, file_id)
            f.write(rec)
            last_t = t_us
        if end:
            f.write(encode_record(TYPE_END, 0, last_t if end_t_us is None else end_t_us, 0, b"", file_id))


def read_header(path):
    """The header as a dict; ValueError (message starting with the SLR_E_* name) if unreadable."""
    with open(path, "rb") as f:
        b = f.read(HEADER_SIZE)
    if len(b) < HEADER_SIZE:
        raise ValueError("SLR_E_SHORT: file shorter than the 32-byte header")
    if b[:4] != HEADER_MAGIC:
        raise ValueError("SLR_E_MAGIC: bad file magic")
    if b[4] != 1 or b[5] < HEADER_SIZE:
        raise ValueError("SLR_E_VERSION: unsupported version or header_size")
    if struct.unpack_from("<I", b, 28)[0] != zlib.crc32(b[:28]):
        raise ValueError("SLR_E_CRC: header CRC mismatch")
    strips, led_type, leds = b[6], b[7], struct.unpack_from("<H", b, 8)[0]
    if strips == 0 or leds == 0 or led_type > 1:
        raise ValueError("SLR_E_RANGE: strips, leds or led_type out of range")
    return {"version": b[4], "header_size": b[5], "strips": strips, "rgbw": led_type == 1,
            "leds": leds, "flags": struct.unpack_from("<H", b, 10)[0],
            "created_us": struct.unpack_from("<q", b, 12)[0],
            "file_id": struct.unpack_from("<I", b, 20)[0]}


def iter_records(path):
    """Yields (offset, type, t_us, num_pixels, pixel_bytes) per accepted record
    (pixel_bytes None for END and unknown types), keeping nothing; returns
    (end, bad_offset, err) through StopIteration.value. ValueError if the header is unreadable."""
    h = read_header(path)
    max_px = h["strips"] * h["leds"]
    fid = struct.pack("<I", h["file_id"])
    with open(path, "rb") as f:
        size = os.fstat(f.fileno()).st_size
        off = h["header_size"]
        if size < off:
            return ("truncated", off, "SLR_E_SHORT")
        f.seek(off)
        prev_t = None
        while True:
            rec = f.read(REC_HEADER_SIZE)
            if not rec:
                return ("clean", None, None)
            if len(rec) < REC_HEADER_SIZE:
                return ("truncated", off, "SLR_E_SHORT")
            if rec[:4] != REC_MAGIC:
                return ("truncated", off, "SLR_E_MAGIC")
            typ, codec = rec[4], rec[5]
            t_us, npx, psize, crc = struct.unpack_from("<QIII", rec, 8)
            bad = False
            if typ == TYPE_FRAME:
                if codec > 1 or npx == 0 or npx > max_px:
                    bad = True
                elif codec == 0 and psize != npx * 4:
                    bad = True
                elif codec == 1 and not 1 <= psize <= lz4_bound(npx * 4):
                    bad = True
            elif typ == TYPE_END:
                bad = codec != 0 or npx != 0 or psize != 0
            elif psize > MAX_UNKNOWN:
                bad = True
            if t_us >= T_LIMIT:
                bad = True
            if prev_t is not None and t_us < prev_t:
                bad = True
            if bad:
                return ("truncated", off, "SLR_E_RANGE")
            payload = f.read(psize)
            if len(payload) < psize:
                return ("truncated", off, "SLR_E_SHORT")
            if zlib.crc32(payload, zlib.crc32(rec[:24], zlib.crc32(fid))) != crc:
                return ("truncated", off, "SLR_E_CRC")
            pixels = None
            if typ == TYPE_FRAME:
                if codec == 0:
                    pixels = payload
                else:
                    try:
                        pixels = lz4_decompress(payload, npx * 4)
                    except ValueError:
                        return ("truncated", off, "SLR_E_DECODE")
            prev_t = t_us
            yield (off, typ, t_us, npx, pixels)
            if typ == TYPE_END:
                return ("complete", None, None)
            off += REC_HEADER_SIZE + psize


def read_file(path):
    header = read_header(path)
    frames = []
    skipped = 0
    gen = iter_records(path)
    while True:
        try:
            off, typ, t_us, npx, px = next(gen)
        except StopIteration as stop:
            end, bad_offset, err = stop.value
            break
        if typ == TYPE_FRAME:
            frames.append((off, t_us, npx, px))
        elif typ != TYPE_END:
            skipped += 1
    return {"header": header, "frames": frames, "end": end, "bad_offset": bad_offset,
            "err": err, "skipped": skipped}


def cmd_info(args):
    header = read_header(args.file)
    frames = skipped = 0
    first_t = last_t = None
    gen = iter_records(args.file)
    while True:
        try:
            off, typ, t_us, npx, px = next(gen)
        except StopIteration as stop:
            end, bad_offset, err = stop.value
            break
        if first_t is None:
            first_t = t_us
        if typ == TYPE_FRAME:
            frames += 1
            last_t = t_us
        elif typ == TYPE_END:
            last_t = t_us
        else:
            skipped += 1
    duration = 0.0 if frames == 0 else (last_t - first_t) / 1e6
    print(json.dumps({"strips": header["strips"], "rgbw": header["rgbw"], "leds": header["leds"],
                      "created_us": header["created_us"], "frames": frames, "skipped": skipped,
                      "duration_s": duration, "end": end, "bad_offset": bad_offset, "err": err}))
    return 0


def cmd_verify(args):
    gen = iter_records(args.file)
    while True:
        try:
            next(gen)
        except StopIteration as stop:
            end, bad_offset, err = stop.value
            break
    if end == "truncated":
        print(f"truncated at offset {bad_offset}: {err}", file=sys.stderr)
        return 2
    return 0


def cmd_extract(args):
    if os.path.exists(args.out) and os.path.samefile(args.file, args.out):
        raise ValueError("the output is the input file")
    read_header(args.file)
    gen = iter_records(args.file)
    with open(args.out, "wb") as out:
        while True:
            try:
                off, typ, t_us, npx, px = next(gen)
            except StopIteration:
                break
            if typ == TYPE_FRAME:
                out.write(px)
    return 0


def _pos_float(s):
    v = float(s)
    if not math.isfinite(v) or v <= 0:
        raise argparse.ArgumentTypeError("must be a finite number > 0")
    return v


def _int_range(lo, hi):
    def conv(s):
        v = int(s)
        if not lo <= v <= hi:
            raise argparse.ArgumentTypeError(f"must be {lo}-{hi}")
        return v
    return conv


def cmd_synth(args, parser):
    end_f = args.frames * 1e6 / args.fps
    if not math.isfinite(end_f) or end_f >= T_LIMIT:
        parser.error("frames / fps is too long: the END time would reach 2^62 microseconds")
    end_t = round(end_f)
    if end_t >= T_LIMIT:
        parser.error("frames / fps is too long: the END time would reach 2^62 microseconds")
    npx = args.strips * args.leds

    def frames():
        for k in range(args.frames):
            px = bytearray(npx * 4)
            for i in range(npx):
                px[4 * i] = (i + k * 3) & 255
                px[4 * i + 1] = (i // 2 + k * 5) & 255
                px[4 * i + 2] = (k * 7) & 255
            yield (round(k * 1e6 / args.fps), bytes(px))

    write_file(args.out, args.strips, args.rgbw, args.leds, frames(), end_t_us=end_t)
    return 0


def main(argv=None):
    p = argparse.ArgumentParser(description=".slr reference reader/writer")
    sub = p.add_subparsers(dest="cmd", required=True)
    for name in ("info", "verify"):
        s = sub.add_parser(name)
        s.add_argument("file")
    s = sub.add_parser("extract")
    s.add_argument("file")
    s.add_argument("out")
    s = sub.add_parser("synth")
    s.add_argument("out")
    s.add_argument("--strips", type=_int_range(1, 255), required=True)
    s.add_argument("--leds", type=_int_range(1, 65535), required=True)
    s.add_argument("--rgbw", action="store_true")
    s.add_argument("--frames", type=_int_range(1, 1 << 62), required=True)
    s.add_argument("--fps", type=_pos_float, required=True)
    args = p.parse_args(argv)
    try:
        if args.cmd == "info":
            return cmd_info(args)
        if args.cmd == "verify":
            return cmd_verify(args)
        if args.cmd == "extract":
            return cmd_extract(args)
        return cmd_synth(args, p)
    except (ValueError, OSError) as e:
        print(f"slr.py: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
