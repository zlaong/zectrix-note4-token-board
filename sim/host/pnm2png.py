#!/usr/bin/env python3
"""PGM → PNG（放大 2 倍，方便在屏幕上核对 1px 的偏差）。"""
import glob
import os
import sys

from PIL import Image

out_dir = sys.argv[1] if len(sys.argv) > 1 else "sim/host/out"

for path in sorted(glob.glob(os.path.join(out_dir, "*.pgm"))):
    img = Image.open(path).convert("L")
    img = img.resize((img.width * 2, img.height * 2), Image.NEAREST)
    png = path.replace(".pgm", ".png")
    img.save(png)
    print(png)