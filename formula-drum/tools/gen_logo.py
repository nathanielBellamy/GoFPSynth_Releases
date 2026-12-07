#!/usr/bin/env python3
"""
gen_logo.py - the VST3 editor's logo bitmap and its speed stripes from formula-drum/images/logo.jpg.

    python3 -m venv build/artvenv && build/artvenv/bin/pip install pillow numpy
    build/artvenv/bin/python formula-drum/tools/gen_logo.py formula-drum/images/logo.jpg \
        formula-drum/vst3/resource/formula-drum-logo.png formula-drum/vst3/fd_stripes.h [debug.png]

The logo is drawn on a flat dark slate (45, 55, 64). That colour becomes transparent: alpha from
the distance to it (a steep ramp, so the tyres, outlines and the car's shadow, all dark and close
to the slate, stay solid), colour un-blended from it. The background is flat to the corners, so
no radial fade is needed.

The speed stripes around the car (the thin orange, slate-teal and cream streaks) go into
fd_stripes.h so the editor can make them react to the audio: each is a connected blob of
non-background pixels outside the car's outline (a polygon measured from the image), long and thin
(principal axis much longer than its width). Its ends come from the principal axis; the base is the
end further along the car's HEADING (lower left), the tip the other: the light runs back from the
car, up and to the right. REMOVE_NEAR's stripes are erased from the logo first. An optional fourth
argument writes a debug overlay (base: green dot, tip: red dot). The PNG and the header are checked in, so the build
doesn't need this.
"""
import sys

import numpy as np
from PIL import Image, ImageDraw

SIZE = 640  # drawn at about 320 pt: 2x for Retina
BG8 = np.array([45, 55, 64], np.float32)  # measured: the median of the image's flat corners
BG = BG8 / 255.0

# stripe detection runs at this resolution
WORK = 1024
# the car (body, wheels, wings, shadow), normalized: stripes are outside it
CAR_POLY = [(115, 560), (185, 490), (190, 430), (380, 420), (530, 340), (600, 300), (800, 310),
            (805, 380), (860, 390), (855, 500), (800, 500), (680, 520), (660, 640), (470, 700),
            (115, 640)]
CAR_POLY = [(x / 1024.0, y / 1024.0) for x, y in CAR_POLY]
MIN_AREA = 80 / (1024.0 * 1024.0)  # fraction of the square
MIN_ASPECT = 5.0  # principal axis / width (sqrt of the eigenvalue ratio)
# the car drives toward the lower left: a stripe's light runs the other way, from its end further
# along this heading (the base) out to the other (the tip)
HEADING = (-1.0, 0.25)
# stripes erased from the logo (and so from the animation): the one whose midpoint (normalized)
# is nearest each point. Every stripe should trail the car: the one ahead of its right front tyre goes.
REMOVE_NEAR = [(0.147, 0.463)]

src, dst, hdr = sys.argv[1], sys.argv[2], sys.argv[3]
dbg = sys.argv[4] if len(sys.argv) > 4 else None
pil = Image.open(src).convert("RGB")


def label(mask):
    """4-connected components: min-label propagation with pointer jumping (numpy only)."""
    h, w = mask.shape
    inf = h * w
    lab = np.where(mask, np.arange(h * w).reshape(h, w), inf).astype(np.int64)
    while True:
        p = np.pad(lab, 1, constant_values=inf)
        n = np.minimum.reduce([lab, p[:-2, 1:-1], p[2:, 1:-1], p[1:-1, :-2], p[1:-1, 2:]])
        f = np.where(mask, n, inf).ravel()
        for _ in range(5):
            f = np.minimum(f, np.append(f, inf)[f])
        n = f.reshape(h, w)
        if np.array_equal(n, lab):
            return lab
        lab = n


def blobs(pil):
    """The non-background blobs at WORK resolution: (work image, distance, labels)."""
    work = np.asarray(pil.resize((WORK, WORK), Image.BOX)).astype(np.float32)
    wdist = np.max(np.abs(work - BG8), axis=2)
    mask = wdist > 28  # low, to catch the stripes' faint tips
    return work, wdist, mask, label(mask)


# --- erase REMOVE_NEAR's stripes: their blob (and its glow) back to the background ---------------
if REMOVE_NEAR:
    _, _, mask, lab = blobs(pil)
    full = np.asarray(pil).astype(np.float32)
    S = full.shape[0]
    for rx, ry in REMOVE_NEAR:
        ys, xs = np.nonzero(mask)
        k = np.argmin(np.hypot(xs / WORK - rx, ys / WORK - ry))
        blob = lab == lab[ys[k], xs[k]]
        assert blob.sum() < 0.002 * WORK * WORK, "REMOVE_NEAR hit something bigger than a stripe"
        m = np.asarray(Image.fromarray(blob.astype(np.uint8) * 255).resize((S, S), Image.NEAREST)) > 0
        for _ in range(16):  # grow over its soft glow and anti-aliased edge
            g = m.copy()
            g[1:] |= m[:-1]; g[:-1] |= m[1:]; g[:, 1:] |= m[:, :-1]; g[:, :-1] |= m[:, 1:]
            m = g
        outside = Image.new("L", (S, S), 1)  # never into the car (the tyre beside it)
        ImageDraw.Draw(outside).polygon([(x * S, y * S) for x, y in CAR_POLY], fill=0)
        orange = full[..., 0] > full[..., 2] + 12  # its tip, where it reaches the polygon (the tyre: blue-grey)
        m &= np.asarray(outside).astype(bool) | orange
        full[m] = BG8
    pil = Image.fromarray(full.astype(np.uint8), "RGB")
