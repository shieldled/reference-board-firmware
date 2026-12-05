#!/usr/bin/env python3
# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Generates the SVG diagrams for docs/frame-layout.md.

Usage: python3 docs/img/gen_diagrams.py [output dir]   (default: this directory)
"""
import os
import sys

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
os.makedirs(OUT, exist_ok=True)

SANS = "font-family='-apple-system,Segoe UI,Helvetica,Arial,sans-serif'"
MONO = "font-family='ui-monospace,SFMono-Regular,Menlo,Consolas,monospace'"

# palette
INK = "#1f2933"
MUTED = "#616e7c"
LINE = "#9aa5b1"
C = {
    "net": ("#e0ecff", "#2f6fdb"),
    "crypto": ("#efe6ff", "#7a4bd1"),
    "fb": ("#e3f6e8", "#2f9a52"),
    "dma": ("#fff0dc", "#d9822b"),
    "hw": ("#eceff3", "#52606d"),
    "pad": ("#f5f7fa", "#9aa5b1"),
}
LANE = ["#d64545", "#2f9a52", "#2f6fdb", "#d9822b"]


class Svg:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.p = []

    def add(self, s):
        self.p.append(s)

    def rect(self, x, y, w, h, fill, stroke, rx=6, sw=1.5, dash=None, extra=""):
        d = f" stroke-dasharray='{dash}'" if dash else ""
        self.add(f"<rect x='{x}' y='{y}' width='{w}' height='{h}' rx='{rx}' fill='{fill}' "
                 f"stroke='{stroke}' stroke-width='{sw}'{d} {extra}/>")

    def text(self, x, y, s, size=13, fill=INK, anchor="middle", weight="normal", mono=False,
             italic=False):
        f = MONO if mono else SANS
        st = " font-style='italic'" if italic else ""
        s = s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
        self.add(f"<text x='{x}' y='{y}' {f} font-size='{size}' fill='{fill}' "
                 f"text-anchor='{anchor}' font-weight='{weight}'{st}>{s}</text>")

    def line(self, x1, y1, x2, y2, stroke=LINE, sw=1.5, dash=None, arrow=False):
        d = f" stroke-dasharray='{dash}'" if dash else ""
        a = " marker-end='url(#arrow)'" if arrow else ""
        self.add(f"<line x1='{x1}' y1='{y1}' x2='{x2}' y2='{y2}' stroke='{stroke}' "
                 f"stroke-width='{sw}'{d}{a}/>")

    def path(self, d, stroke=LINE, sw=1.5, fill="none", arrow=False, dash=None):
        a = " marker-end='url(#arrow)'" if arrow else ""
        ds = f" stroke-dasharray='{dash}'" if dash else ""
        self.add(f"<path d='{d}' stroke='{stroke}' stroke-width='{sw}' fill='{fill}'{a}{ds}/>")

    def brace(self, x1, x2, y, label, up=True, size=12, fill=MUTED):
        """A square bracket under (or over) [x1, x2] with a label."""
        t = -6 if up else 6
        self.path(f"M{x1},{y} L{x1},{y + t} L{x2},{y + t} L{x2},{y}", stroke=LINE, sw=1.2)
        ly = y + t - 6 if up else y + t + 15
        self.text((x1 + x2) / 2, ly, label, size=size, fill=fill)

    def save(self, name):
        head = (f"<svg xmlns='http://www.w3.org/2000/svg' width='{self.w}' height='{self.h}' "
                f"viewBox='0 0 {self.w} {self.h}'>"
                "<defs><marker id='arrow' viewBox='0 0 10 10' refX='9' refY='5' "
                "markerWidth='7' markerHeight='7' orient='auto-start-reverse'>"
                f"<path d='M0,0 L10,5 L0,10 z' fill='{MUTED}'/></marker>"
                "<pattern id='hatch' width='8' height='8' patternUnits='userSpaceOnUse' "
                "patternTransform='rotate(45)'><rect width='8' height='8' fill='#f5f7fa'/>"
                "<line x1='0' y1='0' x2='0' y2='8' stroke='#cbd2d9' stroke-width='3'/>"
                "</pattern></defs>"
                f"<rect width='100%' height='100%' fill='#ffffff'/>")
        with open(os.path.join(OUT, name), "w") as f:
            f.write(head + "\n".join(self.p) + "</svg>\n")


def box(s, x, y, w, h, kind, title, lines=(), tag=None, dash=None):
    fill, stroke = C[kind]
    s.rect(x, y, w, h, fill, stroke, dash=dash)
    s.text(x + w / 2, y + 22, title, size=14, weight="bold")
    for i, l in enumerate(lines):
        s.text(x + w / 2, y + 42 + i * 17, l, size=12, fill=MUTED)
    if tag:
        tf, ts = {"PSRAM": C["fb"], "internal": C["net"], "hardware": C["hw"]}[tag]
        tw = 8 + 7 * len(tag)
        s.rect(x + w / 2 - tw / 2, y + h - 22, tw, 16, "#ffffff", ts, rx=8, sw=1)
        s.text(x + w / 2, y + h - 10, tag, size=10, fill=ts, weight="bold")


# ---------------------------------------------------------------- 1. pipeline
def pipeline():
    W, H = 1180, 560
    s = Svg(W, H)
    s.text(24, 32, "From the network to the data lines", size=18, weight="bold", anchor="start")
    bw, bh, gap = 140, 104, 24
    x0 = 24
    y1, y2 = 96, 392

    # task bands
    def band(x, w, y, label, kind):
        fill, stroke = C[kind]
        s.rect(x, y, w, bh + 44, "none", stroke, rx=10, sw=1, dash="4 4")
        s.text(x + 10, y + 16, label, size=11, fill=stroke, anchor="start", weight="bold")

    xs = [x0 + i * (bw + gap) for i in range(7)]
    band(xs[0] - 8, bw + 16, y1 - 28, "lwIP / Wi-Fi", "hw")
    band(xs[1] - 8, 2 * bw + gap + 16, y1 - 28, "sn_rx task", "net")
    band(xs[3] - 8, 4 * bw + 3 * gap + 16, y1 - 28, "sn_agent task", "crypto")

    row1 = [
        ("net", "Wi-Fi + lwIP", ["UDP pbufs", "mailbox: 64"], "PSRAM", None),
        ("net", "datagram", ["recvfrom", "2 KiB static"], "internal", None),
        ("net", "KCP", ["reorder, reassemble", "≤ 64 × 1356 B"], "PSRAM", None),
        ("crypto", "g_raw", ["sealed payload", "16 512 B"], "PSRAM", None),
        ("crypto", "g_dec", ["AEAD open", "16 512 B"], "PSRAM", None),
        ("crypto", "g_decomp", ["LZ4, if bit 31", "16 512 B"], "PSRAM", "5 4"),
        ("crypto", "frame_parse", ["28-byte header", "zero-copy"], None, None),
    ]
    for i, (k, t, l, tag, dash) in enumerate(row1):
        box(s, xs[i], y1, bw, bh, k, t, l, tag, dash)
        if i:
            s.line(xs[i] - gap + 2, y1 + bh / 2, xs[i] - 3, y1 + bh / 2, stroke=MUTED, arrow=True)
    # bypass for uncompressed
    s.path(f"M{xs[4] + bw / 2},{y1 + bh} C{xs[4] + bw / 2},{y1 + bh + 34} "
           f"{xs[6] + bw / 2 - 20},{y1 + bh + 34} {xs[6] + bw / 2 - 20},{y1 + bh + 3}",
           stroke=MUTED, arrow=True, dash="4 3")
    s.text(xs[5] + bw / 2, y1 + bh + 44, "not compressed", size=11, fill=MUTED, italic=True)

    # row 2 (right to left)
    xs2 = list(reversed(xs))
    band(xs2[0] - 8, bw + 16, y2 - 28, "s_fb_lock", "fb")
    band(xs2[2] - 8, 2 * bw + gap + 16, y2 - 28, "leds task", "fb")
    band(xs2[6] - 8, 3 * bw + 2 * gap + 16, y2 - 28, "hardware", "hw")
    row2 = [
        ("fb", "s_fb", ["frame buffer", "4 × 1024 × 4 B"], "PSRAM"),
        ("fb", "s_out", ["render copy", "4 × 1024 × 4 B"], "PSRAM"),
        ("dma", "encode", ["× brightness", "slot 1 of each bit"], None),
        ("dma", "DMA buffers", ["2 × 99 264 B", "(or 1 internal)"], "PSRAM"),
        ("hw", "GDMA", ["burst 64 B", "transfer-done ISR"], "hardware"),
        ("hw", "LCD_CAM i80", ["8-bit bus", "3.2 MHz"], "hardware"),
        ("hw", "GPIO 9–12", ["4 outputs", "OE on GPIO 13"], "hardware"),
    ]
    for i, (k, t, l, tag) in enumerate(row2):
        box(s, xs2[i], y2, bw, bh, k, t, l, tag)
        if i:
            s.line(xs2[i] + bw + gap - 2, y2 + bh / 2, xs2[i] + bw + 3, y2 + bh / 2,
                   stroke=MUTED, arrow=True)
    # frame_parse -> s_fb
    s.line(xs[6] + bw / 2, y1 + bh + 2, xs[6] + bw / 2, y2 - 32, stroke=MUTED, arrow=True)
    s.text(xs[6] + bw / 2 - 8, (y1 + bh + y2) / 2 + 4, "leds_publish", size=12, anchor="end",
           weight="bold")
    s.text(xs[6] + bw / 2 - 8, (y1 + bh + y2) / 2 + 20, "copy, demo off", size=11,
           anchor="end", fill=MUTED)
    # effects -> s_out
    ex = xs2[1]
    box(s, ex, 252, bw, 58, "fb", "effects_render", ["demo mode"])
    s.line(ex + bw / 2, 312, ex + bw / 2, y2 - 32, stroke=MUTED, arrow=True)
    s.text(xs2[0] - gap / 2, y2 + bh / 2 - 8, "copy", size=10, fill=MUTED)

    # legend
    ly = H - 22
    lx = 24
    for k, lab in [("net", "network"), ("crypto", "decryption"), ("fb", "pixels"),
                   ("dma", "bit stream"), ("hw", "peripherals")]:
        f, st = C[k]
        s.rect(lx, ly - 11, 14, 14, f, st, rx=3, sw=1.2)
        s.text(lx + 20, ly, lab, size=12, anchor="start", fill=MUTED)
        lx += 40 + 7 * len(lab)
    s.text(W - 24, ly, "dashed: skipped when the message is not compressed", size=12,
           anchor="end", fill=MUTED)
    s.save("frame-pipeline.svg")


# ---------------------------------------------------------------- 2. message
def message():
    W, H = 1180, 570
    s = Svg(W, H)
    s.text(24, 32, "A PIXEL_FRAME message (all fields big-endian)", size=18, weight="bold",
           anchor="start")

    # KCP segmentation row
    y = 72
    s.text(24, y - 10, "On the stream: one 16 448-byte message (full RGB frame) = 13 KCP segments",
           size=13, anchor="start", fill=MUTED)
    x, total = 24, W - 48
    seg = total * 1356 / 16448
    for i in range(13):
        w = seg if i < 12 else total - 12 * seg
        s.rect(x, y, w - 2, 30, C["net"][0], C["net"][1], rx=3, sw=1)
        if i < 12:
            s.text(x + w / 2, y + 20, f"seg {i}", size=11, fill=C["net"][1])
        x += w
    s.text(24, y + 48, "12 × 1356 B + 176 B · each segment: 1356 B payload + 44 B framing ≤ SN_WIRE_MTU 1400 → one UDP datagram",
           size=12, anchor="start", fill=MUTED)

    # message row
    y = 168
    s.text(24, y - 12, "The message", size=14, weight="bold", anchor="start")
    fields = [("Size", 4, "net"), ("OriginalSize", 4, "net"), ("MessageType", 4, "net"),
              ("MessageNum", 8, "net"), ("ciphertext  (N bytes)", None, "crypto"),
              ("tag", 16, "crypto")]
    widths = [110, 130, 130, 150, 0, 90]
    widths[4] = W - 48 - sum(widths)
    offs = ["0", "4", "8", "12", "20", "20+N"]
    x = 24
    xpos = []
    for (name, size, k), w, o in zip(fields, widths, offs):
        f, st = C[k]
        s.rect(x, y, w, 44, f, st, rx=0, sw=1.2)
        s.text(x + w / 2, y + 20, name, size=13, weight="bold")
        s.text(x + w / 2, y + 36, f"{size} B" if size else "XChaCha20", size=11, fill=MUTED)
        s.text(x + 3, y + 58, o, size=11, anchor="start", fill=MUTED, mono=True)
        xpos.append((x, w))
        x += w
    s.brace(24, xpos[3][0] + xpos[3][1], y - 2, "", up=True)
    s.text((24 + xpos[3][0] + xpos[3][1]) / 2, y - 14,
           "20-byte header = AEAD associated data", size=12, fill=MUTED)
    s.text(xpos[2][0] + xpos[2][1] / 2, y + 78, "kind 0x00:", size=11, fill=MUTED)
    s.text(xpos[2][0] + xpos[2][1] / 2, y + 92, "PIXEL_FRAME", size=11, fill=MUTED)
    s.text(xpos[2][0] + xpos[2][1] / 2, y + 106, "bit 31: LZ4", size=11, fill=MUTED)
    s.text(xpos[3][0] + xpos[3][1] / 2, y + 78, "AEAD nonce:", size=11, fill=MUTED)
    s.text(xpos[3][0] + xpos[3][1] / 2, y + 92, "0⁸ ‖ num ‖ 0⁸", size=11, fill=MUTED)
    s.text(xpos[5][0] + xpos[5][1] / 2, y + 78, "Poly1305", size=11, fill=MUTED)

    # projection to plaintext
    cx, cw = xpos[4]
    y2 = 340
    s.path(f"M{cx},{y + 44} L{cx},{y2 - 50} L24,{y2}", stroke=LINE, dash="4 3")
    s.path(f"M{cx + cw},{y + 44} L{cx + cw},{y2 - 50} L{W - 24},{y2}", stroke=LINE, dash="4 3")
    s.text((cx + cx + cw) / 2, y + 100, "open (g_raw → g_dec), then LZ4 into g_decomp if bit 31 is set",
           size=12, fill=MUTED, italic=True)

    s.text(24, y2 - 8, "", size=1)
    pf = [("FrameNumber", 8, "int64"), ("NotBefore", 8, "Unix ns"), ("NotAfter", 8, "Unix ns"),
          ("BufferLength", 4, "int32 = 4·P")]
    pw = [140, 140, 140, 140]
    x = 24
    for (name, size, sub), w, o in zip(pf, pw, ["0", "8", "16", "24"]):
        s.rect(x, y2, w, 44, C["crypto"][0], C["crypto"][1], rx=0, sw=1.2)
        s.text(x + w / 2, y2 + 20, name, size=13, weight="bold")
        s.text(x + w / 2, y2 + 36, f"{size} B · {sub}", size=11, fill=MUTED)
        s.text(x + 3, y2 + 58, o, size=11, anchor="start", fill=MUTED, mono=True)
        x += w
    s.text(x + 3, y2 + 58, "28", size=11, anchor="start", fill=MUTED, mono=True)
    s.brace(24, x, y2 + 64, "28-byte PIXEL_FRAME header (NotBefore/NotAfter ignored: no pts)",
            up=False)
    # pixels
    px0 = x
    pxw = W - 24 - px0
    s.rect(px0, y2, pxw, 44, C["fb"][0], C["fb"][1], rx=0, sw=1.2)
    s.text(px0 + pxw / 2, y2 + 20, "pixels: P × 4 bytes", size=13, weight="bold")
    s.text(px0 + pxw / 2, y2 + 36, "P ≤ 4 × N", size=11, fill=MUTED)

    # outputs under the pixel box
    y3 = y2 + 84
    ow = pxw / 4
    for i in range(4):
        s.rect(px0 + i * ow, y3, ow - 4, 44, "#ffffff", LANE[i], rx=4, sw=1.5)
        s.text(px0 + i * ow + ow / 2 - 2, y3 + 19, f"output {i}", size=12, weight="bold",
               fill=LANE[i])
        lab = ["0 … N−1", "N … 2N−1", "2N … 3N−1", "3N … 4N−1"][i]
        s.text(px0 + i * ow + ow / 2 - 2, y3 + 36, f"pixels {lab}", size=11, fill=MUTED)
    s.path(f"M{px0},{y2 + 44} L{px0},{y3}", stroke=LINE, dash="4 3")
    s.path(f"M{px0 + pxw},{y2 + 44} L{px0 + pxw},{y3}", stroke=LINE, dash="4 3")
    # one pixel
    y4 = y3 + 70
    s.text(24, y4 + 22, "each pixel:", size=12, anchor="start", fill=MUTED)
    x = 110
    for i, ch in enumerate("RGBW"):
        s.rect(x, y4, 46, 34, C["fb"][0], C["fb"][1], rx=0, sw=1.2)
        s.text(x + 23, y4 + 22, ch, size=14, weight="bold", fill=LANE[i] if ch != "W" else MUTED)
        x += 46
    s.text(x + 14, y4 + 22, "always 4 bytes, whatever the LED type; W is ignored on RGB strips",
           size=12, anchor="start", fill=MUTED)
    s.text(W - 24, H - 18,
           "Full frames: RGB 4 × 1024 → 16 384 B of pixels, 16 448 B message; "
           "RGBW 4 × 768 → 12 288 B, 12 352 B",
           size=12, fill=MUTED, anchor="end")
    s.save("frame-message.svg")


# ---------------------------------------------------------------- 3. frame buffer
def framebuffer():
    W, H = 1180, 470
    s = Svg(W, H)
    s.text(24, 32, "Frame buffer s_fb (and s_out): 4 rows × 1024 pixels × 4 bytes = 16 384 B",
           size=18, weight="bold", anchor="start")
    # wire pixels
    y0 = 70
    x0, xw = 110, W - 110 - 24
    s.text(24, y0 + 21, "frame", size=13, anchor="start", weight="bold")
    n_frac = 0.62  # N relative to 1024, for the drawing
    used = xw * n_frac
    seg = xw / 4
    for i in range(4):
        s.rect(x0 + i * seg, y0, seg - 3, 32, "#ffffff", LANE[i], rx=4, sw=1.5)
        lab = ["0 … N−1", "N … 2N−1", "2N … 3N−1", "3N … 4N−1"][i]
        s.text(x0 + i * seg + seg / 2, y0 + 21, f"pixels {lab}", size=12, fill=LANE[i],
               weight="bold")
    # rows
    ry = 180
    rh = 40
    rg = 22
    for i in range(4):
        y = ry + i * (rh + rg)
        s.text(24, y + 17, f"output {i}", size=13, anchor="start", weight="bold", fill=LANE[i])
        s.text(24, y + 33, f"0x{i * 0x1000:04X}", size=12, anchor="start", fill=MUTED, mono=True)
        s.rect(x0, y, used, rh, C["fb"][0], LANE[i], rx=0, sw=1.5)
        s.rect(x0 + used, y, xw - used, rh, "url(#hatch)", LINE, rx=0, sw=1)
        # cells hint
        for c in range(1, 12):
            cx = x0 + c * 30
            s.line(cx, y, cx, y + rh, stroke=LANE[i], sw=0.6)
        s.text(x0 + 15, y + 25, "0", size=11, mono=True)
        s.text(x0 + 45, y + 25, "1", size=11, mono=True)
        lab = ["0 … N−1", "N … 2N−1", "2N … 3N−1", "3N … 4N−1"][i]
        s.text(x0 + 360 + 10, y + 25, f"frame pixels {lab}  →  LEDs 0 … N−1", size=12,
               fill=LANE[i], anchor="start", weight="bold")
        s.text(x0 + used + (xw - used) / 2, y + 25, "N … 1023: not sent", size=12, fill=MUTED)
    s.text(x0 + xw / 2, 136, "the frame is cut every N pixels: block s goes to row s (same colour)",
           size=13, fill=MUTED)
    s.text(x0 + used, ry - 8, "N", size=12, weight="bold", mono=True)
    s.line(x0 + used, ry - 4, x0 + used, ry + 4 * (rh + rg) - rg + 4, stroke=INK, sw=1, dash="2 2")
    s.text(x0 + xw, ry - 8, "1024", size=12, weight="bold", mono=True, anchor="end")
    # cell detail
    y = ry + 4 * (rh + rg) + 6
    s.text(x0, y + 22, "each cell:", size=12, anchor="start", fill=MUTED)
    cx = x0 + 70
    for i, ch in enumerate("RGBW"):
        s.rect(cx + i * 36, y + 4, 36, 26, "#ffffff", LINE, rx=0, sw=1)
        s.text(cx + i * 36 + 18, y + 22, ch, size=13, weight="bold",
               fill=LANE[i] if ch != "W" else MUTED)
        s.text(cx + i * 36 + 18, y + 44, f"+{i}", size=11, fill=MUTED, mono=True)
    s.text(cx + 170, y + 22,
           "pixel j of the frame → s_fb[(j / N)·1024 + j % N], at byte offset ((j / N)·1024 + j % N)·4"
           "   ·   stride 1024 whatever N   ·   stored unscaled",
           size=12, anchor="start", fill=MUTED)
    s.save("frame-buffer.svg")


# ---------------------------------------------------------------- 4. one bit
def bitslots():
    W, H = 1180, 470
    s = Svg(W, H)
    s.text(24, 32, "One WS281x bit = 4 bytes on the 8-bit bus (312.5 ns each)", size=18,
           weight="bold", anchor="start")
    x0, sw_ = 200, 110  # slot width
    y0 = 70
    masks = [0x5, 0xA]
    # byte row
    s.text(24, y0 + 26, "bytes", size=13, anchor="start", weight="bold")
    for b in range(2):
        for k in range(4):
            x = x0 + (b * 4 + k) * sw_
            val = [0x0F, masks[b], 0, 0][k]
            kind = "dma" if k == 1 else "pad"
            f, st = C[kind]
            s.rect(x, y0, sw_ - 2, 40, f, st, rx=0, sw=1.2)
            s.text(x + sw_ / 2, y0 + 25, f"0x{val:02X}", size=14, mono=True, weight="bold")
            s.text(x + sw_ / 2, y0 + 56, ["slot 0", "slot 1: mask", "slot 2", "slot 3"][k],
                   size=11, fill=MUTED)
    for b in range(2):
        s.brace(x0 + b * 4 * sw_, x0 + (b + 1) * 4 * sw_ - 2, y0 - 2, f"bit k{'+1' if b else ''}",
                up=True)
    # waveforms
    wy = 170
    lh = 54
    for lane in range(4):
        y = wy + lane * lh
        s.text(24, y + 22, f"D{lane} · GPIO {9 + lane}", size=13, anchor="start",
               weight="bold", fill=LANE[lane])
        s.text(24, y + 38, f"output {lane}", size=11, anchor="start", fill=MUTED)
        hi, lo = y + 6, y + 36
        d = f"M{x0},{lo}"
        bits = []
        for b in range(2):
            for k in range(4):
                val = [0x0F, masks[b], 0, 0][k]
                level = (val >> lane) & 1
                bits.append(level)
        cur = lo
        x = x0
        for lvl in bits:
            ny = hi if lvl else lo
            d += f" L{x},{ny} L{x + sw_},{ny}"
            x += sw_
        s.path(d, stroke=LANE[lane], sw=2.2)
        for b in range(2):
            bit = (masks[b] >> lane) & 1
            s.text(x0 + b * 4 * sw_ + 3.5 * sw_, y + 30, f"data {bit}", size=12,
                   fill=LANE[lane], weight="bold")
    # time axis
    ay = wy + 4 * lh + 6
    s.line(x0, ay, x0 + 8 * sw_, ay, stroke=MUTED, sw=1)
    for t in range(9):
        x = x0 + t * sw_
        s.line(x, ay - 4, x, ay + 4, stroke=MUTED, sw=1)
        ns = t * 312.5
        lab = f"{ns:g}" if t % 2 == 0 else ""
        s.text(x, ay + 18, lab, size=11, fill=MUTED, mono=True)
    s.text(x0 + 8 * sw_ + 26, ay + 18, "ns", size=11, fill=MUTED, anchor="start")
    for t in range(9):
        s.line(x0 + t * sw_, wy - 4, x0 + t * sw_, ay, stroke="#e4e7eb", sw=1)
    s.text(W - 24, H - 16,
           "0 → 312 ns high, 938 ns low   ·   1 → 625 ns high, 625 ns low   ·   "
           "template bytes (grey) written once, encode rewrites slot 1",
           size=12, fill=MUTED, anchor="end")
    s.save("frame-bit.svg")


# ---------------------------------------------------------------- 5. DMA buffer
def dmabuf():
    W, H = 1180, 500
    s = Svg(W, H)
    s.text(24, 32, "DMA buffer: N LEDs × bpp × 8 bits × 4 bytes, then the latch", size=18,
           weight="bold", anchor="start")
    # whole buffer
    y = 78
    x0, xw = 24, W - 48
    parts = [("LED 0", 120, "dma"), ("LED 1", 120, "dma"), ("LED 2", 120, "dma"),
             ("…", 220, "dma"), ("LED N−1", 120, "dma"), ("latch: 960 × 0x00", 300, "pad"),
             ("pad", 0, "pad")]
    parts[-1] = ("pad", xw - sum(p[1] for p in parts[:-1]), "pad")
    x = x0
    pos = []
    for name, w, k in parts:
        f, st = C[k]
        s.rect(x, y, w, 40, f, st, rx=0, sw=1.2)
        s.text(x + w / 2, y + 25, name, size=13, weight="bold" if name != "…" else "normal")
        pos.append((x, w))
        x += w
    s.text(x0 + 2, y + 56, "0", size=11, anchor="start", fill=MUTED, mono=True)
    s.text(pos[1][0] + 2, y + 56, "96", size=11, anchor="start", fill=MUTED, mono=True)
    s.text(pos[2][0] + 2, y + 56, "192", size=11, anchor="start", fill=MUTED, mono=True)
    s.text(pos[5][0] + 2, y + 56, "4·bits", size=11, anchor="start", fill=MUTED, mono=True)
    s.text(x0 + xw - 2, y + 56, "len", size=11, anchor="end", fill=MUTED, mono=True)
    s.brace(pos[5][0], pos[5][0] + pos[5][1], y - 2, "300 µs low on every line", up=True)
    s.brace(pos[6][0], x0 + xw, y - 2, "→ 64 B", up=True)
    s.brace(x0, pos[5][0], y - 2, "bit stream: bits = N × 24 (RGB) or N × 32 (RGBW)", up=True)
    s.text(40, y + 76, "len = align64(4 × bits + 960), max 99 264 B", size=12,
           anchor="start", fill=MUTED, mono=True)

    # LED 0 zoom (RGB)
    y2 = 210
    lx, lw = pos[0]
    s.path(f"M{lx},{y + 40} L{x0},{y2}", stroke=LINE, dash="4 3")
    s.path(f"M{lx + lw},{y + 40} L{x0 + xw},{y2}", stroke=LINE, dash="4 3")
    chan = [("G", 1), ("R", 0), ("B", 2)]
    cw = xw / 3
    for ci, (name, idx) in enumerate(chan):
        cx = x0 + ci * cw
        s.rect(cx, y2, cw - 2, 40, C["dma"][0], LANE[idx], rx=0, sw=1.5)
        s.text(cx + cw / 2, y2 + 25, f"{name}: 8 bits × 4 B = 32 B", size=13, weight="bold",
               fill=LANE[idx])
        s.text(cx + 2, y2 + 56, str(ci * 32), size=11, anchor="start", fill=MUTED, mono=True)
    s.text(W - 24, y2 + 74, "RGB: G, R, B · RGBW: G, R, B, W (bpp 4, 128 B per LED)", size=12,
           anchor="end", fill=MUTED)

    # G zoom: 8 bits
    y3 = 340
    gx, gw = x0, cw - 2
    s.path(f"M{gx},{y2 + 40} L{x0},{y3}", stroke=LINE, dash="4 3")
    s.path(f"M{gx + gw},{y2 + 40} L{x0 + xw},{y3}", stroke=LINE, dash="4 3")
    bw = xw / 8
    for b in range(8):
        bx = x0 + b * bw
        for k in range(4):
            sx = bx + k * bw / 4
            kind = "dma" if k == 1 else "pad"
            f, st = C[kind]
            s.rect(sx, y3, bw / 4 - 1, 40, f, st, rx=0, sw=1)
            lab = ["0F", "m", "00", "00"][k]
            s.text(sx + bw / 8, y3 + 25, lab, size=12, mono=True,
                   weight="bold" if k == 1 else "normal",
                   fill=INK if k == 1 else MUTED)
        s.text(bx + bw / 2, y3 - 8, f"G{7 - b}", size=12, weight="bold", fill=LANE[1])
        s.text(bx + bw / 4 + bw / 8, y3 + 56, f"{b * 4 + 1}", size=11, fill=MUTED, mono=True)
    s.text(x0, H - 30,
           "bit k = (i·bpp + c)·8 + (7 − b)  ·  slot 1 at 4k + 1  ·  "
           "mask bit s = bit b of (s_out[s·1024 + i][ch] × (brightness + 1)) >> 8",
           size=13, anchor="start", mono=True)
    s.text(x0, H - 12, "i = LED, c = wire channel (0 G, 1 R, 2 B, 3 W), b = bit (7 = MSB), "
           "s = output · numbers under the bits: byte offset of slot 1", size=12, anchor="start", fill=MUTED)
    s.save("frame-dma-buffer.svg")


# ---------------------------------------------------------------- 6. timeline
def timeline():
    W, H = 1180, 400
    s = Svg(W, H)
    s.text(24, 32, "Buffers and transfers (not to scale)", size=18, weight="bold",
           anchor="start")
    x0 = 200
    unit = 70  # wire time = 4 units

    def row(y, label, sub):
        s.text(24, y + 20, label, size=13, anchor="start", weight="bold")
        s.text(24, y + 36, sub, size=11, anchor="start", fill=MUTED)
        s.line(x0, y + 40, W - 24, y + 40, stroke="#e4e7eb", sw=1)

    def blk(x, y, w, text, kind, h=30):
        f, st = C[kind]
        s.rect(x, y + 4, w, h, f, st, rx=4, sw=1.2)
        s.text(x + w / 2, y + 24, text, size=12, weight="bold")

    # NBUF = 2
    s.text(x0, 66, "Two buffers in PSRAM (default): encode overlaps the transfer",
           size=14, weight="bold", anchor="start", fill=C["dma"][1])
    y = 78
    row(y, "leds task", "encode")
    row(y + 46, "GDMA → strips", "on the wire")
    enc = 0.8
    names = ["A", "B", "A", "B", "A", "B"]
    for i in range(6):
        es = 0.0 if i == 0 else enc + (i - 1) * 4  # buffer free once transfer i-2 is done
        ws = enc + i * 4
        if x0 + (es + enc) * unit <= W - 24:
            blk(x0 + es * unit, y, enc * unit, names[i], "fb")
        if x0 + (ws + 4) * unit <= W - 24:
            blk(x0 + ws * unit, y + 46, 4 * unit - 4, f"buffer {names[i]}: 30.7 ms + latch", "dma")
    s.text(W - 24, y + 106, "the next frame is ready when the wire frees up: ≈ 32 fps at full length",
           size=12, anchor="end", fill=MUTED)

    # NBUF = 1
    y = 238
    s.text(x0, y - 12, "One buffer in internal RAM (CONFIG_FW_LED_DMA_INTERNAL): encode waits",
           size=14, weight="bold", anchor="start", fill=C["net"][1])
    row(y, "leds task", "encode")
    row(y + 46, "GDMA → strips", "on the wire")
    t = 0.0
    while True:
        if x0 + (t + enc + 4) * unit > W - 24:
            break
        blk(x0 + t * unit, y, enc * unit, "A", "fb")
        blk(x0 + (t + enc) * unit, y + 46, 4 * unit - 4, "buffer A: 30.7 ms + latch", "dma")
        t += enc + 4
    s.text(W - 24, y + 106, "≈ 28 fps at full length; no glitch when a flash write stalls PSRAM",
           size=12, anchor="end", fill=MUTED)
    s.save("frame-timeline.svg")


pipeline()
message()
framebuffer()
bitslots()
dmabuf()
timeline()
