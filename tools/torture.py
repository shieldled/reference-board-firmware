#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Torture test: stream full-size pixel frames to the board without end and watch it.

Every frame covers all outputs (strips x leds pixels, 4 bytes each) with fresh random
content, so nothing compresses. Every --report seconds it prints, and appends to the CSV
log, what was sent, what the device reports over ShieldNet (STATUS) and what it reports
over HTTP (/api/status: uptime, heap, LED refreshes and errors). A drop in uptime means
the board restarted. Session losses are reconnected and counted.

usage: SHIELDNET_PSK_FILE=psk.hex torture.py --addr 192.168.1.50 --instance <uuid>
       [--fps 25] [--duration 0] [--log torture.csv]
Needs: pip install pyshieldnet numpy
"""
import argparse
import csv
import json
import os
import sys
import time
import urllib.request

import numpy as np
from pyshieldnet.client import Context, device_id_from_instance
from pyshieldnet.errors import EAdmission, EIO, ESessionDead, SncError


def load_psk(path):
    with open(path, "rb") as f:
        raw = bytearray(f.read(200))
    try:
        digits = bytearray(c for c in raw if c not in b" \t\r\n")
        if len(digits) == 64:
            return bytearray.fromhex(digits.decode())
        if len(raw) == 32:
            return bytearray(raw)
        sys.exit(f"{path}: want 64 hex digits or 32 raw bytes")
    finally:
        raw[:] = bytes(len(raw))


def http_status(addr):
    try:
        with urllib.request.urlopen(f"http://{addr}/api/status", timeout=3) as r:
            return json.load(r)
    except Exception:
        return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--addr", required=True)
    ap.add_argument("--port", type=int, default=7700)
    ap.add_argument("--instance", required=True, help="mDNS instance UUID")
    ap.add_argument("--psk-file", default=os.environ.get("SHIELDNET_PSK_FILE"))
    ap.add_argument("--fps", type=float, default=25.0)
    ap.add_argument("--duration", type=float, default=0, help="seconds, 0 = until Ctrl+C")
    ap.add_argument("--report", type=float, default=10.0, help="seconds between reports")
    ap.add_argument("--log", default="torture.csv")
    ap.add_argument("--same-host", action="store_true", help="the device is an emulator here")
    a = ap.parse_args()
    if not a.psk_file:
        sys.exit("no PSK: --psk-file or SHIELDNET_PSK_FILE")

    did = device_id_from_instance(a.instance)
    psk = load_psk(a.psk_file)
    rng = np.random.default_rng()
    with Context() as ctx:
        try:
            dev = ctx.connect(a.addr, a.port, did, psk, same_host=a.same_host)
        finally:
            psk[:] = bytes(32)
        with dev:
            info = dev.get_device_info(5000)
            npx = info.strips * info.leds
            print(f"device: {info.strips} x {info.leds} {'RGBW' if info.bpp == 4 else 'RGB'}, "
                  f"envelope {info.envelope}, frame {npx * 4} bytes, {a.fps:g} fps", flush=True)
            prev_mode = dev.get_mode(5000)[0]
            if prev_mode != 1:
                dev.set_mode(1, 5000)

            new = not os.path.exists(a.log)
            logf = open(a.log, "a", newline="")
            log = csv.writer(logf)
            if new:
                log.writerow(["time", "elapsed_s", "sent", "busy", "reconnects", "fps",
                              "dev_frames", "dev_dropped", "dev_refresh_errors", "uptime_s",
                              "free_internal", "min_free_internal", "free_psram", "rssi",
                              "refreshes", "refresh_errors", "restarts"])

            period = 1.0 / a.fps
            t0 = time.monotonic()
            next_t = t0
            next_report = t0 + a.report
            sent = busy = reconnects = restarts = 0
            sent_at_report = 0
            last_uptime = None
            frame_no = 0
            try:
                while not a.duration or time.monotonic() - t0 < a.duration:
                    px = rng.integers(0, 256, npx * 4, dtype=np.uint8).tobytes()
                    try:
                        if dev.push_frame(frame_no, px):
                            sent += 1
                            frame_no += 1
                        else:
                            busy += 1
                    except ESessionDead:
                        print(f"[{time.strftime('%H:%M:%S')}] session lost; reconnecting",
                              flush=True)
                        while True:
                            try:
                                dev.reconnect()
                                dev.set_mode(1, 5000)
                                reconnects += 1
                                print(f"[{time.strftime('%H:%M:%S')}] reconnected", flush=True)
                                break
                            except (EAdmission, EIO, ESessionDead):
                                time.sleep(1)
                    now = time.monotonic()
                    if now >= next_report:
                        fps = (sent - sent_at_report) / (now - next_report + a.report)
                        sent_at_report = sent
                        next_report = now + a.report
                        try:
                            st = dev.get_status(2000)
                            ds = (st.frame_count, st.pixel_frames_dropped, st.led_refresh_errors)
                        except SncError:
                            ds = ("", "", "")
                        h = http_status(a.addr) or {}
                        up = h.get("uptime_s")
                        if up is not None and last_uptime is not None and up < last_uptime:
                            restarts += 1
                            print(f"[{time.strftime('%H:%M:%S')}] BOARD RESTARTED "
                                  f"(uptime {last_uptime} -> {up})", flush=True)
                        last_uptime = up if up is not None else last_uptime
                        leds = h.get("leds", {})
                        row = [time.strftime("%Y-%m-%d %H:%M:%S"), round(now - t0), sent, busy,
                               reconnects, round(fps, 1), *ds, up, h.get("free_internal"),
                               h.get("min_free_internal"), h.get("free_psram"), h.get("rssi"),
                               leds.get("refreshes"), leds.get("refresh_errors"), restarts]
                        log.writerow(row)
                        logf.flush()
                        print(f"[{row[0][11:]}] {row[1]:>6}s sent {sent} ({fps:.1f}/s) busy {busy}"
                              f" reconn {reconnects} | dev dropped {ds[1]} led_err {ds[2]} | "
                              f"up {up}s heap {h.get('free_internal')} "
                              f"(min {h.get('min_free_internal')}) rssi {h.get('rssi')} "
                              f"refresh_err {leds.get('refresh_errors')} restarts {restarts}",
                              flush=True)
                    next_t += period
                    delay = next_t - time.monotonic()
                    if delay > 0:
                        time.sleep(delay)
                    else:
                        next_t = time.monotonic()
            except KeyboardInterrupt:
                pass
            finally:
                try:
                    for _ in range(50):
                        if dev.push_frame(frame_no, bytes(npx * 4)):
                            break
                        time.sleep(0.01)
                    if prev_mode != 1:
                        dev.set_mode(prev_mode, 2000)
                except SncError:
                    pass
                logf.close()
                print(f"done: sent {sent}, busy {busy}, reconnects {reconnects}, "
                      f"restarts {restarts}", flush=True)


if __name__ == "__main__":
    main()
