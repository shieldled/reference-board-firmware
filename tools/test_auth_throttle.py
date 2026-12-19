#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for main/auth_throttle.h: wrong admin passwords from one address
never lock out another, and many addresses together cannot guess faster than
the shared budget. AuthWiringTest reads the source of main/auth.c,
main/http_api.c and main/http_util.c (they cannot be built on the host): a
client whose address is unknown is refused unchecked, Retry-After is the wait
that refused the login, and every stack copy of a bearer token is wiped.

tools/auth_throttle_check.c is built under ASan/UBSan. usage: make host-test
"""
import os
import re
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


def flat(path):
    text = (ROOT / path).read_text(encoding="utf-8")
    return re.sub(r"\s+", "", re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S))


def body(src, head):
    """The flattened definition that starts with head, braces balanced, or ''."""
    start = src.find(head)
    if start < 0:
        return ""
    depth = 0
    for end in range(src.find("{", start), len(src)):
        depth += {"{": 1, "}": -1}.get(src[end], 0)
        if depth == 0:
            break
    return src[start:end + 1]


def word(name):
    return re.compile(r"(?<![A-Za-z0-9_])" + name + r"(?![A-Za-z0-9_])")


class AuthWiringTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.auth = flat("main/auth.c")
        cls.api = flat("main/http_api.c")
        cls.util = flat("main/http_util.c")

    def fn(self, src, head):
        b = body(src, head)
        self.assertTrue(b, "no definition starting " + head)
        return b

    def assert_wiped(self, fn, var, write):
        """After the first write of var, every return comes after a wipe of
        var with no use of var in between."""
        start = fn.find(write)
        self.assertGreaterEqual(start, 0, write + " not found")
        wipe = "sodium_memzero(%s,sizeof(%s));" % (var, var)
        returns = [m.start() for m in re.finditer(r"(?<![A-Za-z0-9_])return", fn) if m.start() > start]
        self.assertTrue(returns, "no return after " + write)
        for r in returns:
            m = fn.rfind(wipe, start, r)
            self.assertGreaterEqual(m, 0, "a return after %s leaves %s unwiped" % (write, var))
            self.assertIsNone(word(var).search(fn, m + len(wipe), r), "%s used after its wipe" % var)

    def test_unknown_peer_refused(self):
        peer = self.fn(self.auth, "staticboolpeer_of(intsockfd,uint8_taddr[16]){")
        self.assertIn("if(getpeername(sockfd,(structsockaddr*)&ss,&len)!=0){returnfalse;}", peer)
        self.assertTrue(peer.endswith("returntrue;}returnfalse;}"), "an unknown family must be refused")
        for head in ("auth_result_tauth_verify(intsockfd,", "auth_result_tauth_login(intsockfd,"):
            with self.subTest(fn=head):
                f = self.fn(self.auth, head)
                gate = f.find("if(!peer_of(sockfd,addr)){returnAUTH_THROTTLED;}")
                self.assertGreaterEqual(gate, 0, "an unknown address must be refused")
                self.assertEqual(f.count("peer_of("), 1)
                self.assertLess(gate, f.find("verify_locked("), "refused before the password is checked")

    def test_retry_after_is_the_refusing_wait(self):
        vl = self.fn(self.auth, "staticauth_result_tverify_locked(")
        self.assertTrue(vl.startswith("staticauth_result_tverify_locked(constuint8_taddr[16],"
                                      "constchar*password,int*wait_s){"
                                      "int64_tw=auth_thr_wait(&s_thr,addr,now_s());"
                                      "if(w>0){*wait_s=(int)w;returnAUTH_THROTTLED;}"), vl[:200])
        al = self.fn(self.auth, "auth_result_tauth_login(intsockfd,")
        self.assertIn("*retry_after_s=1;if(!peer_of(sockfd,addr)){returnAUTH_THROTTLED;}", al,
                      "a refused unknown peer needs a wait too")
        self.assertIn("=verify_locked(addr,password,retry_after_s);", al)
        login = self.fn(self.api, "staticesp_err_th_login(httpd_req_t*req){")
        self.assertIn(",token,sizeof(token),&wait_s);", login)
        self.assertIn('snprintf(after,sizeof(after),"%d",wait_s);', login)
        for path in sorted((ROOT / "main").glob("*.[ch]")):
            with self.subTest(file=path.name):
                self.assertNotIn("auth_retry_after", path.read_text(encoding="utf-8"))

    def test_bearer_wipes_header(self):
        fn = self.fn(self.util, "boolhttp_bearer(httpd_req_t*req,char*token,size_tcap){")
        self.assertIn('boolok=httpd_req_get_hdr_value_str(req,"Authorization",hdr,sizeof(hdr))==ESP_OK&&'
                      'strncmp(hdr,"Bearer",7)==0;if(ok){strlcpy(token,hdr+7,cap);}', fn)
        self.assert_wiped(fn, "hdr", 'httpd_req_get_hdr_value_str(req,"Authorization",hdr,')

    def test_require_auth_wipes_token(self):
        fn = self.fn(self.util, "boolhttp_require_auth(httpd_req_t*req){")
        self.assertIn("boolok=http_bearer(req,token,sizeof(token))&&auth_check(token);"
                      "sodium_memzero(token,sizeof(token));if(ok){returntrue;}", fn)
        self.assert_wiped(fn, "token", "http_bearer(req,token,")

    def test_logout_wipes_token(self):
        self.assert_wiped(self.fn(self.api, "staticesp_err_th_logout(httpd_req_t*req){"),
                          "token", "http_bearer(req,token,")

    def test_find_wipes_token(self):
        self.assert_wiped(self.fn(self.auth, "staticintfind(constchar*token){"),
                          "bin", "sodium_hex2bin(bin,")


if __name__ == "__main__":
    unittest.main()
