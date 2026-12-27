"""Packs a program folder behind the installer.  pack.py <stub.exe> <folder> <version> <out.exe>
Uses LZMS from cabinet.dll, which is part of Windows, so there is nothing to install."""
import ctypes, hashlib, struct, sys
from concurrent.futures import ThreadPoolExecutor
from ctypes import wintypes as w
from pathlib import Path
BLOCK = 16 << 20
cab = ctypes.WinDLL("cabinet", use_last_error=True)
cab.Compress.argtypes = [w.HANDLE, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]


def squeeze(data):
    h = w.HANDLE()
    if not cab.CreateCompressor(5, None, ctypes.byref(h)): raise ctypes.WinError(ctypes.get_last_error())
    out = ctypes.create_string_buffer(len(data) + (len(data) >> 3) + 65536); n = ctypes.c_size_t()
    if not cab.Compress(h, data, len(data), out, len(out), ctypes.byref(n)): raise ctypes.WinError(ctypes.get_last_error())
    cab.CloseCompressor(h)
    return out.raw[:n.value]


def main():
    stub, folder, version, target = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], Path(sys.argv[4])
    files = sorted(p for p in folder.rglob("*") if p.is_file()); jobs, rows = [], []
    with ThreadPoolExecutor(5) as pool, target.open("wb") as out:
        for p in files:
            data = p.read_bytes(); blocks = [data[i:i + BLOCK] for i in range(0, len(data), BLOCK)]
            jobs.append((p, hashlib.sha256(data).hexdigest(), len(data), [(len(b), pool.submit(squeeze, b)) for b in blocks]))
        out.write(stub.read_bytes())
        for p, digest, size, blocks in jobs:
            row = f"{p.relative_to(folder)}\t{digest}\t{size}"
            for n, b in blocks:
                b = b.result(); row += f" {out.tell()},{len(b)},{n}"; out.write(b)
            rows.append(row)
        table = "\n".join([version] + rows).encode(); at = out.tell(); out.write(table + struct.pack("<QQ", at, len(table)) + b"KOMAPKG1")
    print(f"{len(files)} files, {sum(j[2] for j in jobs) / 1e6:.0f} MB -> {target.stat().st_size / 1e6:.0f} MB")


main()
