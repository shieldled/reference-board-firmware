#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for main/auth_throttle.h: wrong admin passwords from one address
never lock out another, and many addresses together cannot guess faster than
the shared budget. AuthWiringTest reads the source of main/auth.c,
main/http_api.c and main/http_util.c (they cannot be built on the host): a
client whose address is unknown is refused unchecked, Retry-After is the wait
that refused the login, and every stack copy of a bearer token is wiped.
ReauthWiringTest and ReauthPageTest: PUT /api/wifi, PUT /api/psk and POST
/api/factory-reset need the admin password again, and the control page sends it.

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

    def test_window_admin(self):
        self.run_case("window_admin")

    def test_window_attackers(self):
        self.run_case("window_attackers")

    def test_window_tries(self):
        self.assertIn("window tries: 3 wrong past the budget\n", self.run_case("window_tries"))

    def test_window_ladder(self):
        self.run_case("window_ladder")

    def test_window_expires(self):
        self.run_case("window_expires")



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


class ReauthWiringTest(unittest.TestCase):
    """PUT /api/wifi, PUT /api/psk and POST /api/factory-reset take the admin
    password again, checked like PUT /api/password's "current"."""

    @classmethod
    def setUpClass(cls):
        cls.api = flat("main/http_api.c")

    def fn(self, head):
        b = body(self.api, head)
        self.assertTrue(b, "no definition starting " + head)
        return b

    def test_helper_checks_and_wipes(self):
        self.assertEqual(self.fn("staticboolpassword_confirmed(httpd_req_t*req,cJSON*body){"),
                         "staticboolpassword_confirmed(httpd_req_t*req,cJSON*body){"
                         'auth_result_tar=auth_verify(httpd_req_to_sockfd(req),http_json_str(body,"current"));'
                         'http_json_wipe(body,"current");'
                         'if(ar==AUTH_THROTTLED){http_send_error(req,429,"toomanyattempts,trylater");}'
                         'elseif(ar!=AUTH_OK){http_send_error(req,403,"currentpasswordiswrong");}'
                         "returnar==AUTH_OK;}")
        pw = self.fn("staticesp_err_th_password(httpd_req_t*req){")
        for same in ('auth_verify(httpd_req_to_sockfd(req),cur);', 'status=429;msg="toomanyattempts,trylater";',
                     'status=403;msg="currentpasswordiswrong";'):
            self.assertIn(same, pw, "PUT /api/password and the helper must answer alike")

    def gated(self, head, wipe, act):
        f = self.fn(head)
        gate = "if(!password_confirmed(req,body)){" + wipe + "cJSON_Delete(body);returnhttp_rejected(req);}"
        self.assertEqual(f.count("password_confirmed("), 1, head)
        g = f.find(gate)
        self.assertGreaterEqual(g, 0, "%s: the refusal must wipe %r and free the body" % (head, wipe))
        read = f.find("cJSON*body=http_read_json(req,512);if(body==NULL){returnhttp_rejected(req);}")
        self.assertGreaterEqual(read, 0, head + ": reads a JSON body")
        self.assertLess(read, g)
        a = f.find(act)
        self.assertGreater(a, g, "%s: the password is checked before %s" % (head, act))
        self.assertNotIn('"current"', f, head + ": only the helper touches current")
        return f

    def test_wifi_gated(self):
        self.gated("staticesp_err_th_wifi(httpd_req_t*req){", 'http_json_wipe(body,"password");', "config_set_wifi(")

    def test_psk_gated(self):
        self.gated("staticesp_err_th_psk(httpd_req_t*req){", 'http_json_wipe(body,"psk");', "sodium_hex2bin(")

    def test_factory_reset_gated(self):
        f = self.gated("staticesp_err_th_factory_reset(httpd_req_t*req){", "", "http_sch")
        self.assertIn("returnhttp_rejected(req);}cJSON_Delete(body);http_sch", f)

    def test_factory_reset_route_takes_body(self):
        self.assertEqual(self.api.count('{"/api/factory-reset",HTTP_POST,h_factory_reset,HTTP_JSON_MAX},'), 1,
                         "POST /api/factory-reset must accept a JSON body")


