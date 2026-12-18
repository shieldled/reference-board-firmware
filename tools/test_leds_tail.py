#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for main/leds_tail.h: frames shorter than the strips may still
show black out the LEDs past them, even when one or two of them are lost.

tools/leds_tail_check.c is built under ASan/UBSan. usage: make host-test
"""
import os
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
        self.assertEqual(r.stdout.count(": ok\n"), 8, r.stdout)
        self.assertEqual(r.stdout.splitlines()[-1], "ok", r.stdout)

    def test_sweep(self):
        r = self.run_c("sweep")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("sweep nbuf 1: 3300140 frames\n", r.stdout)
        self.assertIn("sweep nbuf 2: 3300140 frames\n", r.stdout)
        self.assertEqual(r.stdout.splitlines()[-1], "ok", r.stdout)


if __name__ == "__main__":
    unittest.main()
