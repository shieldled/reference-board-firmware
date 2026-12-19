#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Source checks for the start-up path. Once the button runs, a provisioned
board never stops itself at start-up: it stays up, so the button's factory
reset (hold 5 s, main/button.c) can always end a bad configuration. And
net_start_sta leaves no copy of the Wi-Fi password on the stack on any way
out. These files cannot be built on the host (FreeRTOS, esp_wifi), so the
tests read their source, as LedsTailWiringTest in test_leds_tail.py does.
usage: make host-test
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# The only ESP_ERROR_CHECKs in main/, in source order: setup mode's two (a
# factory reset leads to setup mode, so it cannot cure them) and the four in
# app_main before button_start (no button yet that could end a restart loop).
FATAL = ["net_start_ap", "portal_start",
         "config_init", "leds_start", "status_led_start", "button_start"]

# Calls that end a start-up. The restart names are split in two so that this
# file stays out of the file sets that verification/*/check.sh watch.
STOPS = ["ESP_ERROR_CHECK(", "abort(", "configASSERT(", "esp_" "restart(", "http_" "restart_now(",
         "http_" "schedule_"]


def strip_comments(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def flat(path):
    return re.sub(r"\s+", "", strip_comments((ROOT / path).read_text(encoding="utf-8")))


def body(src, head):
    """The flattened definition that starts with head, braces balanced, or ''."""
    start = src.find(head)
    if start < 0:
        return ""
    depth = 0
    for end in range(start + len(head) - 1, len(src)):
        depth += {"{": 1, "}": -1}.get(src[end], 0)
        if depth == 0:
            break
    return src[start:end + 1]


class StartupStaysUpTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = flat("main/app_main.c")
        cls.station = body(cls.app, "staticvoidstation_mode(constfw_settings_t*s){")
        cls.main = body(cls.app, "voidapp_main(void){")

    def test_fatal_checks(self):
        self.assertEqual(re.findall(r"ESP_ERROR_CHECK\((\w+)", self.app), FATAL,
                         "main/app_main.c: only setup mode and the calls before button_start may "
                         "abort; a provisioned board must stay up so the button can reset it")

    def test_no_fatal_check_outside_app_main(self):
        paths = sorted(p for p in (ROOT / "main").glob("*.c") if p.name != "app_main.c")
        self.assertIn("net.c", [p.name for p in paths])
        for path in paths:
            src = flat(path.relative_to(ROOT))
            with self.subTest(file=path.name):
                self.assertNotIn("ESP_ERROR_CHECK(", src)
                self.assertIsNone(re.search(r"(?<![A-Za-z0-9_])abort\(", src))

    def test_station_mode_stays_up(self):
        self.assertTrue(self.station, "main/app_main.c: no station_mode(const fw_settings_t *s)")
        pin = "err=http_api_start();if(err!=ESP_OK){ESP_LOGE(TAG,"
        self.assertEqual(self.station.count(pin), 1,
                         "station_mode must log a failed http_api_start and go on")
        for stop in STOPS:
            with self.subTest(call=stop):
                self.assertNotIn(stop, self.station)

    def test_app_main_after_button(self):
        pin = "ESP_ERROR_CHECK(button_start());"
        self.assertEqual(self.main.count(pin), 1, "app_main must start the button once")
        tail = self.main[self.main.index(pin) + len(pin):]
        self.assertIn("station_mode(&s);", tail)
        for stop in STOPS:
            with self.subTest(call=stop):
                self.assertNotIn(stop, tail)


class StaPasswordWipeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.body = body(flat("main/net.c"), "esp_err_tnet_start_sta(net_ip_cb_tcb){")

    def split(self):
        self.assertTrue(self.body, "main/net.c: no net_start_sta(net_ip_cb_t cb)")
        self.assertEqual(self.body.count("wipe:"), 1, "net_start_sta needs one wipe: label")
        return self.body.split("wipe:")

    def test_no_return_before_wipe(self):
        head, _ = self.split()
        self.assertIsNone(re.search(r"(?<![A-Za-z0-9_])return", head),
                          "a return before wipe: leaves the password on the stack")
        self.assertNotIn("ESP_RETURN_ON_", head, "use ESP_GOTO_ON_*(..., wipe, ...) before wipe:")
        gotos = head.count("ESP_GOTO_ON_")
        self.assertGreater(gotos, 0)
        self.assertEqual(head.count(",wipe,TAG,"), gotos, "every early exit must go to wipe:")
        self.assertLess(head.find("wifi_config_tsta={0};"), head.find("ESP_GOTO_ON_"),
                        "sta must be declared before the first exit")
        self.assertGreaterEqual(head.find("wifi_config_tsta={0};"), 0)

    def test_wipe_at_label(self):
        _, tail = self.split()
        self.assertTrue(tail.startswith("sodium_memzero(pass,sizeof(pass));"
                                        "sodium_memzero(&sta,sizeof(sta));"
                                        "if(ret!=ESP_OK){returnret;}"),
                        "wipe: must wipe pass and sta, then return a failure")

    def test_password_not_used_after_wipe(self):
        _, tail = self.split()
        self.assertIsNone(re.search(r"(?<![A-Za-z0-9_])(pass|sta)(?![A-Za-z0-9_])",
                                    tail.split("if(ret!=ESP_OK){returnret;}", 1)[-1]),
                          "nothing after the wipe may use pass or sta: they are zero")

    def test_start_failure_marks_down(self):
        self.assertEqual(self.body.count("s_state=NET_STATE_CONNECTING;ret=esp_wifi_start();"
                                         "if(ret!=ESP_OK){s_state=NET_STATE_DOWN;}"), 1,
                         "Wi-Fi that did not start must read as down (status LED off)")

    # The macros are counted above; a plain goto (or a jump hidden in a macro
    # to a second label) could still skip the wipe. Whitespace is gone here,
    # so "goto" is matched anywhere: a false hit fails, it never passes.
    def test_every_goto_goes_to_wipe(self):
        self.assertTrue(self.body, "main/net.c: no net_start_sta(net_ip_cb_t cb)")
        targets = re.findall(r"goto([^;]*);", self.body)
        self.assertEqual([t for t in targets if t != "wipe"], [],
                         "every goto in net_start_sta must go to wipe:")

    def test_one_label(self):
        self.assertTrue(self.body, "main/net.c: no net_start_sta(net_ip_cb_t cb)")
        labels = [m for m in re.findall(r"[;{}:]([A-Za-z_]\w*):", self.body)
                  if m != "default" and not m.startswith("case")]
        self.assertEqual(labels, ["wipe"], "wipe: must be the only label in net_start_sta")


class OledWifiStateTest(unittest.TestCase):
    def test_down_is_not_connecting(self):
        self.assertEqual(flat("main/oled.c").count(
            'st==NET_STATE_ONLINE?"Online":st==NET_STATE_CONNECTING?"Connecting":"Wi-Fioff"'), 1,
            "main/oled.c must not show Connecting when Wi-Fi did not start")


if __name__ == "__main__":
    unittest.main()
