# Estima la memoria que necesita cada juego al cargar en MAME 0.78:
# ROM total (todas las regiones) y regiones de graficos (que se decodifican a ~1 byte por pixel).
# Uso: python -I memoria.py drivers078 lista_juegos.txt
import re, sys, os, glob

src = sys.argv[1]
games = open(sys.argv[2]).read().split()
text = {f: open(f, encoding='latin-1').read() for f in glob.glob(os.path.join(src, '*.c'))}
rx_reg = re.compile(r'ROM_REGION(?:16_LE|16_BE|32_LE|32_BE|_LE|_BE)?\s*\(\s*(0x[0-9a-fA-F]+|\d+)\s*,\s*(\w+)\s*(?:,\s*([^)]*))?\)')

def rom_block(name):
    for t in text.values():
        m = re.search(r'ROM_START\s*\(\s*%s\s*\)(.*?)ROM_END' % name, t, re.S)
        if m:
            return m.group(1)
    return None

def gfx_bpp(name):
    """planos de los graficos: busca GfxLayout con planos (aprox.: 4)"""
    return 4

res = []
for g in games:
    b = rom_block(g)
    if b is None:
        res.append((g, None, None, None)); continue
    total = gfx = 0
    for m in rx_reg.finditer(b):
        size = int(m.group(1), 0)
        total += size
        if m.group(2).startswith('REGION_GFX'):
            gfx += size
    # pico al decodificar: ROM entera + graficos decodificados (4bpp -> 8bpp = x2)
    need = total + 2 * gfx
    res.append((g, total, gfx, need))

for g, total, gfx, need in sorted(res, key=lambda r: -(r[3] or 0)):
    if total is None:
        print('%-9s  (sin ROM_START)' % g); continue
    print('%-9s rom %6.1f MB  gfx %6.1f MB  estimado %6.1f MB' % (g, total / 2**20, gfx / 2**20, need / 2**20))
