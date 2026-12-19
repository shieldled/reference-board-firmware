#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for setup and configuration saves: the Wi-Fi password rule
(main/wifi_pass.h) and how the firmware uses it, the setup write order, and
when a configuration save applies brightness.

tools/wifi_pass_check.c is built under ASan/UBSan. The handlers need httpd,
NVS and the Wi-Fi driver, so the wiring tests read their source and pin the
lines the behaviour rests on (comments and whitespace ignored).
usage: make host-test
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class WifiPassTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp()
        cls.exe = os.path.join(cls.dir, "wifi_pass_check")
        cmd = ["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
               "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
               "-I", "main", "tools/wifi_pass_check.c", "-o", cls.exe]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("harness build failed:\n" + r.stderr)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def test_rule(self):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
        r = subprocess.run([self.exe], cwd=ROOT, capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(r.stdout.count(": ok\n"), 18, r.stdout)
        self.assertEqual(r.stdout.splitlines()[-1], "ok", r.stdout)


def flat(path):
    """The file with comments and all whitespace removed."""
    text = (ROOT / path).read_text(encoding="utf-8")
    text = re.sub(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*',
                  lambda m: m.group(0) if m.group(0)[0] == '"' else " ", text, flags=re.S)
    return re.sub(r"\s+", "", text)


def block(text, head, where):
    """head (whitespace removed, ending in "{") and everything to its matching "}"."""
    start = text.find(head)
    if start < 0:
        raise AssertionError(f"{where}: {head!r} not found")
    depth = 0
    for end in range(start + len(head) - 1, len(text)):
        depth += {"{": 1, "}": -1}.get(text[end], 0)
        if depth == 0:
            return text[start:end + 1]
    raise AssertionError(f"{where}: {head!r} has no matching brace")


class ProvisioningWiringTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        portal = flat("main/portal.c")
        config = flat("main/config.c")
        api = flat("main/http_api.c")
        cls.provision = block(portal, "staticesp_err_th_provision(httpd_req_t*req){", "main/portal.c")
        cls.set_wifi = block(config, "esp_err_tconfig_set_wifi(constchar*ssid,constchar*pass){", "main/config.c")
        cls.provisioned = block(config, "boolconfig_is_provisioned(void){", "main/config.c")
        cls.apply = block(api, "staticboolapply_config(fw_settings_t*s,void*arg){", "main/http_api.c")
        cls.config_put = block(api, "staticesp_err_th_config_put(httpd_req_t*req){", "main/http_api.c")
        page = re.sub(r"\s+", "", (ROOT / "main/www/index.html").read_text(encoding="utf-8"))
        cls.save_count = page.count("$('save')")
        cls.save = block(page, "$('save').onclick=async()=>{", "main/www/index.html")

    # The setup page refuses a password config_set_wifi would refuse, before
    # anything is stored, and a wifi_password that is not a string.
    def test_setup_checks_wifi_rule(self):
        p = self.provision
        typed = 'boolwpass_typed=wpass!=NULL||cJSON_GetObjectItemCaseSensitive(body,"wifi_password")==NULL;'
        omitted = 'if(wpass==NULL){wpass="";}'
        check = "}elseif(!wpass_typed||!wifi_pass_ok(wpass)){"
        self.assertEqual(p.count(typed), 1, "h_provision: wpass_typed must be false for a non-string wifi_password")
        self.assertEqual(p.count(check), 1, "h_provision: the wifi_password branch refuses !wpass_typed and the rule")
        self.assertEqual(p.count(omitted), 1, "h_provision: an omitted wifi_password is \"\", an open network")
        self.assertLess(p.index(omitted), p.index(check), "h_provision: \"\" for NULL before the rule")
        self.assertEqual(p.count("wifi_pass_ok("), 1, "h_provision: one rule check")
        self.assertLess(p.index(check), p.index("config_set_kdev("), "h_provision: check before the first write")

    # PUT /api/wifi and setup store through config_set_wifi: the same rule,
    # and no second one beside it.
    def test_config_set_wifi_checks_wifi_rule(self):
        w = self.set_wifi
        self.assertEqual(w.count("ESP_RETURN_ON_FALSE(wifi_pass_ok(pass),ESP_ERR_INVALID_ARG,"), 1,
                         "config_set_wifi must refuse what wifi_pass_ok refuses")
        self.assertEqual(w.count("ESP_RETURN_ON_FALSE("), 2, "config_set_wifi: the SSID check and the rule only")
        self.assertLess(w.index("wifi_pass_ok("), w.index("nvs_open("), "config_set_wifi: check before NVS")

    # The admin password hash is the setup commit point: any old one erased
    # first, the new one written last, so a failed setup leaves the board in
    # setup mode.
    def test_setup_password_written_last(self):
        p = self.provision
        calls = re.findall(r"\b(config_\w+)\(", p)
        self.assertEqual(calls, ["config_device_id", "config_clear_password", "config_set_kdev", "config_set_wifi",
                                 "config_update", "config_set_password"],
                         "h_provision: config_set_password must be the last config_ call")
        self.assertEqual(p.count("if(err==ESP_OK)err=config_set_password(admin);"), 1)
        self.assertNotIn("nvs_", p, "h_provision writes only through config_*")

    # A hash an unfinished factory reset left behind is erased before the
    # first write (an absent one is not an error), or Wi-Fi and k_dev alone
    # would make the board provisioned with that old password.
    def test_setup_clears_old_password_first(self):
        self.assertEqual(self.provision.count(
            "esp_err_terr=config_clear_password();if(err==ESP_OK)err=config_set_kdev(k_dev,device_id);"
            "sodium_memzero(k_dev,sizeof(k_dev));"), 1,
            "h_provision: erase the stored hash, then store k_dev only if that worked; k_dev wiped either way")
        config = flat("main/config.c")
        clear = block(config, "esp_err_tconfig_clear_password(void){", "main/config.c")
        store = block(config, "esp_err_tconfig_set_password(constchar*password){", "main/config.c")
        key = re.search(r'nvs_set_str\(h,("\w+"),hash\)', store)
        self.assertIsNotNone(key, "config_set_password: nvs_set_str(h, <key>, hash)")
        self.assertEqual(clear, "esp_err_tconfig_clear_password(void){nvs_handle_th;"
                         'ESP_RETURN_ON_ERROR(nvs_open(NS_FW,NVS_READWRITE,&h),TAG,"nvsopen");'
                         f"esp_err_terr=nvs_erase_key(h,{key.group(1)});"
                         "if(err==ESP_ERR_NVS_NOT_FOUND)err=ESP_OK;"
                         "if(err==ESP_OK)err=nvs_commit(h);"
                         "nvs_close(h);returnerr;}",
                         "config_clear_password: erase config_set_password's key in its namespace; "
                         "none stored is ESP_OK; any other error is returned")
        self.assertEqual(store.count("nvs_open(NS_FW,NVS_READWRITE,&h)"), 1,
                         "config_set_password writes the namespace config_clear_password erases")

    def test_provisioned_needs_password(self):
        self.assertRegex(self.provisioned, r"^boolconfig_is_provisioned\(void\)\{return[\w()&]*"
                         r"\bconfig_has_password\(\)[\w()&]*;\}$",
                         "config_is_provisioned must require the password hash that setup writes last")

    # A save without "brightness" leaves the live brightness (a controller's
    # SET_BRIGHTNESS) alone.
    def test_config_put_brightness_only_when_sent(self):
        a, c = self.apply, self.config_put
        self.assertEqual(a.count('opt_int(r->body,"brightness",0,255,&bright,&has_bright)'), 1,
                         "apply_config: has_bright says whether the body has brightness")
        self.assertEqual(a.count("r->bright_given="), 1, "apply_config: bright_given set once")
        self.assertEqual(a.count("r->bright_given=has_bright;"), 1, "apply_config: bright_given is has_bright")
        self.assertEqual(c.count("leds_set_brightness("), 1, "h_config_put: one brightness call")
        self.assertEqual(c.count("if(r.bright_given){leds_set_brightness(s.brightness);}"), 1,
                         "h_config_put: brightness applied only when the body has it")

    # The control page's Save sends no brightness: only the slider does.
    def test_save_sends_no_brightness(self):
        s = self.save
        self.assertEqual(self.save_count, 1, "main/www/index.html: one $('save') handler")
        self.assertEqual(s.count("api("), 1, "Save makes one request")
        m = re.search(r"api\('PUT','/api/config',\{", s)
        self.assertIsNotNone(m, "Save: PUT /api/config with an object literal")
        body = block(s[m.end() - 1:], "{", "Save body")
        self.assertEqual(re.findall(r"[{,](\w+):", body), ["led_type", "leds", "label", "port"])
        self.assertNotIn("bright", s)


if __name__ == "__main__":
    unittest.main()
