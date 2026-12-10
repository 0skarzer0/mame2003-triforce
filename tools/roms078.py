# Reconstruye zips con nombres de MAME 0.78 a partir de un romset moderno (no fusionado), buscando por CRC.
# Uso: python -I roms078.py <src/drivers de mame2003> <romset moderno> <salida> juego1 juego2 ...
import os, re, sys, zipfile, zlib

drivers_dir, romset, out = sys.argv[1:4]
games = sys.argv[4:]

# 1) ROM_START(name) ... ROM_END de todos los drivers: (nombre de fichero, crc)
roms, parent = {}, {}
rx_load = re.compile(r'ROMX?_\w+\s*\(\s*"([^"]+)"[^\n]*?CRC\(\s*([0-9a-fA-F]{8})\s*\)')
for fn in os.listdir(drivers_dir):
    if not fn.endswith('.c'):
        continue
    src = open(os.path.join(drivers_dir, fn), encoding='latin-1').read()
    for m in re.finditer(r'ROM_START\(\s*(\w+)\s*\)(.*?)ROM_END', src, re.S):
        roms[m.group(1)] = [(n, int(c, 16)) for n, c in rx_load.findall(m.group(2))]
    for m in re.finditer(r'^GAMEX?B?\(\s*[^,]+,\s*(\w+)\s*,\s*(\w+)', src, re.M):
        parent[m.group(1)] = m.group(2)

def crc_index(names):
    idx = {}
    for z in names:
        p = os.path.join(romset, z + '.zip')
        if not os.path.exists(p):
            continue
        with zipfile.ZipFile(p) as zf:
            for i in zf.infolist():
                idx.setdefault(i.CRC, (p, i.filename))
    return idx

os.makedirs(out, exist_ok=True)
ok = []
for g in games:
    need = roms.get(g)
    if need is None:
        print(f'{g}: no esta en los drivers'); continue
    cands = [g, parent.get(g, '0')]
    cands += [c for c in os.environ.get('ROMS_EXTRA', '').split(',') if c]   # p. ej. BIOS/MCU compartidas
    cands += [f[:-4] for f in os.listdir(romset) if f.startswith(g[:5]) and f.endswith('.zip')][:40]
    idx = crc_index([c for c in cands if c and c != '0'])
    miss = [(n, c) for n, c in need if c not in idx and c != 0]
    if miss:
        print(f'{g}: faltan {len(miss)}/{len(need)}: ' + ' '.join(f'{n}:{c:08x}' for n, c in miss[:6]))
        continue
    with zipfile.ZipFile(os.path.join(out, g + '.zip'), 'w', zipfile.ZIP_DEFLATED) as zo:
        done = set()
        for n, c in need:
            if n.lower() in done or c == 0:
                continue
            p, inner = idx[c]
            with zipfile.ZipFile(p) as zi:
                zo.writestr(n, zi.read(inner))
            done.add(n.lower())
    ok.append(g)
    print(f'{g}: ok ({len(need)} ROMs)')
print('listos:', len(ok), ' '.join(ok))