img = np.asarray(pil).astype(np.float32) / 255.0

# --- the logo: background -> transparent ---------------------------------------------------------
dist = np.max(np.abs(img - BG), axis=2)
# A steep ramp: the art is full of dark parts close to the slate (tyres, outlines, the car's
# shadow), which a gentle ramp would leave see-through. The JPEG's noise stays under 7/255.
alpha = np.clip((dist - 0.035) / 0.045, 0.0, 1.0)
alpha = alpha * alpha * (3 - 2 * alpha)  # smoothstep
a = np.maximum(alpha, 1e-3)[..., None]
fg = np.clip((img - (1 - a) * BG) / a, 0.0, 1.0)  # un-blend: img = a * fg + (1 - a) * bg
out = np.dstack([fg, alpha])
im = Image.fromarray((out * 255 + 0.5).astype(np.uint8), "RGBA")
im = im.resize((SIZE, SIZE), Image.LANCZOS)
im.save(dst, optimize=True)
print(dst, im.size)


# --- the speed stripes ---------------------------------------------------------------------------
work, wdist, mask, lab = blobs(pil)
car = Image.new("L", (WORK, WORK), 0)
ImageDraw.Draw(car).polygon([(x * WORK, y * WORK) for x, y in CAR_POLY], fill=1)
car = np.asarray(car).astype(bool)
ids, counts = np.unique(lab[mask], return_counts=True)
stripes = []
for i, n in zip(ids, counts):
    if n < MIN_AREA * WORK * WORK:
        continue
    ys, xs = np.nonzero(lab == i)
    if car[ys, xs].mean() > 0.5:
        continue
    pts = np.stack([xs, ys], 1).astype(np.float64) + 0.5
    mu = pts.mean(0)
    ev, vec = np.linalg.eigh(np.cov((pts - mu).T))
    if np.sqrt(ev[1] / max(ev[0], 1e-9)) < MIN_ASPECT:
        continue  # not elongated: the lettering
    axis = vec[:, 1]
    t = (pts - mu) @ axis
    e0, e1 = mu + t.min() * axis, mu + t.max() * axis
    length = t.max() - t.min()
    base, tip = (e0, e1) if (e0 - e1) @ np.array(HEADING) > 0 else (e1, e0)
    core = wdist[ys, xs] > 80  # the colour from the stripe's core, not its blended edge
    col = work[ys[core], xs[core]].mean(0) if core.sum() >= 8 else work[ys, xs].mean(0)
    stripes.append((base / WORK, tip / WORK, n / length / WORK, col))
stripes.sort(key=lambda s: (s[0][0] + s[1][0] > 1.0, s[0][1]))  # left side first, top to bottom
with open(hdr, "w") as f:
    f.write("// Generated by formula-drum/tools/gen_logo.py from formula-drum/images/logo.jpg: do not edit.\n")
    f.write("// Regenerate: build/artvenv/bin/python formula-drum/tools/gen_logo.py formula-drum/images/logo.jpg \\\n")
    f.write("//     formula-drum/vst3/resource/formula-drum-logo.png formula-drum/vst3/fd_stripes.h\n")
    f.write("//\n// The logo's speed stripes, normalized 0..1 over the logo square (x right, y down):\n")
    f.write("// (bx, by) the base (the end the car drives toward: lower left), (tx, ty) the tip, width the mean thickness,\n")
    f.write("// r, g, b the mean colour.\n#pragma once\n\nnamespace fd {\n\n")
    f.write("struct Stripe { float bx, by, tx, ty, width; unsigned char r, g, b; };\n\n")
    f.write("constexpr int kNumStripes = %d;\n" % len(stripes))
    f.write("constexpr Stripe kStripes[kNumStripes] = {\n")
    for b, t, w, c in stripes:
        f.write("    {%.4ff, %.4ff, %.4ff, %.4ff, %.4ff, %d, %d, %d},\n"
                % (b[0], b[1], t[0], t[1], w, *(int(round(v)) for v in c)))
    f.write("};\n\n}  // namespace fd\n")
print(hdr, len(stripes), "stripes")

if dbg:
    d = pil.copy()
    dr = ImageDraw.Draw(d)
    s = d.size[0]
    dr.polygon([(x * s, y * s) for x, y in CAR_POLY], outline=(80, 160, 255))
    for k, (b, t, w, c) in enumerate(stripes):
        dr.line([tuple(b * s), tuple(t * s)], fill=(255, 0, 255), width=4)
        for p, cl in ((b, (0, 255, 0)), (t, (255, 0, 0))):
            dr.ellipse([p[0] * s - 9, p[1] * s - 9, p[0] * s + 9, p[1] * s + 9], fill=cl)
        dr.text((t[0] * s + 10, t[1] * s - 10), str(k), fill=(255, 255, 0))
    d.save(dbg)
    print(dbg)
