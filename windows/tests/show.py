#!/usr/bin/env python3
"""Turn a golden output into a PNG. Usage: show.py <folder> <name> <out.png>"""
import sys
from pathlib import Path
import numpy as np
from PIL import Image

folder, name, out = Path(sys.argv[1]), sys.argv[2], sys.argv[3]
w, h = next((int(p[1]), int(p[2])) for p in (l.split() for l in (folder / "index.txt").read_text().splitlines()) if p[0] == name)
a = np.fromfile(folder / f"{name}.f32", np.float32).reshape(h, w, 3)
Image.fromarray((np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8)).save(out)