class ReauthPageTest(unittest.TestCase):
    """The control page sends the admin password with those three requests. Every
    admin password field of the control and setup pages is cleared after each
    request that sent it, refused or not."""

    @classmethod
    def setUpClass(cls):
        cls.page = re.sub(r"\s+", "", (ROOT / "main/www/index.html").read_text(encoding="utf-8"))

    def sends(self, button, method, path, keys, field):
        self.assertEqual(self.page.count("$('%s').onclick=" % button), 1, button)
        h = body(self.page, "$('%s').onclick=async()=>{" % button)
        self.assertTrue(h, button + ": no handler")
        self.assertEqual(h.count("api("), 1, button + ": one request")
        m = re.search(r"api\('%s','%s',\{" % (method, re.escape(path)), h)
        self.assertIsNotNone(m, "%s: %s %s with an object literal" % (button, method, path))
        obj = body(h[m.end() - 1:], "{")
        self.assertEqual(re.findall(r"[{,](\w+):", obj), keys)
        self.assertIn("current:$('%s').value" % field, obj)
        self.assertEqual(self.page.count('<inputtype="password"id="%s"autocomplete="current-password">' % field), 1,
                         field + ": a password field on the page")
        self.assertTrue(h.endswith("catch(e){msg(e.message);}finally{$('%s').value='';}}" % field),
                        field + ": cleared after every attempt, refused or not")

    def test_psk_sends_current(self):
        self.sends("pskset", "PUT", "/api/psk", ["psk", "current"], "pskcur")

    def test_wifi_sends_current(self):
        self.sends("wifi", "PUT", "/api/wifi", ["ssid", "password", "current"], "wcur")

    def test_reset_sends_current(self):
        self.sends("reset", "POST", "/api/factory-reset", ["current"], "resetcur")

    def clears(self, page, head, request, end, also=()):
        self.assertEqual(page.count(head), 1, head)
        h = body(page, head)
        self.assertTrue(h, head + ": no handler")
        self.assertEqual(h.count("try{"), 1, head + ": one try, so its finally follows the request")
        for s in (request,) + also:
            self.assertEqual(h.count(s), 1, "%s: sends %s" % (head, s))
        self.assertLess(h.index("try{"), h.index(request), head + ": the request is inside the try")
        self.assertLess(h.index(request), h.index("}catch(e){"), head + ": the request is inside the try")
        self.assertTrue(h.endswith(end), head + ": its password fields cleared after every attempt, refused or not")

    def test_password_change_clears_fields(self):
        self.clears(self.page, "$('chpw').onclick=async()=>{",
                    "api('PUT','/api/password',{current:$('curpw').value,new:$('newpw').value})",
                    "catch(e){msg(e.message);}finally{$('curpw').value=$('newpw').value='';}}")

    def test_login_clears_password(self):
        self.clears(self.page, "$('loginf').onsubmit=asyncev=>{",
                    "api('POST','/api/login',{password:$('pw').value})",
                    "catch(e){msg(e.message);}finally{$('pw').value='';}}")

    def test_setup_clears_admin_password(self):
        setup = re.sub(r"\s+", "", (ROOT / "main/www/provision.html").read_text(encoding="utf-8"))
        self.clears(setup, "$('f').onsubmit=asyncev=>{", "fetch('/api/provision',",
                    "catch(e){msg('Requestfailed:'+e);}finally{['admin','admin2'].forEach(id=>$(id).value='');}}",
                    ("admin_password:$('admin').value",))


class LoginWindowWiringTest(unittest.TestCase):
    """Source checks (these files cannot be built on the host): the button's
    double press opens the login window under the auth lock, which exists
    before the button runs, and every password check updates what the status
    LED shows."""

    def test_lock_before_button(self):
        app = body(flat("main/app_main.c"), "voidapp_main(void){")
        init = app.find("auth_init();")
        self.assertGreaterEqual(init, 0, "app_main must create the auth lock")
        self.assertLess(init, app.find("ESP_ERROR_CHECK(button_start());"),
                        "the lock must exist before the button can open the login window")
        self.assertEqual(body(flat("main/auth.c"), "voidauth_init(void){"),
                         "voidauth_init(void){if(s_lock==NULL){s_lock=xSemaphoreCreateMutexStatic(&s_lock_buf);}}",
                         "http_api_start calls auth_init again: it must not create a second lock")

    def test_window_wiring(self):
        btn = flat("main/button.c")
        for call in ("act(btn_down(&g,ms));", "act(btn_up(&g,", "act(btn_idle(&g,ms));",
                     "caseBTN_LOGIN:auth_open_login_window();"):
            with self.subTest(call=call):
                self.assertEqual(btn.count(call), 1)
        auth = flat("main/auth.c")
        self.assertIn("xSemaphoreTake(s_lock,portMAX_DELAY);auth_thr_open_window(&s_thr,now_s());show_window();",
                      body(auth, "voidauth_open_login_window(void){"))
        for check in ("auth_thr_failed(&s_thr,addr,now_s());show_window();",
                      "auth_thr_ok(&s_thr,addr,now_s());show_window();"):
            with self.subTest(check=check):
                self.assertEqual(auth.count(check), 1)


if __name__ == "__main__":
    unittest.main()
