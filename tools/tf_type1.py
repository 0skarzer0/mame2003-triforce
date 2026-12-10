#!/usr/bin/env python3
"""tf_type1.py IMAGEN.bin [REFERENCIA.bin]: deja una imagen Triforce nuestra como la de un juego que arranca en la
placa real (Type 1). Se cambia en el sitio:

- apploader: el de Triforce de la referencia (el de GameCube manda los comandos del lector sin cifrar; Dolphin los
  acepta porque una semilla 0 deja las claves a 0, la media board real no);
- boot.id: el de la referencia (marca Type 3 = 0, region, monedas y textos), con nuestro ID de 4 letras y titulo;
- bi2: pais 0, como la referencia.

Referencia por defecto: mariokart/tf-mariokartarcadegp_SBKP.bin (Mario Kart Arcade GP parcheado para Type 1).
"""
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REF = HERE.parent / "mariokart" / "tf-mariokartarcadegp_SBKP.bin"
APP = 0x2440


def find_file(f, name):
    f.seek(0x420)
    _, fst_off, fst_size = struct.unpack(">III", f.read(12))
    f.seek(fst_off)
    fst = f.read(fst_size)
    n = struct.unpack_from(">I", fst, 8)[0]
    st = n * 12
    for i in range(1, n):
        tn, a, s = struct.unpack_from(">III", fst, i * 12)
        if tn >> 24:
            continue
        o = st + (tn & 0xFFFFFF)
        if fst[o:fst.index(b"\0", o)] == name:
            return a, s
    raise SystemExit(f"no hay {name!r} en el FST")


def apploader(f):
    f.seek(APP)
    h = f.read(0x20)
    code, trailer = struct.unpack_from(">II", h, 0x14)
    f.seek(APP)
    return f.read(0x20 + code + trailer)


def main():
    img = Path(sys.argv[1])
    ref = Path(sys.argv[2]) if len(sys.argv) > 2 else REF
    with ref.open("rb") as r:
        app = apploader(r)
        a, s = find_file(r, b"boot.id")
        r.seek(a)
        bid = bytearray(r.read(s))
        r.seek(0x440 + 0x18)
        country = r.read(4)
    with img.open("r+b") as f:
        f.seek(0x420)
        dol_off = struct.unpack(">I", f.read(4))[0]
        if APP + len(app) > dol_off:
            raise SystemExit(f"el apploader ({len(app):#x}) no cabe antes del DOL ({dol_off:#x})")
        a, s = find_file(f, b"boot.id")
        f.seek(a)
        old = f.read(s)
        if s != len(bid) or old[0:4] != b"BTID":
            raise SystemExit("boot.id inesperado")
        bid[0x30:0x34] = old[0x30:0x34]                     # nuestro ID de 4 letras
        bid[0x80:0xA0] = old[0x80:0xA0]                     # y titulo
        f.seek(a)
        f.write(bid)
        f.seek(APP)
        f.write(app + bytes(dol_off - APP - len(app)))
        f.seek(0x440 + 0x18)
        f.write(country)
    print(f"{img}: apploader {app[:10].decode()} ({len(app):#x}), boot.id {bytes(bid[0x30:0x34]).decode()} "
          f"Type3={bid[0x2E]} region={bid[0x38]:#x}, pais bi2={country.hex()}")


if __name__ == "__main__":
    main()
