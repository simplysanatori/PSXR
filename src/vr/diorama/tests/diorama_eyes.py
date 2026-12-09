#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""PSXR diorama: reads xrmock's dump of the Diorama's projection swapchain (both eyes side by side)
of the synthetic layer core (diorama_test_core.cpp) and prints numbers:

  - each eye's picture: where it is (the bounding box of what is drawn);
  - disparity per band (pixels the right eye's picture is moved against the left eye's): the HUD
    band, the sun (backdrop), the hills (far plane), the ground (near plane); a layer farther back
    has a larger disparity than one in front, the HUD's is the screen plane's;
  - edge gaps: nothing drawn in the outer 8% of each side (Stereo Screen's Edge Fill);
  - slits: pixels with nothing drawn (alpha 0) inside each eye's picture, where a near layer's edge
    lets the eye see past it into the hole the game left (FillHidden fills them);
  - with --against OTHER.png (same scene, another setting): pixels that got darker by 8% or more
    (shadows) and the mean change.

  diorama_eyes.py DUMP.png [--against OTHER.png] [--crop OUT.png]
Python with Pillow; a desktop tool only.
"""

import argparse
import sys

from PIL import Image


def load(path):
    im = Image.open(path).convert("RGBA")
    w, h = im.size
    return im, w, h


def eye_box(px, x0, x1, h):
    """Bounding box of alpha > 0 in columns x0..x1."""
    minx, miny, maxx, maxy = x1, h, x0 - 1, -1
    for y in range(h):
        for x in range(x0, x1):
            if px[x, y][3] > 0:
                if x < minx:
                    minx = x
                if x > maxx:
                    maxx = x
                if y < miny:
                    miny = y
                if y > maxy:
                    maxy = y
    return minx, miny, maxx, maxy


def lum(c):
    return 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2]


def disparity(px, eye_w, rows, xr, centre=0, search=80):
    """Shift s (right eye x = left eye x + s - eye_w) minimising the mean abs luminance difference,
    within `search` of `centre`, then to a tenth of a pixel from the parabola through the best three."""
    best, best_s = None, 0
    errs = {}
    for s in range(centre - search, centre + search + 1):
        total, n = 0.0, 0
        for y in rows:
            for x in range(xr[0], xr[1], 2):
                xl = x
                xr_ = x + s + eye_w
                if xr_ < eye_w or xr_ >= 2 * eye_w:
                    continue
                a = px[xl, y]
                b = px[xr_, y]
                if a[3] == 0 or b[3] == 0:
                    continue
                total += abs(lum(a) - lum(b))
                n += 1
        if n > 50:
            m = total / n
            errs[s] = m
            if best is None or m < best:
                best, best_s = m, s
    a, b, c = errs.get(best_s - 1), best, errs.get(best_s + 1)
    sub = float(best_s)
    if a is not None and c is not None and (a - 2 * b + c) > 1e-9:
        sub = best_s + 0.5 * (a - c) / (a - 2 * b + c)
    return sub, best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dump")
    ap.add_argument("--against")
    ap.add_argument("--crop")
    args = ap.parse_args()
    im, w, h = load(args.dump)
    px = im.load()
    eye_w = w // 2
    boxes = [eye_box(px, 0, eye_w, h), eye_box(px, eye_w, w, h)]
    for e, b in enumerate(boxes):
        print("eye %d: picture %d,%d .. %d,%d (%dx%d)" % (e, b[0], b[1], b[2], b[3], b[2] - b[0] + 1, b[3] - b[1] + 1))
    lx0, ly0, lx1, ly1 = boxes[0]
    bh = ly1 - ly0 + 1
    bw = lx1 - lx0 + 1

    def rows(f0, f1):
        return range(ly0 + int(f0 * bh), ly0 + int(f1 * bh))

    def cols(f0, f1):
        return (lx0 + int(f0 * bw), lx0 + int(f1 * bw))

    # Console rows / columns of the test core's scene (320x240), and how far from the HUD's
    # disparity to look (in console pixels): the sun and the hills' outline against the sky (the
    # sky's gradient is the same along a row, so only the outline counts), the ground's bricks
    # repeat every 16 console pixels, so it is looked for within 7.
    bands = [
        ("HUD (score)", rows(9 / 240, 17 / 240), cols(8 / 320, 130 / 320), 0),
        ("backdrop (sun)", rows(32 / 240, 68 / 240), cols(222 / 320, 278 / 320), 24),
        ("far plane (hills)", rows(104 / 240, 146 / 240), cols(4 / 320, 316 / 320), 24),
        ("near plane (ground)", rows(204 / 240, 220 / 240), cols(60 / 320, 300 / 320), 7),
    ]
    # The HUD (on the screen) first, the rest near it: the bricks repeat every 16 console pixels.
    hud_s = None
    for name, r, c, reach in bands:
        if hud_s is None:
            s, err = disparity(px, eye_w, r, c)
            hud_s = int(round(s))
        else:
            s, err = disparity(px, eye_w, r, c, centre=hud_s, search=max(6, reach * bw // 320))
        print("disparity %-20s %+7.1f px, %+6.1f against the HUD (mean abs diff %.1f)"
              % (name, s, s - hud_s if name != bands[0][0] else 0.0, err if err is not None else -1))

    for e, (x0, y0, x1, y1) in enumerate(boxes):
        # 2% in from the picture's edge: the frame's own edge is not a slit.
        mx = max(2, (x1 - x0) // 50)
        my = max(2, (y1 - y0) // 50)
        holes = 0
        total = 0
        for y in range(y0 + my, y1 - my):
            for x in range(x0 + mx, x1 - mx):
                total += 1
                if px[x, y][3] == 0:
                    holes += 1
        print("eye %d: slits %d of %d pixels (%.3f%%)" % (e, holes, total, 100.0 * holes / max(total, 1)))

    for e, (x0, y0, x1, y1) in enumerate(boxes):
        # Edge gaps (Stereo Screen's Edge Fill): nothing drawn in the outer 8% of the picture on
        # each side, where a moved layer leaves a strip.
        side = max(1, (x1 - x0) * 8 // 100)
        left = right = 0
        for y in range(y0, y1 + 1):
            for x in range(x0, x0 + side):
                left += px[x, y][3] == 0
            for x in range(x1 - side + 1, x1 + 1):
                right += px[x, y][3] == 0
        print("eye %d: edge gaps left %d, right %d pixels" % (e, left, right))

    if args.against:
        other, ow, oh = load(args.against)
        opx = other.load()
        if (ow, oh) != (w, h):
            print("against: sizes differ")
            return 1
        darker = 0
        count = 0
        delta = 0.0
        x0, y0, x1, y1 = boxes[0]
        for y in range(y0, y1):
            for x in range(x0, x1):
                a, b = px[x, y], opx[x, y]
                if a[3] == 0 or b[3] == 0:
                    continue
                la, lb = lum(a), lum(b)
                count += 1
                delta += la - lb
                if lb > 8 and la < lb * 0.92:
                    darker += 1
        print("against %s: left eye, %d of %d pixels 8%%+ darker here (%.2f%%), mean luminance change %+.2f"
              % (args.against, darker, count, 100.0 * darker / max(count, 1), delta / max(count, 1)))

    if args.crop:
        pad = 8
        crops = []
        for (x0, y0, x1, y1) in boxes:
            crops.append(im.crop((x0 - pad, y0 - pad, x1 + pad, y1 + pad)))
        cw = sum(c.size[0] for c in crops) + 8
        ch = max(c.size[1] for c in crops)
        out = Image.new("RGBA", (cw, ch), (24, 24, 24, 255))
        x = 0
        for c in crops:
            out.alpha_composite(c, (x, 0))
            x += c.size[0] + 8
        out.save(args.crop)
    return 0


if __name__ == "__main__":
    sys.exit(main())
