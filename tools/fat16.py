#!/usr/bin/env python3
"""Crea una imagen FAT16 (sin MBR, nombres 8.3) con el contenido de una carpeta.

Uso: python -I fat16.py carpeta imagen.img [--mb 64]
"""
import argparse, os, struct, time
from pathlib import Path

SEC = 512
SPC = 8                       # 4 KiB por cluster
CL = SEC * SPC


def name83(n):
    n = n.upper()
    base, _, ext = n.rpartition(".") if "." in n else (n, "", "")
    if not base:
        base, ext = ext, ""
    if len(base) > 8 or len(ext) > 3:
        raise ValueError(f"nombre no 8.3: {n}")
    return base.ljust(8).encode("ascii") + ext.ljust(3).encode("ascii")


def build(src: Path, out: Path, mb: int):
    total = mb * 1024 * 1024 // SEC
    root_ents = 512
    root_secs = root_ents * 32 // SEC
    reserved = 1
    clusters_est = total // SPC
    fat_secs = (clusters_est * 2 + SEC - 1) // SEC + 1
    data_start = reserved + 2 * fat_secs + root_secs
    nclusters = (total - data_start) // SPC
    assert 4085 <= nclusters < 65525, nclusters
    fat = [0xFFF8, 0xFFFF] + [0] * nclusters
    data = {}                  # cluster -> bytes
    nextc = [2]
    t = time.localtime()
    dtime = (t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec // 2)
    ddate = ((t.tm_year - 1980) << 9) | (t.tm_mon << 5) | t.tm_mday

    def alloc(nbytes):
        n = max(1, (nbytes + CL - 1) // CL)
        first = nextc[0]
        for i in range(n):
            c = first + i
            fat[c] = c + 1 if i < n - 1 else 0xFFFF
        nextc[0] += n
        return first, n

    def entry(nm, attr, clus, size):
        return nm + bytes([attr, 0, 0]) + struct.pack("<HHHHHHHI", dtime, ddate, ddate, 0, dtime, ddate, clus, size)

    def put(clus, blob):
        for i in range(0, max(len(blob), 1), CL):
            data[clus + i // CL] = blob[i:i + CL]

    def do_dir(path: Path, parent_clus):
        """Escribe el directorio 'path' en clusters nuevos y devuelve su cluster."""
        items = sorted(path.iterdir())
        nents = len(items) + 2
        first, _ = alloc(nents * 32)
        ents = [entry(b".          ", 0x10, first, 0), entry(b"..         ", 0x10, parent_clus, 0)]
        for it in items:
            if it.is_dir():
                c = do_dir(it, first)
                ents.append(entry(name83(it.name), 0x10, c, 0))
            else:
                blob = it.read_bytes()
                c, _ = alloc(len(blob)) if blob else (0, 0)
                if blob:
                    put(c, blob)
                ents.append(entry(name83(it.name), 0x20, c, len(blob)))
        put(first, b"".join(ents))
        return first

    root = []
    for it in sorted(src.iterdir()):
        if it.is_dir():
            root.append(entry(name83(it.name), 0x10, do_dir(it, 0), 0))
        else:
            blob = it.read_bytes(); c, _ = alloc(len(blob)); put(c, blob)
            root.append(entry(name83(it.name), 0x20, c, len(blob)))
    root.insert(0, b"DIMMFAT    " + bytes([0x08]) + bytes(20))
    assert nextc[0] - 2 <= nclusters, "no cabe"

    bs = bytearray(SEC)
    bs[0:3] = b"\xEB\x3C\x90"; bs[3:11] = b"MSWIN4.1"
    struct.pack_into("<HBHBHHBHHHII", bs, 11, SEC, SPC, reserved, 2, root_ents,
                     0 if total > 0xFFFF else total, 0xF8, fat_secs, 32, 64, 0, total if total > 0xFFFF else 0)
    struct.pack_into("<BBBI11s8s", bs, 36, 0x80, 0, 0x29, 0x12345678, b"DIMMFAT    ", b"FAT16   ")
    bs[510:512] = b"\x55\xAA"
    fatb = b"".join(struct.pack("<H", x) for x in fat).ljust(fat_secs * SEC, b"\0")
    with open(out, "wb") as o:
        o.write(bs); o.write(fatb); o.write(fatb)
        o.write(b"".join(root).ljust(root_secs * SEC, b"\0"))
        for c in range(2, nextc[0]):
            o.seek((data_start + (c - 2) * SPC) * SEC)
            o.write(data.get(c, b"").ljust(CL, b"\0"))
        o.truncate(total * SEC)
    print(f"{out}: {mb} MiB, {nextc[0] - 2} clusters usados de {nclusters}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(); ap.add_argument("src", type=Path); ap.add_argument("out", type=Path)
    ap.add_argument("--mb", type=int, default=64); a = ap.parse_args()
    build(a.src, a.out, a.mb)
