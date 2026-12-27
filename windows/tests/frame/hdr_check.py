"""Independent reading of the files with an HDR gain map. Usage: hdr_check.py plain.png file.jpg file.heic"""
import io, re, struct, sys
import numpy as np
from PIL import Image
bad = 0
def expect(ok, what):
    global bad; print("ok  " if ok else "FAIL", what); bad += not ok
u16 = lambda b, o: struct.unpack_from(">H", b, o)[0]
u32 = lambda b, o: struct.unpack_from(">I", b, o)[0]
def metadata(b):
    low, writer, flags = u16(b, 0), u16(b, 2), b[4]; v = struct.unpack(">IIIIiIiIIIiIiI", b[5:61])
    names = ["base", "alternate", "min", "max", "gamma", "offset", "alternate offset"]
    return (low, writer, flags), {n: v[2 * i] / v[2 * i + 1] for i, n in enumerate(names)}
def segments(b):
    o = 2
    while b[o] == 0xff and b[o + 1] != 0xda:
        n = u16(b, o + 2); yield o, b[o + 1], b[o + 4:o + 2 + n]; o += 2 + n
LOG = np.log2(2.4); WANT = {"base": 0, "alternate": LOG, "min": 0, "max": LOG, "gamma": 1, "offset": 0, "alternate offset": 0}
near = lambda m: all(abs(m[k] - WANT[k]) < 1e-5 for k in WANT)
ISO = b"urn:iso:std:iso:ts:21496:-1\0"

plain = np.asarray(Image.open(sys.argv[1]).convert("RGB")) / 255.0
lin = np.where(plain <= .04045, plain / 12.92, ((plain + .055) / 1.055) ** 2.4)     # sRGB and Display P3 share the curve
lum = lin @ [0.2289745641, 0.6917385218, 0.0792869141]; t = np.clip((lum - .7) / .3, 0, 1); knee = t * t * (3 - 2 * t); boost = np.log2(1 + 1.4 * knee ** 1.35)

b = open(sys.argv[2], "rb").read(); im = Image.open(io.BytesIO(b)); im.load(); mp = im._getmp()     # Pillow opens Ultra HDR files as plain JPEG on purpose
expect(mp[0xB001] == 2 and mp[0xB002][0]["Size"] + mp[0xB002][1]["Size"] == len(b), "JPEG: two pictures in the MPF index")
mpf = next((o, s) for o, m, s in segments(b) if m == 0xe2 and s[:4] == b"MPF\0"); start = mpf[0] + 8; second = start + u32(mpf[1], 4 + 50 + 16 + 8); size = u32(mpf[1], 4 + 50 + 16 + 4)
g = b[second:]; expect(g[:2] == b"\xff\xd8" and len(g) == size, "JPEG: the gain map starts where the index says")
xmp = b"".join(s for _, m, s in segments(b) if m == 0xe1 and s.startswith(b"http")).decode("latin1"); expect(f'Item:Length="{size}"' in xmp and 'hdrgm:Version="1.0"' in xmp, "JPEG: Ultra HDR directory")
sub = b"".join(s for _, m, s in segments(g) if m == 0xe1).decode("latin1"); expect(abs(float(re.search(r'GainMapMax="([\d.]+)"', sub)[1]) - LOG) < 1e-5, "JPEG: Ultra HDR gain")
head, meta = metadata(next(s for _, m, s in segments(g) if m == 0xe2 and s.startswith(ISO))[len(ISO):]); expect(head == (0, 0, 0x40) and near(meta), "JPEG: ISO 21496-1 gain")
gain = np.asarray(Image.open(io.BytesIO(g)).convert("L")).astype(float) / 255 * LOG; h, w = lum.shape
half = boost[:h // 2 * 2, :w // 2 * 2].reshape(h // 2, 2, w // 2, 2).mean((1, 3)); err = np.abs(half - gain[:h // 2, :w // 2]); print("     mean error of the gain in stops %.4f, largest %.3f, brightest gain x%.2f" % (err.mean(), err.max(), 2 ** gain.max())); expect(err.mean() < .02, "JPEG: gain follows the original highlight curve")

f = open(sys.argv[3], "rb").read()
def boxes(b, o, e):
    while o < e:
        n = u32(b, o); yield b[o + 4:o + 8].decode(), o + 8, o + n; o += n
top = {k: (a, z) for k, a, z in boxes(f, 0, len(f))}; expect(list(top) == ["ftyp", "meta", "mdat"] and f[top["ftyp"][0]:].startswith(b"heic") and b"tmap" in f[slice(*top["ftyp"])], "HEIC: brands")
m = {k: (a, z) for k, a, z in boxes(f, top["meta"][0] + 4, top["meta"][1])}
items = {}
for k, a, z in boxes(f, m["iinf"][0] + 6, m["iinf"][1]): items[u16(f, a + 4)] = f[a + 8:a + 12].decode()
loc = {}; a = m["iloc"][0] + 8
for i in range(u16(f, a - 2)): loc[u16(f, a)] = (u32(f, a + 6), u32(f, a + 10)); a += 14
refs = [(k, u16(f, a), [u16(f, a + 4 + 2 * i) for i in range(u16(f, a + 2))]) for k, a, z in boxes(f, m["iref"][0] + 4, m["iref"][1])]
primary = u16(f, m["pitm"][0] + 4); tone = next(i for i, k in items.items() if k == "tmap"); grids = [i for i, k in items.items() if k == "grid"]; dimg = {a: b for k, a, b in refs if k == "dimg"}
expect(primary in grids and dimg[tone][0] == primary and dimg[tone][1] in grids, "HEIC: tone map joins the picture and the gain map")
data = lambda i: f[loc[i][0]:loc[i][0] + loc[i][1]]
expect(all(top["mdat"][0] <= o and o + n <= top["mdat"][1] for o, n in loc.values()), "HEIC: all items inside the data")
def grid(i): d = data(i); return (d[2] + 1) * (d[3] + 1), u16(d, 4), u16(d, 6)
expect(all(grid(i)[0] == len(dimg[i]) for i in grids) and grid(primary)[1:] == (w, h), "HEIC: tile counts and size")
expect(all(u32(data(i), 0) + 4 <= len(data(i)) and (data(i)[4] >> 1 & 63) in (19, 20, 21) for i, k in items.items() if k == "hvc1"), "HEIC: every tile is an independent picture")
expect(data(tone)[0] == 0 and metadata(data(tone)[1:])[0] == head and near(metadata(data(tone)[1:])[1]), "HEIC: ISO 21496-1 gain")
sys.exit(bad > 0)
