#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 diskOS contributors
"""Measure how well each one-icon button's glyph is centred, from a host preview screenshot.

    DISKOS_PREVIEW_GLYPHS=1 ... (the preview logs "[glyph] cp=E3A1 box=x1,y1,x2,y2 ..." with the screenshot)
    tools/glyph_centre.py shot.png diskos_boot.log [--crop-dir DIR --prefix NAME] [--only E3A1,E037]

For every logged box: the ink is what differs from the box's own background (its most common colour, read inside
the box inset by 15 % so a round box's corners are left out), weighted by how far it is from that colour (0..1,
anti-aliased edges count in part). Prints the ink's weighted centroid and its bounding-box centre against the box's
centre (px; + = right / down). With --crop-dir, writes an 8x crop per box: the box centre in red, the centroid in green.
"""
import argparse
import re
import sys
from collections import Counter
from pathlib import Path

from PIL import Image, ImageDraw

LINE = re.compile(r"\[glyph\] cp=([0-9A-F]+) box=(-?\d+),(-?\d+),(-?\d+),(-?\d+) fg=(\w+) bg=(\w+) self=(\d)")


def measure(img, box):
    x1, y1, x2, y2 = box
    w, h = x2 - x1 + 1, y2 - y1 + 1
    ix, iy = int(w * 0.15), int(h * 0.15)
    px = img.load()
    pts = [(x, y) for y in range(y1 + iy, y2 - iy + 1) for x in range(x1 + ix, x2 - ix + 1)
           if 0 <= x < img.width and 0 <= y < img.height]
    if not pts:
        return None
    bg = Counter(px[x, y][:3] for x, y in pts).most_common(1)[0][0]
    dist = {p: sum((a - b) ** 2 for a, b in zip(px[p[0], p[1]][:3], bg)) ** 0.5 for p in pts}
    ds = sorted(dist.values())
    full = ds[int(len(ds) * 0.995)] if ds else 0
    if full < 24:
        return None                       # no ink (an empty or a hidden glyph)
    sw = sx = sy = 0.0
    xs, ys = [], []
    for (x, y), d in dist.items():
        wgt = min(1.0, d / full)
        if wgt < 0.08:
            continue
        sw += wgt
        sx += wgt * (x + 0.5)
        sy += wgt * (y + 0.5)
        if wgt >= 0.5:
            xs.append(x)
            ys.append(y)
    if not sw or not xs:
        return None
    cx, cy = (x1 + x2 + 1) / 2.0, (y1 + y2 + 1) / 2.0
    gx, gy = sx / sw, sy / sw
    bx, by = (min(xs) + max(xs) + 1) / 2.0, (min(ys) + max(ys) + 1) / 2.0
    return {"centre": (cx, cy), "centroid": (gx, gy), "bbox": (bx, by),
            "d_centroid": (gx - cx, gy - cy), "d_bbox": (bx - cx, by - cy)}


def crop(img, box, m, path, scale=8, pad=4):
    x1, y1, x2, y2 = box
    c = img.crop((x1 - pad, y1 - pad, x2 + pad + 1, y2 + pad + 1)).convert("RGBA")
    bgc = Image.new("RGBA", c.size, (0, 0, 0, 255))
    bgc.alpha_composite(c)
    big = bgc.resize((c.width * scale, c.height * scale), Image.NEAREST).convert("RGB")
    d = ImageDraw.Draw(big)
    def at(p):
        return ((p[0] - (x1 - pad)) * scale, (p[1] - (y1 - pad)) * scale)
    cx, cy = at(m["centre"])
    d.line([(cx, 0), (cx, big.height)], fill=(255, 40, 40), width=1)
    d.line([(0, cy), (big.width, cy)], fill=(255, 40, 40), width=1)
    gx, gy = at(m["centroid"])
    d.ellipse([gx - 5, gy - 5, gx + 5, gy + 5], outline=(40, 255, 80), width=2)
    d.rectangle([pad * scale, pad * scale, (pad + x2 - x1 + 1) * scale - 1, (pad + y2 - y1 + 1) * scale - 1],
                outline=(255, 200, 0), width=1)
    big.save(path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("png")
    ap.add_argument("log")
    ap.add_argument("--crop-dir")
    ap.add_argument("--prefix", default="glyph")
    ap.add_argument("--only")
    a = ap.parse_args()
    img = Image.open(a.png).convert("RGBA")
    only = set(a.only.upper().split(",")) if a.only else None
    seen = set()
    worst = 0.0
    for line in Path(a.log).read_text(errors="replace").splitlines():
        m = LINE.search(line)
        if not m:
            continue
        cp = m.group(1)
        box = tuple(int(v) for v in m.group(2, 3, 4, 5))
        if (cp, box) in seen or (only and cp not in only):
            continue
        seen.add((cp, box))
        r = measure(img, box)
        if not r:
            continue
        dc, db = r["d_centroid"], r["d_bbox"]
        worst = max(worst, abs(db[0]), abs(db[1]))
        print(f"U+{cp} box {box[0]},{box[1]} {box[2] - box[0] + 1}x{box[3] - box[1] + 1}: "
              f"ink box centre {db[0]:+.1f} x {db[1]:+.1f} y, centroid {dc[0]:+.1f} x {dc[1]:+.1f} y")
        if a.crop_dir:
            Path(a.crop_dir).mkdir(parents=True, exist_ok=True)
            crop(img, box, r, Path(a.crop_dir) / f"{a.prefix}-{cp.lower()}-{box[0]}-{box[1]}.png")
    print(f"worst ink box offset: {worst:.1f} px")


if __name__ == "__main__":
    sys.exit(main())
