#!/usr/bin/env python3
"""
gen_logo.py - the VST3 editor's logo bitmaps, one per color theme, from the black-on-white
logo (reference/midi-ranger-logo.JPG):

    tools/gen_logo.py reference/midi-ranger-logo.JPG src/platform/vst3/resource

writes logo-amber.png and logo-ice.png: the logo's ink in the theme's color with a soft
glow around it, on transparent. macOS only (sips decodes the JPG); no Python packages. The
PNGs are checked in, so the build doesn't need this: run it again if the logo changes.
"""
import os
import struct
import subprocess
import sys
import tempfile
import zlib

SIZE = 600   # px, the longer side of the ink before the glow margin (drawn at <= 300 pt: 2x)
GLOW_R = 9   # box blur radius (3 passes ~ a gaussian of sigma ~ 9 px)
PAD = 3 * GLOW_R

THEMES = {
    # name: (ink, glow, glow strength)
    "amber": ((250, 214, 160), (255, 128, 24), 0.95),
    "ice": ((196, 244, 255), (40, 190, 255), 0.95),
}


def read_bmp(path):
    with open(path, "rb") as f:
        data = f.read()
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    assert bpp in (24, 32), "unexpected BMP depth %d" % bpp
    top_down = h < 0
    h = abs(h)
    stride = (w * bpp // 8 + 3) & ~3
    lum = []
    for y in range(h):
        row = off + stride * (y if top_down else h - 1 - y)
        line = []
        for x in range(w):
            b, g, r = data[row + x * bpp // 8: row + x * bpp // 8 + 3]
            line.append((r * 299 + g * 587 + b * 114) // 1000)
        lum.append(line)
    return w, h, lum


def box_blur(img, w, h, r):
    """One horizontal + vertical box blur pass (running sums)."""
    tmp = [[0.0] * w for _ in range(h)]
    n = 2 * r + 1
    for y in range(h):
        row, s = img[y], 0.0
        for x in range(-r, r + 1):
            s += row[min(max(x, 0), w - 1)]
        out = tmp[y]
        for x in range(w):
            out[x] = s / n
            s += row[min(x + r + 1, w - 1)] - row[max(x - r, 0)]
    res = [[0.0] * w for _ in range(h)]
    for x in range(w):
        s = 0.0
        for y in range(-r, r + 1):
            s += tmp[min(max(y, 0), h - 1)][x]
        for y in range(h):
            res[y][x] = s / n
            s += tmp[min(y + r + 1, h - 1)][x] - tmp[max(y - r, 0)][x]
    return res


def write_png(path, w, h, rgba_rows):
    raw = b"".join(b"\x00" + bytes(row) for row in rgba_rows)
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, out_dir = sys.argv[1], sys.argv[2]
    with tempfile.TemporaryDirectory() as tmp:
        bmp = os.path.join(tmp, "logo.bmp")
        subprocess.run(["sips", "-s", "format", "bmp", "-Z", str(SIZE * 13 // 10), src, "--out", bmp],
                       check=True, stdout=subprocess.DEVNULL)
        w, h, lum = read_bmp(bmp)
    # ink: black = 1, white = 0, JPEG noise near white cut off
    ink = [[min(1.0, max(0.0, (215 - v) / 170.0)) for v in row] for row in lum]
    ys = [y for y in range(h) if max(ink[y]) > 0.3]
    xs = [x for x in range(w) if max(ink[y][x] for y in ys) > 0.3]
    x0, x1, y0, y1 = xs[0], xs[-1] + 1, ys[0], ys[-1] + 1
    cw, ch = x1 - x0 + 2 * PAD, y1 - y0 + 2 * PAD
    mask = [[0.0] * cw for _ in range(ch)]
    for y in range(y0, y1):
        mask[y - y0 + PAD][PAD:PAD + x1 - x0] = ink[y][x0:x1]
    glow = mask
    for _ in range(3):
        glow = box_blur(glow, cw, ch, GLOW_R)
    for name, (fill, gcol, strength) in THEMES.items():
        rows = []
        for y in range(ch):
            row = bytearray()
            for x in range(cw):
                a = mask[y][x]
                g = min(1.0, glow[y][x] * 1.8) * strength * (1 - a)
                al = a + g
                if al <= 0.0:
                    row += b"\x00\x00\x00\x00"
                    continue
                c = [(fill[i] * a + gcol[i] * g) / al for i in range(3)]
                row += bytes([int(c[0] + 0.5), int(c[1] + 0.5), int(c[2] + 0.5), int(min(1.0, al) * 255 + 0.5)])
            rows.append(row)
        path = os.path.join(out_dir, "logo-%s.png" % name)
        write_png(path, cw, ch, rows)
        print("wrote %s (%dx%d)" % (path, cw, ch))


if __name__ == "__main__":
    main()
