#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Oversized and truncated pixel frames: what the client refuses, what the board drops,
and what it shows.

Part A goes through push_frame (the client's own checks). Part B sends raw PIXEL_FRAME
messages with Device.request, past those checks, so the board's checks are what count.
Part C sends valid frames shorter than the strips, which the board accepts: only the
first pixels change. After every case the session must still answer a ping, and the
board's uptime must keep growing.

usage: frame_sizes.py --addr 192.168.1.50 --instance <uuid> --psk-file psk.hex [--hold 5]
"""
import argparse
import json
import struct
import sys
import time
import urllib.request

from pyshieldnet._native import lib
from pyshieldnet.client import Context, device_id_from_instance
from pyshieldnet.errors import SncError

FAILS = []


def http_status(addr):
    with urllib.request.urlopen(f"http://{addr}/api/status", timeout=3) as r:
        return json.load(r)


def header(frame_no, buffer_length):
    return struct.pack(">qqqi", frame_no, 0, 0, buffer_length)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--addr", required=True)
    ap.add_argument("--port", type=int, default=7700)
    ap.add_argument("--instance", required=True)
    ap.add_argument("--psk-file", required=True)
    ap.add_argument("--hold", type=float, default=5, help="seconds to show each part C frame")
    a = ap.parse_args()

    raw = open(a.psk_file).read().split()[0]
    psk = bytearray.fromhex(raw)
    del raw
    events = []
    with Context() as ctx:
        try:
            dev = ctx.connect(a.addr, a.port, device_id_from_instance(a.instance), psk)
        finally:
            psk[:] = bytes(32)
        with dev:
            dev.set_event_cb(lambda *ev: events.append(ev))
            info = dev.get_device_info(3000)
            cap = info.strips * info.leds * 4
            fmax = dev.frame_max_len()
            prev_mode = dev.get_mode(3000)[0]
            dev.set_mode(1, 3000)
            up0 = http_status(a.addr)["uptime_s"]
            print(f"device {info.strips} x {info.leds}: capacity {cap} bytes, frame_max_len {fmax},"
                  f" envelope {info.envelope}, uptime {up0}s")

            def counters():
                st = dev.get_status(3000)
                return st.pixel_frames_dropped, http_status(a.addr)["shieldnet"]["frames"]

            def check(name, ok, detail):
                print(f"  {'PASS' if ok else 'FAIL'}  {name}: {detail}")
                if not ok:
                    FAILS.append(name)

            def push(px, frame_no):
                for _ in range(200):
                    if dev.push_frame(frame_no, px):
                        return
                    time.sleep(0.005)
                raise RuntimeError("frame slot stayed busy")

            print("A. through push_frame (client checks)")
            for name, n in [("capacity + 4 bytes", cap + 4), ("frame_max_len + 4", fmax + 4),
                            ("empty", 0), ("not a multiple of 4 (4097)", 4097),
                            ("twice the capacity", cap * 2)]:
                d0, f0 = counters()
                try:
                    dev.push_frame(1, bytes(n))
                    time.sleep(0.3)
                    d1, f1 = counters()
                    check(name, False, f"accepted by the client (board: dropped +{d1 - d0}, "
                                       f"shown +{f1 - f0})")
                except SncError as e:
                    time.sleep(0.3)
                    d1, f1 = counters()
                    check(name, d1 == d0 and f1 == f0,
                          f"refused by the client: {type(e).__name__} ({e}); nothing sent")

            print("B. raw PIXEL_FRAME past the client's checks (board checks)")
            cases = [
                ("buffer_length = capacity + 4", header(10, cap + 4) + bytes(cap + 4)),
                ("buffer_length = capacity + 1024 px", header(11, cap + 4096) + bytes(cap + 4096)),
                ("not a multiple of 4 (6 bytes)", header(12, 6) + bytes(6)),
                ("zero pixels", header(13, 0)),
                ("negative buffer_length", header(14, -4) + bytes(16)),
                ("header claims more than sent", header(15, cap) + bytes(cap // 2)),
                ("header claims less than sent", header(16, 64) + bytes(cap)),
                ("shorter than the header", bytes(20)),
                ("bigger than the envelope", header(17, 20000) + bytes(20000)),
            ]
            for name, body in cases:
                d0, f0 = counters()
                ev0 = len(events)
                up_before = http_status(a.addr)["uptime_s"]
                try:
                    dev.request(lib.SLED_CMD_PIXEL_FRAME if hasattr(lib, "SLED_CMD_PIXEL_FRAME")
                                else 0, body, flags=lib.SNC_NO_REPLY)
                    sent = "sent"
                except SncError as e:
                    sent = f"client refused to send: {type(e).__name__} ({e})"
                time.sleep(0.5)
                try:
                    dev.ping(2000)
                    alive = True
                except SncError:
                    alive = False
                d1, f1 = counters()
                up = http_status(a.addr)["uptime_s"]
                newev = events[ev0:]
                if sent == "sent":
                    ok = d1 == d0 + 1 and f1 == f0 and up >= up_before
                    detail = f"{sent}; board dropped +{d1 - d0}, shown +{f1 - f0}"
                else:
                    ok = d1 == d0 and f1 == f0
                    detail = sent
                if newev:
                    detail += f"; events {newev}"
                detail += f"; session alive, uptime {up}s" if alive else "; SESSION DEAD"
                check(name, ok and alive, detail)

            print("C. truncated frames (valid, shorter than the strips)")
            n = info.strips * info.leds
            red = bytes([40, 0, 0, 0]) * n
            green_out0 = bytes([0, 40, 0, 0]) * info.leds
            blue_one = bytes([0, 0, 40, 0])
            d0, f0 = counters()
            push(red, 100)
            print(f"  all {n} LEDs red ... holding {a.hold:g}s")
            time.sleep(a.hold)
            push(green_out0, 101)
            print(f"  first {info.leds} pixels green: output 0 green, outputs 1-3 still red ..."
                  f" holding {a.hold:g}s")
            time.sleep(a.hold)
            push(blue_one, 102)
            print(f"  1 pixel blue: LED 0 of output 0 blue, the rest unchanged ... holding "
                  f"{a.hold:g}s")
            time.sleep(a.hold)
            d1, f1 = counters()
            check("truncated frames accepted", d1 == d0 and f1 - f0 == 3,
                  f"board dropped +{d1 - d0}, shown +{f1 - f0} (expected 0 and 3)")

            push(bytes(n * 4), 103)
            time.sleep(0.2)
            dev.set_mode(prev_mode, 3000)
            up1 = http_status(a.addr)["uptime_s"]
            check("no restart", up1 >= up0, f"uptime {up0}s -> {up1}s")

    print(f"\n{len(FAILS)} failed" + (": " + ", ".join(FAILS) if FAILS else ""))
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    main()
