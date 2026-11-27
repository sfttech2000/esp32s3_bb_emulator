#!/usr/bin/env python3
"""Shop logo for the start screen: the sfttech2000 logo (white paper) made fit a black screen.

    python tools/make_logo.py <sfttech2000_logo.png> assets/logo.png

The navy ink becomes bright blue, the white paper black; the white </> inside the chip stays white.
src/logo_png.h is then made with: python tools/make_logo.py --header assets/logo.png src/logo_png.h
"""
import sys
from PIL import Image

NAVY, BRIGHT = (9, 50, 121), (52, 120, 246)


def navyish(p):
    return p[2] > 90 and p[0] < 60 and p[1] < 90


def make(src, dst, height=150):
    im = Image.open(src).convert("RGB")
    W, H = im.size
    px = im.load()
    pts = [(x, y) for y in range(H // 4, H * 2 // 3, 3) for x in range(0, W, 3) if navyish(px[x, y])]
    x0, y0 = min(p[0] for p in pts), min(p[1] for p in pts)
    x1, y1 = max(p[0] for p in pts), max(p[1] for p in pts)
    inset = (x1 - x0) // 8                      # the chip's rounded corners count as paper
    chip = (x0 + inset, y0 + inset, x1 - inset, y1 - inset)
    out = Image.new("RGB", (W, H))
    o = out.load()
    for y in range(H):
        for x in range(W):
            r, g, b = px[x, y]
            if chip[0] <= x <= chip[2] and chip[1] <= y <= chip[3]:
                t = max(0.0, min(1.0, (255 - r) / (255 - NAVY[0])))
                o[x, y] = tuple(round(255 * (1 - t) + c * t) for c in BRIGHT)
                continue
            a = (255 - min(r, g, b)) / 255.0     # ink over the white paper
            if a < 0.03:
                continue
            pure = [max(0, min(255, (c - 255 * (1 - a)) / a)) for c in (r, g, b)]
            if navyish(pure):
                pure = BRIGHT
            o[x, y] = tuple(round(c * a) for c in pure)
    box = out.convert("L").point(lambda v: 255 if v > 30 else 0).getbbox()
    pad = 10
    out = out.crop((max(0, box[0] - pad), max(0, box[1] - pad), min(W, box[2] + pad), min(H, box[3] + pad)))
    out = out.resize((round(out.width * height / out.height), height), Image.LANCZOS)
    out.save(dst, optimize=True)


def header(png, dst):
    data = open(png, "rb").read()
    lines = ["// Made by tools/make_logo.py from assets/logo.png: do not edit.", "#pragma once", "#include <stdint.h>",
             "static const uint8_t LOGO_PNG[%d] = {" % len(data)]
    for i in range(0, len(data), 20):
        lines.append("  " + ", ".join("0x%02x" % b for b in data[i:i + 20]) + ",")
    lines.append("};")
    open(dst, "w").write("\n".join(lines) + "\n")


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "--header":
        header(sys.argv[2], sys.argv[3])
    elif len(sys.argv) == 3:
        make(sys.argv[1], sys.argv[2])
    else:
        sys.exit(__doc__)
