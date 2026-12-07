#!/usr/bin/env python3
"""
gen_logo.py - the VST3 editor's logo bitmap from fuzz-buck/images/fuzz-buck-logo.JPG.

    python3 -m venv build/artvenv && build/artvenv/bin/pip install pillow numpy
    build/artvenv/bin/python fuzz-buck/tools/gen_logo.py fuzz-buck/images/fuzz-buck-logo.JPG \
        fuzz-buck/vst3/resource/fuzz-buck-logo.png

The logo is drawn on black: black becomes transparent (alpha from brightness, colour
un-premultiplied), then it's cropped to the ink and scaled so its longer side is SIZE px (drawn
at SIZE/2 pt: 2x for Retina). The PNG is checked in, so the build doesn't need this.
"""
import sys

import numpy as np
from PIL import Image

SIZE = 640

src, dst = sys.argv[1], sys.argv[2]
img = np.asarray(Image.open(src).convert("RGB")).astype(np.float32) / 255.0
lum = img.max(axis=2)
# Black (and the JPEG's near-black noise) -> transparent; ink -> opaque, with a soft knee.
alpha = np.clip((lum - 0.035) / 0.16, 0.0, 1.0)
alpha = alpha * alpha * (3 - 2 * alpha)  # smoothstep
safe = np.maximum(alpha, 1e-4)[..., None]
rgb = np.clip(img / np.maximum(lum, 1e-4)[..., None] * np.minimum(lum / 0.19, 1.0)[..., None], 0, 1)
rgb = np.where(alpha[..., None] > 0, np.clip(img / safe * alpha[..., None] + rgb * (1 - alpha[..., None]), 0, 1), 0)
out = np.dstack([rgb, alpha])
ys, xs = np.nonzero(alpha > 0.05)
pad = 8
y0, y1 = max(ys.min() - pad, 0), min(ys.max() + pad, alpha.shape[0])
x0, x1 = max(xs.min() - pad, 0), min(xs.max() + pad, alpha.shape[1])
out = out[y0:y1, x0:x1]
im = Image.fromarray((out * 255 + 0.5).astype(np.uint8), "RGBA")
scale = SIZE / max(im.size)
im = im.resize((round(im.size[0] * scale), round(im.size[1] * scale)), Image.LANCZOS)
im.save(dst, optimize=True)
print(dst, im.size)
