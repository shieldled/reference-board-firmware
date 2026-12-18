#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for the .slr codec (components/slr) and the reference tool (tools/slr.py).

The C side is built with tools/slr_check.c under ASan/UBSan; both readers must agree on
every file. usage: make host-test
"""
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import slr  # noqa: E402

FID = 0x11223344
GOLDEN = bytes.fromhex("""
    53 4c 52 1a 01 20 04 00 02 00 00 00 00 00 00 00
    00 00 00 00 44 33 22 11 00 00 00 00 d0 f0 41 5c
    53 52 45 43 01 00 00 00 00 00 00 00 00 00 00 00
    01 00 00 00 04 00 00 00 db ac 94 47 01 02 03 00
    53 52 45 43 01 00 00 00 40 9c 00 00 00 00 00 00
    02 00 00 00 08 00 00 00 1b 03 82 88 ff 00 00 00
    00 00 ff 10 53 52 45 43 02 00 00 00 40 9c 00 00
    00 00 00 00 00 00 00 00 00 00 00 00 19 65 cd 90
""")
G_HDR, G_F1, G_F2, G_END = GOLDEN[:32], GOLDEN[32:64], GOLDEN[64:100], GOLDEN[100:]
P2 = bytes([0xFF, 0, 0, 0, 0, 0, 0xFF, 0x10])


def rec(type, codec, t_us, npx, payload, fid=FID):
    return slr.encode_record(type, codec, t_us, npx, payload, fid)


def px_crc(frames):
    c = 0
    for f in frames:
        c = zlib.crc32(f[3], c)
    return c


class SlrTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp()
        cls.exe = os.path.join(cls.dir, "slr_check")
        cmd = ["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-DLZ4_FAST_DEC_LOOP=0",
               "-I", "components/slr/include", "-I", "components/shieldnet/libshieldnet/vendor",
               "components/slr/slr_format.c", "components/shieldnet/libshieldnet/vendor/lz4.c",
               "tools/slr_check.c", "-o", cls.exe]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("harness build failed:\n" + r.stderr)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    # ---- helpers ----

    def run_c(self, *args):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
        return subprocess.run([self.exe, *map(str, args)], cwd=ROOT, capture_output=True, text=True, env=env)

    def path(self, name):
        return os.path.join(self.dir, name)

    def put(self, name, data):
        p = self.path(name)
        with open(p, "wb") as f:
            f.write(data)
        return p

    def c_read(self, path):
        r = self.run_c("read", path)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return dict(kv.split("=") for kv in r.stdout.split())

    def c_header_error(self, path):
        r = self.run_c("read", path)
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertTrue(r.stdout.startswith("header="), r.stdout)
        return r.stdout.strip().split("=")[1]

    def check(self, name, data, frames, end, err=None, bad=None, skipped=0):
        """Both readers on the same bytes must give the same verdict."""
        p = self.put(name, data)
        py = slr.read_file(p)
        c = self.c_read(p)
        self.assertEqual(len(py["frames"]), frames)
        self.assertEqual(py["end"], end)
        self.assertEqual(py["err"], err)
        self.assertEqual(py["skipped"], skipped)
        self.assertEqual(int(c["frames"]), frames)
        self.assertEqual(c["end"], end)
        self.assertEqual(c["err"], err or "-")
        self.assertEqual(int(c["skipped"]), skipped)
        pb = py["bad_offset"]
        self.assertEqual(c["bad_offset"], "-" if pb is None else str(pb))
        if bad is not None:
            self.assertEqual(pb, bad)
        self.assertEqual(int(c["crc"], 16), px_crc(py["frames"]))
        return py, c

    def both_header_error(self, name, data, expect):
        p = self.put(name, data)
        with self.assertRaises(ValueError) as cm:
            slr.read_file(p)
        self.assertTrue(str(cm.exception).startswith(expect), str(cm.exception))
        self.assertEqual(self.c_header_error(p), expect)

    def slr_py(self, *args):
        return subprocess.run([sys.executable, "-B", "tools/slr.py", *map(str, args)], cwd=ROOT,
                              capture_output=True, text=True)

    def header(self, strips=4, rgbw=False, leds=2, header_size=32):
        return slr.encode_header(strips, rgbw, leds, 0, FID, header_size)

    def with_frame(self, *records, hdr=None):
        return (hdr or G_HDR) + b"".join(records)

    # ---- tests ----

    def test_c_selftest(self):
        r = self.run_c("selftest")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("selftest ok", r.stdout)

    def test_python_golden(self):
        p = self.path("golden.slr")
        slr.write_file(p, 4, False, 2, [(0, bytes([1, 2, 3, 0])), (40000, P2)], file_id=FID)
        with open(p, "rb") as f:
            self.assertEqual(f.read(), GOLDEN)
        self.assertEqual(len(GOLDEN), 128)
        r = slr.read_file(p)
        self.assertEqual(len(r["frames"]), 2)
        self.assertEqual(r["end"], "complete")

    def test_c_writes_python_reads(self):
        p = self.path("cw.slr")
        self.assertEqual(self.run_c("write", p, 4, 1024, 0, 20, 1).returncode, 0)
        py = slr.read_file(p)
        self.assertEqual(len(py["frames"]), 20)
        self.assertEqual(py["end"], "complete")
        with open(p, "rb") as f:
            data = f.read()
        self.assertTrue(any(data[fr[0] + 5] == 1 for fr in py["frames"]))
        c = self.c_read(p)
        self.assertGreater(int(c["lz4"]), 0)
        self.assertEqual(int(c["crc"], 16), px_crc(py["frames"]))

    def test_python_writes_c_reads(self):
        p = self.path("pw.slr")
        frames = [(k * 1000, bytes((k * 31 + i) & 255 for i in range(4 * 4 * 8))) for k in range(5)]
        slr.write_file(p, 4, False, 8, frames, lz4_literal=True)
        c = self.c_read(p)
        self.assertEqual((c["frames"], c["end"], c["lz4"]), ("5", "complete", "5"))
        py = slr.read_file(p)
        self.assertEqual(int(c["crc"], 16), px_crc(py["frames"]))
        self.assertEqual(int(c["crc"], 16), zlib.crc32(b"".join(f[1] for f in frames)))

    def test_truncated_tail(self):
        p = self.path("tt.slr")
        self.assertEqual(self.run_c("write", p, 4, 64, 0, 20, 1).returncode, 0)
        with open(p, "rb") as f:
            data = f.read()
        off = slr.read_file(p)["frames"][10][0]
        self.check("tt_cut.slr", data[:off + 40], 10, "truncated", "SLR_E_SHORT", off)

    def test_bad_crc(self):
        p = self.path("bc.slr")
        self.assertEqual(self.run_c("write", p, 4, 64, 0, 5, 0).returncode, 0)
        with open(p, "rb") as f:
            data = bytearray(f.read())
        off = slr.read_file(p)["frames"][2][0]
        data[off + 28 + 3] ^= 0x55
        self.check("bc_bad.slr", bytes(data), 2, "truncated", "SLR_E_CRC", off)

    def test_oversized_frame_refused(self):
        data = self.with_frame(G_F1, rec(1, 0, 40000, 9, bytes(36)))
        self.check("over.slr", data, 1, "truncated", "SLR_E_RANGE", 64)

    def test_lz4_wrong_size_refused(self):
        block = slr.lz4_literal_block(bytes([1, 2, 3, 4]))
        data = self.with_frame(G_F1, rec(1, 1, 40000, 2, block))
        self.check("lz4short.slr", data, 1, "truncated", "SLR_E_DECODE", 64)

    def test_lz4_end_rules(self):
        block = bytes([0x40, 1, 2, 3, 4, 4, 0])
        data = self.with_frame(rec(1, 1, 0, 2, block))
        self.check("lz4end.slr", data, 0, "truncated", "SLR_E_DECODE", 32)

    def test_lz4_last_match_rule(self):
        block = bytes([0x10, 0x09, 0x01, 0x00, 0x70, 1, 2, 3, 4, 5, 6, 7])
        data = self.with_frame(rec(1, 1, 0, 3, block))
        self.check("lz4last.slr", data, 0, "truncated", "SLR_E_DECODE", 32)

    def test_lz4_match_at_end(self):
        hdr = self.header(strips=4, leds=8)
        head = bytes([0xEE]) + bytes(range(1, 15)) + b"\x08\x00"
        for name, npx, block in (("mend8.slr", 8, head + b"\x00"),
                                 ("mend9.slr", 9, head + bytes([0x40, 0xAA, 0xBB, 0xCC, 0xDD]))):
            with self.subTest(name):
                self.check(name, self.with_frame(rec(1, 1, 0, npx, block), hdr=hdr), 0, "truncated",
                           "SLR_E_DECODE", 32)

    def test_unknown_codec_refused(self):
        data = self.with_frame(rec(1, 2, 0, 1, bytes(4)))
        self.check("codec2.slr", data, 0, "truncated", "SLR_E_RANGE", 32)

    def test_unknown_type_skipped(self):
        r7 = rec(7, 0, 0, 0, bytes(range(10)))
        data = self.with_frame(G_F1, r7, G_F2, G_END)
        self.check("unk.slr", data, 2, "complete", skipped=1)
        bad = bytearray(data)
        bad[64 + 28 + 2] ^= 1
        self.check("unk_bad.slr", bytes(bad), 1, "truncated", "SLR_E_CRC", 64)

    def test_decreasing_time_refused(self):
        data = self.with_frame(rec(1, 0, 100, 1, bytes(4)), rec(1, 0, 50, 1, bytes(4)))
        self.check("dec.slr", data, 1, "truncated", "SLR_E_RANGE", 64)

    def test_bad_header(self):
        d = bytearray(GOLDEN)
        d[0] ^= 0xFF
        self.both_header_error("hm.slr", bytes(d), "SLR_E_MAGIC")
        d = bytearray(GOLDEN)
        d[4] = 2
        self.both_header_error("hv.slr", bytes(d), "SLR_E_VERSION")
        d = bytearray(GOLDEN)
        d[24] ^= 1
        self.both_header_error("hc.slr", bytes(d), "SLR_E_CRC")
        d = bytearray(GOLDEN)
        d[7] = 2
        d[28:32] = struct.pack("<I", zlib.crc32(bytes(d[:28])))
        self.both_header_error("hr.slr", bytes(d), "SLR_E_RANGE")

    def test_bad_record_magic(self):
        d = bytearray(GOLDEN)
        d[0x40] ^= 0xFF
        self.check("rm.slr", bytes(d), 1, "truncated", "SLR_E_MAGIC", 64)

    def test_unknown_type_oversized(self):
        data = self.with_frame(rec(7, 0, 0, 0, bytes(65537)))
        self.check("big7.slr", data, 0, "truncated", "SLR_E_RANGE", 32)

    def test_end_time_duration(self):
        p = self.path("dur.slr")
        full = bytes(4 * 2 * 4)
        slr.write_file(p, 4, False, 2, [(0, full), (500000, bytes(4))], end_t_us=1500000)
        r = slr.read_file(p)
        self.assertEqual([f[2] for f in r["frames"]], [8, 1])
        info = json.loads(self.slr_py("info", p).stdout)
        self.assertEqual(info["duration_s"], 1.5)
        p = self.path("dur0.slr")
        slr.write_file(p, 4, False, 2, [], end=False)
        info = json.loads(self.slr_py("info", p).stdout)
        self.assertEqual((info["duration_s"], info["frames"], info["end"]), (0, 0, "clean"))

    def test_payload_size_rules(self):
        bound = 8 + 8 // 255 + 16
        cases = {
            "raw_small": rec(1, 0, 0, 2, bytes(4)),
            "raw_big": rec(1, 0, 0, 2, bytes(12)),
            "lz4_zero": rec(1, 1, 0, 2, b""),
            "lz4_over": rec(1, 1, 0, 2, bytes(bound + 1)),
            "npx_zero": rec(1, 0, 0, 0, b""),
        }
        for name, r in cases.items():
            with self.subTest(name):
                self.check(name + ".slr", self.with_frame(r), 0, "truncated", "SLR_E_RANGE", 32)

    def test_lz4_offset_zero(self):
        block = bytes([0xC0]) + bytes(range(1, 13)) + b"\x00\x00" + bytes([0xC0]) + bytes(range(21, 33))
        data = self.with_frame(rec(1, 1, 0, 7, block))
        self.check("off0.slr", data, 0, "truncated", "SLR_E_DECODE", 32)

    def test_header_variants(self):
        body = G_F1 + G_F2 + G_END
        self.check("hs40.slr", self.header(header_size=40) + body, 2, "complete")
        self.both_header_error("hs31.slr", self.header(header_size=31) + body, "SLR_E_VERSION")
        self.both_header_error("hs0.slr", self.header(strips=0) + body, "SLR_E_RANGE")
        self.both_header_error("hl0.slr", self.header(leds=0) + body, "SLR_E_RANGE")

    def test_end_rules(self):
        self.check("garb.slr", GOLDEN + bytes(range(40)), 2, "complete")
        data = G_HDR + G_F1 + G_F2 + rec(2, 0, 40000, 1, b"")
        self.check("end1.slr", data, 2, "truncated", "SLR_E_RANGE", 100)
        data = G_HDR + G_F1 + G_F2 + rec(7, 0, 100, 0, bytes(4))
        self.check("t7.slr", data, 2, "truncated", "SLR_E_RANGE", 100)
        d = bytearray(GOLDEN)
        d[0x7C] ^= 1
        self.check("endcrc.slr", bytes(d), 2, "truncated", "SLR_E_CRC", 100)

    def test_rgbw_roundtrip(self):
        p = self.path("rgbw.slr")
        self.assertEqual(self.run_c("write", p, 4, 768, 1, 5, 1).returncode, 0)
        py = slr.read_file(p)
        self.assertTrue(py["header"]["rgbw"])
        self.assertEqual(len(py["frames"]), 5)
        self.assertEqual(int(self.c_read(p)["crc"], 16), px_crc(py["frames"]))

    def test_pad_records(self):
        p = self.path("pad.slr")
        self.assertEqual(self.run_c("write", p, 4, 256, 0, 40, 1, "pad", 7).returncode, 0)
        py = slr.read_file(p)
        c = self.c_read(p)
        pads = 0
        after_pad = False
        gen = slr.iter_records(p)
        while True:
            try:
                off, typ, t, npx, px = next(gen)
            except StopIteration:
                break
            if after_pad:
                self.assertEqual(off % 512, 0)
            after_pad = typ == slr.TYPE_PAD
            pads += after_pad
        self.assertGreaterEqual(pads, 1)
        self.assertEqual((len(py["frames"]), py["end"], py["skipped"]), (40, "complete", pads))
        self.assertEqual((c["frames"], c["end"], int(c["skipped"])), ("40", "complete", pads))
        self.assertEqual(int(c["crc"], 16), px_crc(py["frames"]))

    def test_file_id_binds(self):
        data = G_HDR + G_F1 + rec(1, 0, 40000, 2, P2, fid=0x11223345)
        self.check("fid.slr", data, 1, "truncated", "SLR_E_CRC", 64)

    def test_time_bound(self):
        data = self.with_frame(rec(1, 0, 2 ** 62, 1, bytes(4)))
        self.check("t62.slr", data, 0, "truncated", "SLR_E_RANGE", 32)

    def test_short_files(self):
        for name, data in (("s0.slr", b""), ("s31.slr", GOLDEN[:31])):
            p = self.put(name, data)
            with self.assertRaises(ValueError) as cm:
                slr.read_file(p)
            self.assertTrue(str(cm.exception).startswith("SLR_E_SHORT"))
            self.assertEqual(self.c_header_error(p), "SLR_E_SHORT")
            r = self.slr_py("verify", p)
            self.assertEqual(r.returncode, 1)
            self.assertNotIn("Traceback", r.stderr)
        self.check("s36.slr", self.header(header_size=40)[:36], 0, "truncated", "SLR_E_SHORT", 40)

    def test_verify_exit_codes(self):
        self.assertEqual(self.slr_py("verify", self.put("v_ok.slr", GOLDEN)).returncode, 0)
        r = self.slr_py("verify", self.put("v_cut.slr", GOLDEN[:90]))
        self.assertEqual(r.returncode, 2)
        self.assertIn("64", r.stderr)
        d = bytearray(GOLDEN)
        d[0] ^= 0xFF
        self.assertEqual(self.slr_py("verify", self.put("v_bad.slr", bytes(d))).returncode, 1)
        r = self.slr_py("info", self.path("v_ok.slr"))
        info = json.loads(r.stdout)
        self.assertEqual(set(info), {"strips", "rgbw", "leds", "created_us", "frames", "skipped",
                                     "duration_s", "end", "bad_offset", "err"})
        self.assertEqual((info["frames"], info["end"]), (2, "complete"))

    def test_extract_writes_frames(self):
        src = self.path("ex_src.slr")
        frames = [(0, bytes(range(32))), (40000, bytes(range(100, 132)))]
        slr.write_file(src, 4, False, 2, frames, file_id=FID)
        want = frames[0][1] + frames[1][1]
        out = self.path("ex_new.raw")
        r = self.slr_py("extract", src, out)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out, "rb") as f:
            self.assertEqual(f.read(), want)
        other = self.put("ex_other.raw", b"x" * 500)
        r = self.slr_py("extract", src, other)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(other, "rb") as f:
            self.assertEqual(f.read(), want)

    def test_extract_onto_itself(self):
        hard = self.path("self_hard.slr")
        soft = self.path("self_soft.slr")
        for name, make_out in (("same path", lambda p: p),
                               ("other spelling", lambda p: os.path.join(self.dir, ".", "self_src.slr")),
                               ("hard link", lambda p: (os.link(p, hard), hard)[1]),
                               ("symlink", lambda p: (os.symlink(p, soft), soft)[1])):
            with self.subTest(name):
                for q in (hard, soft):
                    if os.path.lexists(q):
                        os.remove(q)
                src = self.put("self_src.slr", GOLDEN)
                out = make_out(src)
                r = self.slr_py("extract", src, out)
                with open(src, "rb") as f:
                    self.assertEqual(f.read(), GOLDEN)
                self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
                self.assertIn("input file", r.stderr)
                self.assertNotIn("Traceback", r.stderr)

    def test_synth_golden(self):
        p = self.path("synth_golden.slr")
        with mock.patch.object(slr.secrets, "randbits", return_value=FID):
            rc = slr.main(["synth", p, "--strips", "3", "--leds", "50", "--rgbw", "--frames", "40",
                           "--fps", "29.97"])
        self.assertEqual(rc, 0)
        with open(p, "rb") as f:
            data = f.read()
        self.assertEqual(len(data), 25180)
        self.assertEqual(hashlib.sha256(data).hexdigest(),
                         "ec19c566b3fc69a1444876f9142d555b7f72b5e9799deaa829c57001bb639f2f")

    @unittest.skipUnless(sys.platform.startswith("linux"), "ru_maxrss is in KiB on Linux only")
    def test_synth_streams(self):
        def peak_kib(frames):
            code = ("import resource, sys; sys.path.insert(0, 'tools'); import slr; "
                    f"slr.main(['synth', {self.path('synth_mem.slr')!r}, '--strips', '1', '--leds', '1', "
                    f"'--frames', '{frames}', '--fps', '1000']); "
                    "print(resource.getrusage(resource.RUSAGE_SELF).ru_maxrss)")
            r = subprocess.run([sys.executable, "-B", "-c", code], cwd=ROOT, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            return int(r.stdout)
        base = peak_kib(1)
        big = peak_kib(200000)
        self.assertEqual(os.path.getsize(self.path("synth_mem.slr")), 32 + 200000 * 32 + 28)
        self.assertLess(big - base, 8 * 1024, (base, big))


if __name__ == "__main__":
    unittest.main()
