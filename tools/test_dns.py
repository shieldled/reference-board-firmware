#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for the captive DNS reply (main/dns_reply.c).

The C side is built with tools/dns_check.c under ASan/UBSan, with unsigned char as
on the ESP32-S3. usage: make host-test
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent.parent
AP = bytes([192, 168, 4, 1])  # dns_check answers every name but none.test with it
OPT = b"\x00" + struct.pack(">HHIH", 41, 4096, 0, 0)  # EDNS0 OPT record, no options
A, AAAA = 1, 28
CH, ANY_CLASS = 3, 255  # QCLASS values; the query() helper always sends IN (1)


def name(text):
    labels = text.split(".") if text else []
    return b"".join(bytes([len(x)]) + x.encode() for x in labels) + b"\x00"


def header(flags, qd, an=0, ns=0, ar=0):
    return struct.pack(">HHHHHH", 0x1234, flags, qd, an, ns, ar)


def query(*questions, flags=0x0100, extra=b"", ar=0):
    body = b"".join(name(t) + struct.pack(">HH", q, 1) for t, q in questions)
    return header(flags, len(questions), ar=ar) + body + extra


def answer(offset):
    return struct.pack(">HHHIH", 0xC000 | offset, A, 1, 300, 4) + AP


def answered(req, flags, questions_end, offsets):
    """Header, the query's questions, one answer per question offset; ns and ar 0."""
    qd = struct.unpack(">H", req[4:6])[0]
    return header(flags, qd, an=len(offsets)) + req[12:questions_end] + b"".join(answer(o) for o in offsets)


NO_REPLY = (-1, b"", [])


class DnsReplyTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp()
        cls.exe = os.path.join(cls.dir, "dns_check")
        cmd = ["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Wno-unused-parameter",
               "-Wno-sign-compare", "-Werror", "-funsigned-char",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
               "-I", "main", "main/dns_reply.c", "tools/dns_check.c", "-o", cls.exe]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("harness build failed:\n" + r.stderr)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def run_c(self, req, reply_max=None):
        """(ret, reply bytes, names looked up); fails on a sanitizer report.
        reply_max: the reply buffer size (dns_check's default: 256)."""
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
        args = [self.exe, req.hex()] + ([str(reply_max)] if reply_max is not None else [])
        r = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        ret, reply, lookups = None, b"", []
        for line in r.stdout.splitlines():
            if line.startswith("lookup ["):
                lookups.append(line[len("lookup ["):-1])
            elif line.startswith("ret "):
                ret = int(line[4:])
            elif line.startswith("reply "):
                reply = bytes.fromhex(line[6:])
        return ret, reply, lookups

    # ---- answered ----

    def test_plain_a(self):
        req = query(("example.com", A))
        self.assertEqual(self.run_c(req), (45, answered(req, 0x8100, 29, [12]), ["example.com"]))

    def test_ad_flag(self):
        req = query(("example.com", A), flags=0x0120)
        self.assertEqual(self.run_c(req), (45, answered(req, 0x8100, 29, [12]), ["example.com"]))

    def test_cd_flag(self):
        req = query(("example.com", A), flags=0x0110)
        self.assertEqual(self.run_c(req), (45, answered(req, 0x8110, 29, [12]), ["example.com"]))

    def test_aaaa(self):
        req = query(("example.com", AAAA))
        self.assertEqual(self.run_c(req), (29, answered(req, 0x8100, 29, []), []))

    def test_no_rule(self):
        req = query(("none.test", A))
        self.assertEqual(self.run_c(req), (27, answered(req, 0x8100, 27, []), ["none.test"]))

    def test_edns(self):
        req = query(("example.com", A), extra=OPT, ar=1)
        self.assertEqual(self.run_c(req), (45, answered(req, 0x8100, 29, [12]), ["example.com"]))

    def test_two_questions(self):
        # RFC 9619: more than one question is FORMERR; the reply is the header alone
        req = query(("example.com", A), ("other.test", A))
        self.assertEqual(self.run_c(req), (12, header(0x8101, 0), []))

    def test_aaaa_then_a(self):
        # FORMERR even though the A question alone would be answered; RD and CD copied, AD not
        req = query(("example.com", AAAA), ("other.test", A), flags=0x0130)
        self.assertEqual(self.run_c(req), (12, header(0x8111, 0), []))

    def test_question_count_max(self):
        # QDCOUNT 65535 and no question bytes: FORMERR, decided before any question is read
        req = header(0x0100, 0xFFFF)
        self.assertEqual(self.run_c(req), (12, header(0x8101, 0), []))
        # the 12-byte header fits because the 12-byte query had to fit reply_max
        self.assertEqual(self.run_c(req, reply_max=12), (12, header(0x8101, 0), []))
        self.assertEqual(self.run_c(req, reply_max=11), NO_REPLY)

    def test_root_name(self):
        req = query(("", A))
        self.assertEqual(self.run_c(req), (33, answered(req, 0x8100, 17, [12]), [""]))

    def test_long_name(self):
        ok = "a" * 63 + "." + "b" * 63  # 127 characters: fits the 128-byte buffer with its NUL
        self.assertEqual(self.run_c(query((ok, A)))[0::2], (161, [ok]))
        self.assertEqual(self.run_c(query(("a" * 63 + "." + "b" * 62 + ".c", A))), NO_REPLY)

    def test_reply_full(self):
        # one question cannot fill 256 bytes, so the buffer is shrunk to reach the guard: 29 + 16 > 44
        self.assertEqual(self.run_c(query(("example.com", A)), reply_max=44), (-1, b"", ["example.com"]))

    def test_reply_exactly_full(self):
        # 29 bytes of question + one 16-byte answer = 45 = reply_max
        req = query(("example.com", A))
        self.assertEqual(self.run_c(req, reply_max=45), (45, answered(req, 0x8100, 29, [12]), ["example.com"]))

    def test_header_only(self):
        # QDCOUNT 0 is not a format error (RFC 9619 4, RFC 7873 5.4)
        req = header(0x0100, 0)  # 12 bytes, no question
        self.assertEqual(self.run_c(req), (12, answered(req, 0x8100, 12, []), []))

    def test_authority_dropped(self):
        ns = b"\x00" + struct.pack(">HHIH", 2, 1, 0, 0)  # an NS record, after the question
        req = header(0x0100, 1, ns=1) + name("example.com") + struct.pack(">HH", A, 1) + ns
        self.assertEqual(self.run_c(req), (45, answered(req, 0x8100, 29, [12]), ["example.com"]))

    def test_class_any(self):
        req = header(0x0100, 1) + name("example.com") + struct.pack(">HH", A, ANY_CLASS)
        self.assertEqual(self.run_c(req), (45, answered(req, 0x8100, 29, [12]), ["example.com"]))

    def test_class_chaos(self):
        req = header(0x0100, 1) + name("example.com") + struct.pack(">HH", A, CH)
        self.assertEqual(self.run_c(req), (29, answered(req, 0x8100, 29, []), []))

    # ---- no reply ----

    def test_opcode(self):
        self.assertEqual(self.run_c(query(("example.com", A), flags=0x2100)), (0, b"", []))
        # RFC 9619 covers opcode 0 only: two questions under another opcode still get no reply
        self.assertEqual(self.run_c(query(("example.com", A), ("other.test", A), flags=0x2100)), (0, b"", []))

    def test_response_ignored(self):
        self.assertEqual(self.run_c(query(("example.com", A), flags=0x8100)), (0, b"", []))
        # a response is never answered, not even with FORMERR: no reply loop between two servers
        self.assertEqual(self.run_c(query(("example.com", A), ("other.test", A), flags=0x8100)), (0, b"", []))

    def test_short_header(self):
        self.assertEqual(self.run_c(bytes.fromhex("1234010000")), NO_REPLY)

    def test_name_past_end(self):
        self.assertEqual(self.run_c(header(0x0100, 1) + b"\x05abc"), NO_REPLY)

    def test_name_unterminated(self):
        self.assertEqual(self.run_c(header(0x0100, 1) + b"\x03abc"), NO_REPLY)

    def test_question_past_end(self):
        self.assertEqual(self.run_c(header(0x0100, 1) + name("example.com") + b"\x00"), NO_REPLY)

    def test_question_one_byte_short(self):
        self.assertEqual(self.run_c(header(0x0100, 1) + name("example.com") + b"\x00\x01\x00"), NO_REPLY)

    def test_compression_pointer(self):
        # A pointer byte (0xC0) is also refused by the bytes-left and 128-byte name checks,
        # so deleting len > 63 alone leaves this green; test_label_over_63 pins len > 63.
        self.assertEqual(self.run_c(header(0x0100, 1) + b"\xc0\x0c" + struct.pack(">HH", A, 1)), NO_REPLY)

    def test_label_over_63(self):
        self.assertEqual(self.run_c(query(("a" * 64, A))), NO_REPLY)


if __name__ == "__main__":
    unittest.main()
