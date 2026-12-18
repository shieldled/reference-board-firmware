#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for main/leds_tail.h: frames shorter than the strips may still
show black out the LEDs past them, even when one or two of them are lost.

tools/leds_tail_check.c is built under ASan/UBSan. render_task in main/leds.c
cannot be built on the host (FreeRTOS, esp_lcd), so LedsTailWiringTest reads
its source and pins how it calls the rules. usage: make host-test
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class LedsTailTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp()
        cls.exe = os.path.join(cls.dir, "leds_tail_check")
        cmd = ["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
               "-I", "main", "tools/leds_tail_check.c", "-o", cls.exe]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("harness build failed:\n" + r.stderr)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def run_c(self, mode):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
        return subprocess.run([self.exe, mode], cwd=ROOT, capture_output=True, text=True, env=env)

    def test_cases(self):
        r = self.run_c("cases")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(r.stdout.count(": ok\n"), 9, r.stdout)
        self.assertEqual(r.stdout.splitlines()[-1], "ok", r.stdout)

    def test_sweep(self):
        r = self.run_c("sweep")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("sweep nbuf 1: 3300140 frames\n", r.stdout)
        self.assertIn("sweep nbuf 2: 3300140 frames\n", r.stdout)
        self.assertEqual(r.stdout.splitlines()[-1], "ok", r.stdout)


# render_task's calls into main/leds_tail.h, in the order they must run, with
# comments and whitespace removed. Each must appear exactly once.
WIRING = [
    ("tail=leds_tail_boot(BITS_MAX);",
     "after a restart the strips may show any length, so the first frames go out at the maximum"),
    ("for(;;){", "the tail state lives across frames: set once, before the loop"),
    ("s_dma=s_bufs[next_buf];", "the buffer about to be filled; s_buf_layout[next_buf] must describe this buffer"),
    ("nbits=(size_t)leds*(rgbw?32:24);", "nbits is the frame's own length in bits"),
    ("reach=output||oe;", "a frame reaches the strips when OE is enabled for it: output on, or the black frame before OE is released"),
    ("send_bits=leds_tail_send_bits(&tail,nbits,reach);",
     "the length to send comes from the tail state; padded only when the frame reaches the strips"),
    ("if(leds_tail_retemplate(s_buf_layout[next_buf],send_bits,nbits)){",
     "a padded frame must not reuse a buffer that may hold an older frame past nbits"),
    ("write_template(send_bits);", "the template covers every bit sent"),
    ("s_buf_layout[next_buf]=(uint32_t)send_bits;", "the buffer's layout is the length it was templated for"),
    ("encode(leds,rgbw,s_brightness,!output);", "only the frame's own bits carry colour; the rest stay black"),
    ("len=ALIGN_UP(send_bits*SLOTS_PER_BIT+RESET_BYTES);", "the transfer is send_bits long"),
    ("sent=esp_lcd_panel_io_tx_color(s_io,-1,s_dma,len)==ESP_OK;", "the transfer's result"),
    ("leds_tail_after(&tail,nbits,sent&&oe);",
     "the frame's own length; only frames sent with OE enabled reach the strips"),
    ("if(!sent){", "leds_tail_after runs before a refused transfer's continue"),
    ("next_buf=(next_buf+1)%NBUF;", "advance to the next buffer only after this one's layout check and transfer"),
    ("if(!output&&oe){", "OE is released only after leds_tail_after has read oe"),
]


def strip_comments(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


class LedsTailWiringTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.src = strip_comments((ROOT / "main" / "leds.c").read_text(encoding="utf-8"))
        head = "staticvoidrender_task(void*arg){"
        flat = re.sub(r"\s+", "", cls.src)
        start = flat.find(head)
        if start < 0:
            raise RuntimeError("main/leds.c: no render_task(void *arg) definition")
        depth = 0
        for end in range(start + len(head) - 1, len(flat)):
            depth += {"{": 1, "}": -1}.get(flat[end], 0)
            if depth == 0:
                break
        cls.body = flat[start:end + 1]

    def test_render_task_pins(self):
        for pin, why in WIRING:
            with self.subTest(pin=pin):
                self.assertEqual(self.body.count(pin), 1,
                                 f"render_task in main/leds.c must contain {pin!r} exactly once "
                                 f"(comments and whitespace ignored): {why}")

    def test_render_task_order(self):
        # A pin that is missing is reported by test_render_task_pins.
        at = [(self.body.find(pin), pin) for pin, _ in WIRING if pin in self.body]
        for (a, pa), (b, pb) in zip(at, at[1:]):
            with self.subTest(before=pa, after=pb):
                self.assertLess(a, b, f"render_task in main/leds.c: {pa!r} must come before {pb!r}")

    def test_rules_called_once(self):
        rules = ["after", "boot", "retemplate", "send_bits"]
        for where, text in (("main/leds.c", self.src), ("render_task", self.body)):
            with self.subTest(where=where):
                self.assertEqual(sorted(re.findall(r"\bleds_tail_(\w+)\s*\(", text)), rules,
                                 f"{where} must call each leds_tail_* rule exactly once")



if __name__ == "__main__":
    unittest.main()
