#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for main/auth_throttle.h: wrong admin passwords from one address
never lock out another, and many addresses together cannot guess faster than
the shared budget.

tools/auth_throttle_check.c is built under ASan/UBSan. usage: make host-test
"""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class AuthThrottleTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp()
        cls.exe = os.path.join(cls.dir, "auth_throttle_check")
        cmd = ["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
               "-I", "main", "tools/auth_throttle_check.c", "-o", cls.exe]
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
        return r.stdout

    def test_ladder(self):
        self.run_case("ladder")

    def test_other_address(self):
        self.run_case("other_address")

    def test_reset(self):
        self.run_case("reset")

    def test_rotate(self):
        self.assertIn("rotate: 311 wrong in 86400 s\n", self.run_case("rotate"))

    def test_one_attacker(self):
        self.assertIn("one attacker: 298 wrong in a day\n", self.run_case("one_attacker"))

    def test_evict(self):
        self.run_case("evict")

    def test_random(self):
        self.run_case("random")

    def test_stale_logged_in(self):
        self.assertIn("stale logged in: 596 wrong in a day\n", self.run_case("stale_logged_in"))


if __name__ == "__main__":
    unittest.main()
