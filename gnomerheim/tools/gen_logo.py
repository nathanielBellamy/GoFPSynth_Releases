#!/usr/bin/env python3
"""
gen_logo.py - the VST3 editor's logo bitmap from gnomerheim/images/gnomerheim_logo.JPG.

    python3 -m venv build/artvenv && build/artvenv/bin/pip install pillow numpy
    build/artvenv/bin/python gnomerheim/tools/gen_logo.py gnomerheim/images/gnomerheim_logo.JPG \
        gnomerheim/vst3/resource/gnomerheim-logo.png

The logo is drawn on a flat dark plum (26, 17, 18). That colour becomes transparent: alpha from
the distance to it, colour un-blended from it, so the gnome's glow and rays fall softly on the
editor's chassis. A radial fade keeps the square's edge from showing. The PNG is checked in, so
the build doesn't need this.
"""
import sys

import numpy as np
from PIL import Image

SIZE = 640  # drawn at about 320 pt: 2x for Retina
BG = np.array([26, 17, 18], np.float32) / 255.0

src, dst = sys.argv[1], sys.argv[2]
img = np.asarray(Image.open(src).convert("RGB")).astype(np.float32) / 255.0
# alpha: how far a pixel is from the background, toward the brightest it could be
dist = np.max(np.abs(img - BG), axis=2)
alpha = np.clip((dist - 0.012) / 0.30, 0.0, 1.0)
alpha = alpha * alpha * (3 - 2 * alpha)  # smoothstep: the JPEG's noise floor stays clear
# radial fade at the square's edge
h, w = alpha.shape
yy, xx = np.mgrid[0:h, 0:w]
r = np.hypot((xx - w / 2) / (w / 2), (yy - h / 2) / (h / 2))
alpha *= np.clip((1.0 - r) / 0.12, 0.0, 1.0) ** 0.8
# un-blend: img = a * fg + (1 - a) * bg
a = np.maximum(alpha, 1e-3)[..., None]
fg = np.clip((img - (1 - a) * BG) / a, 0.0, 1.0)
out = np.dstack([fg, alpha])
im = Image.fromarray((out * 255 + 0.5).astype(np.uint8), "RGBA")
im = im.resize((SIZE, SIZE), Image.LANCZOS)
im.save(dst, optimize=True)
print(dst, im.size)
