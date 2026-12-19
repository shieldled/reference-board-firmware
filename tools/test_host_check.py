#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for main/host_check.h: the HTTP server serves only requests
that name the board in Host (and, for any method but GET, in Origin when
present), so a DNS-rebinding page cannot use a visitor's browser to reach it.

tools/host_check_check.c is built under ASan/UBSan. test_guard_wiring reads
main/http_util.c: every route goes through guard(), which asks
host_allowed (and so host_check) first. usage: make host-test
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class HostCheckTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp()
        cls.exe = os.path.join(cls.dir, "host_check_check")
        cmd = ["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
               "-I", "main", "tools/host_check_check.c", "-o", cls.exe]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("harness build failed:\n" + r.stderr)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def run_mode(self, mode, cases):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
        r = subprocess.run([self.exe, mode], cwd=ROOT, capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(r.stdout.count(": ok\n"), cases, r.stdout)
        self.assertEqual(r.stdout.splitlines()[-1], "ok", r.stdout)

    def test_host(self):
        self.run_mode("host", 41)

    def test_origin(self):
        self.run_mode("origin", 18)

    def test_verdict(self):
        self.run_mode("verdict", 15)

    # Every route is registered with guard, and guard asks host_allowed
    # before the route's handler; host_allowed reads both headers, checks
    # Origin for every method but GET, and names the board through net.c.
    def test_guard_wiring(self):
        src = (ROOT / "main" / "http_util.c").read_text()
        regs = [p.name for p in sorted((ROOT / "main").glob("*.c"))
                for _ in re.finditer(r"\bhttpd_register_uri_handler\s*\(", p.read_text())]
        self.assertEqual(regs, ["http_util.c"])
        self.assertEqual(src.count(".handler = guard,"), 1)
        m = re.search(r"\nstatic esp_err_t guard\(httpd_req_t \*req\)\n\{\n(.*?)\n\}\n", src, re.S)
        self.assertIsNotNone(m, "guard() not found")
        body = m.group(1)
        self.assertIn("if (!host_allowed(req, &ret)) {\n        return ret;\n    }", body)
        self.assertLess(body.index("host_allowed("), body.index("rt->handler(req)"))
        m = re.search(r"\nstatic bool host_allowed\(httpd_req_t \*req, esp_err_t \*ret\)\n\{\n(.*?)\n\}\n",
                      src, re.S)
        self.assertIsNotNone(m, "host_allowed() not found")
        body = m.group(1)
        for text in ('hdr_value(req, "Host"', 'hdr_value(req, "Origin"', "req->method != HTTP_GET",
                     "net_get_ip(&ip)", "const bool setup = net_get_state() == NET_STATE_PROVISIONING;",
                     '.name = setup ? "" : net_hostname() };'):
            self.assertIn(text, body)


if __name__ == "__main__":
    unittest.main()
