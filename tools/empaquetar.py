# Empaqueta mame2003 Triforce: imagen de DIMM = paquete netboot (cabecera + DOL) + FAT16 con las ROMs en FATBASE.
# Uso: python -I empaquetar.py <mame.dol> <salida.bin>
import subprocess, sys, struct
from pathlib import Path

import os
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fat16
# cdmn1/triforce-ikrg (artefacto v13): package_triforce_netboot.py y hello-v13.bin como plantilla
IKRG = Path(os.environ.get('TRIFORCE_IKRG', HERE.parent.parent / 'triforce-ikrg'))
ROMS = Path(os.environ.get('MAME_ROMS', HERE.parent / 'fat'))   # carpeta con MAME/ROMS/*.zip (no se sube)

FATBASE = 0x01000000
dol, out = Path(sys.argv[1]), Path(sys.argv[2])
tmp = out.with_suffix('.tmp.bin')
subprocess.run([sys.executable, '-I', str(IKRG / 'package_triforce_netboot.py'),
                str(IKRG / 'hello-v13.bin'), str(tmp), '--dol', str(dol)], check=True)
img = bytearray(tmp.read_bytes()); tmp.unlink()
keys = struct.unpack('>III', img[:12])
assert keys == (0x4756534A, 0x38500000, 0x01000000), [hex(k) for k in keys]   # las del frontend
assert len(img) <= FATBASE, hex(len(img))
fat = out.with_suffix('.fat.img')
fat16.build(ROMS, fat, 192)
img += b'\0' * (FATBASE - len(img))
img += fat.read_bytes()
out.write_bytes(img)
subprocess.run([sys.executable, '-I', str(HERE / 'tf_type1.py'), str(out)], check=True)   # apploader y boot.id de Type 1
print(f'{out}: {len(img) / 2**20:.1f} MiB (FAT en DIMM+{FATBASE:#x})')
