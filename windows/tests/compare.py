#!/usr/bin/env python3
"""Compare two folders written by golden. Usage: compare.py <reference> <candidate> [name filter]"""
import re
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
import numpy as np

REC2020 = np.array([[0.6369580483, 0.1446169036, 0.1688809752],
                    [0.2627002120, 0.6779980715, 0.0593017165],
                    [0.0000000000, 0.0280726930, 1.0609850577]])


SRGB = np.array([[0.4123907993, 0.3575843394, 0.1804807884],
                 [0.2126390059, 0.7151686788, 0.0721923154],
                 [0.0193308187, 0.1191947798, 0.9505321522]])


def lab(rgb, m):
    """D65 Lab from display-referred values with the sRGB curve."""
    v = np.clip(rgb.astype(np.float64), 0, 1)
    lin = np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)
    xyz = lin @ m.T / m.sum(1)
    f = np.where(xyz > 216 / 24389, np.cbrt(xyz), (24389 / 27 * xyz + 16) / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)


def de2000(a, b):
    L1, a1, b1 = np.moveaxis(a, -1, 0)
    L2, a2, b2 = np.moveaxis(b, -1, 0)
    cm = (np.hypot(a1, b1) + np.hypot(a2, b2)) / 2
    g = 0.5 * (1 - np.sqrt(cm ** 7 / (cm ** 7 + 25.0 ** 7)))
    a1, a2 = a1 * (1 + g), a2 * (1 + g)
    c1, c2 = np.hypot(a1, b1), np.hypot(a2, b2)
    h1, h2 = np.degrees(np.arctan2(b1, a1)) % 360, np.degrees(np.arctan2(b2, a2)) % 360
    dh = (h2 - h1 + 180) % 360 - 180
    dh = np.where(c1 * c2 == 0, 0, dh)
    hm = np.where(c1 * c2 == 0, h1 + h2, (h1 + dh / 2) % 360)
    lm, cm = (L1 + L2) / 2, (c1 + c2) / 2
    dH = 2 * np.sqrt(c1 * c2) * np.sin(np.radians(dh / 2))
    t = (1 - 0.17 * np.cos(np.radians(hm - 30)) + 0.24 * np.cos(np.radians(2 * hm))
         + 0.32 * np.cos(np.radians(3 * hm + 6)) - 0.20 * np.cos(np.radians(4 * hm - 63)))
    sl = 1 + 0.015 * (lm - 50) ** 2 / np.sqrt(20 + (lm - 50) ** 2)
    sc, sh = 1 + 0.045 * cm, 1 + 0.015 * cm * t
    rt = -2 * np.sqrt(cm ** 7 / (cm ** 7 + 25.0 ** 7)) * np.sin(np.radians(60 * np.exp(-((hm - 275) / 25) ** 2)))
    x, y, z = (L2 - L1) / sl, (c2 - c1) / sc, dH / sh
    return np.sqrt(np.maximum(x * x + y * y + z * z + rt * y * z, 0))


def spectrum_error(a, b):
    """Largest relative amplitude difference over 8 radial frequency bands and 3 channels."""
    h, w = a.shape[:2]
    r = np.hypot(np.fft.fftfreq(h)[:, None], np.fft.rfftfreq(w)[None]) * 2
    band = np.minimum((r * 8).astype(int), 7).ravel()
    worst = 0.0
    for c in range(3):
        pa, pb = (np.bincount(band, (np.abs(np.fft.rfft2(v[..., c].astype(np.float64))) ** 2).ravel()) for v in (a, b))
        worst = max(worst, float(np.max(np.abs(np.sqrt(pb / pa) - 1))))
    return worst


def check(job):
    ref, cand, name, w, h = job
    shape = (int(h), int(w), 3)
    a = np.fromfile(ref / f"{name}.f32", np.float32).reshape(shape)
    b = np.fromfile(cand / f"{name}.f32", np.float32).reshape(shape)
    d = np.abs(a.astype(np.float64) - b)
    ok = np.isfinite(d).all()
    row = f"{name:48}{d.mean():11.2e}{np.percentile(d, 99):11.2e}{d.max():11.2e}"
    if "density" in name:
        # Grain is a random draw per pixel: rounding can flip single grains, so judge its statistics.
        if "_grain" in name:
            e = spectrum_error(a, b)
            row += f"  grain spectrum differs by {100 * e:.3f} %"
            ok &= e <= 0.03
        else:
            ok &= d.max() <= 0.01
        ok &= d.mean() <= 0.002
    elif name.endswith(".hist"):
        # Rounding moves a few pixels to the next bin, so compare cumulative counts.
        total = a[2, 0, 0]
        e = np.abs(np.cumsum(a[:2].astype(np.float64), 1) - np.cumsum(b[:2].astype(np.float64), 1)).max() / total
        row += f"  cumulative counts differ by {100 * e:.3f} % of the pixels"
        ok &= e <= 0.01 and total == b[2, 0, 0] and d[2, 0, 1:].max() <= 1.0
    elif name == "metering.values":
        ok &= d.max() <= 1e-5
    elif ".space" in name:
        ok &= d.mean() <= 0.001
    else:
        # Version 8 output before the display transform is Rec.2020. For the other display
        # spaces the sRGB matrix is close enough to judge a difference.
        wide = ".mode" in name and not re.match(r"v\d_", name)
        m = REC2020 if wide else SRGB
        e = de2000(lab(a, m), lab(b, m))
        row += f"{e.mean():11.4f}{np.percentile(e, 99):10.4f}{e.max():8.3f}"
        ok &= e.mean() <= 0.3 and np.percentile(e, 99) <= 1.0
    return ok, row


def main():
    ref, cand = Path(sys.argv[1]), Path(sys.argv[2])
    flt = sys.argv[3] if len(sys.argv) > 3 else ""
    names = [n for n in (line.split() for line in (ref / "index.txt").read_text().splitlines()) if flt in n[0]]
    have = {line.split()[0] for line in (cand / "index.txt").read_text().splitlines()}
    jobs = [(ref, cand, *n) for n in names if n[0] in have]
    bad, missing = 0, len(names) - len(jobs)
    print(f"{'output':48}{'mean|d|':>11}{'p99|d|':>11}{'max|d|':>11}{'dE00 mean':>11}{'dE00 p99':>10}{'max':>8}")
    with ProcessPoolExecutor(6) as pool:
        for ok, row in pool.map(check, jobs, chunksize=4):
            bad += not ok
            print(row + ("" if ok else "  FAIL"))
    print(f"{len(jobs)} compared, {bad} outside the limits, {missing} missing from the candidate")
    return 1 if bad or missing or not jobs else 0


if __name__ == "__main__":
    sys.exit(main())
