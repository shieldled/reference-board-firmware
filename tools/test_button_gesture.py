#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for main/button_gesture.h: a short press toggles demo mode once
no second press follows, two short presses open the login window, and the
holds (playback, factory reset) keep their timing whatever came before.

tools/button_gesture_check.c is built under ASan/UBSan. usage: make host-test
"""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class ButtonGestureTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp()
        cls.exe = os.path.join(cls.dir, "button_gesture_check")
        cmd = ["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
               "-I", "main", "tools/button_gesture_check.c", "-o", cls.exe]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("harness build failed:\n" + r.stderr)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def run_case(self, case):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
        r = subprocess.run([self.exe, case], cwd=ROOT, capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(r.stdout.splitlines()[-1], "ok", r.stdout)

    def test_tap(self):
        self.run_case("tap")

    def test_double(self):
        self.run_case("double")

    def test_slow_taps(self):
        self.run_case("slow_taps")

    def test_holds(self):
        self.run_case("holds")

    def test_triple(self):
        self.run_case("triple")

    def test_late_down(self):
        self.run_case("late_down")


if __name__ == "__main__":
    unittest.main()
