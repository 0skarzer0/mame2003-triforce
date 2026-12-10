# Descarga capturas (libretro-thumbnails/MAME, Named_Snaps) de los juegos de la lista, por titulo.
# Uso: python -I snaps.py <drivers078> <salida png>   (lee GAMES de gen.py y extra.json)
import json, os, re, sys, urllib.parse, urllib.request
drv, out = sys.argv[1], sys.argv[2]
here = os.path.dirname(os.path.abspath(__file__))
g = open(os.path.join(here, 'gen.py'), encoding='utf-8').read()
games = re.search(r'GAMES = """(.*?)"""', g, re.S).group(1).split()
x = os.path.join(here, 'extra.json')
if os.path.exists(x):
    games += json.load(open(x))['games']
title = {}
for fn in os.listdir(drv):
    for m in re.finditer(r'^GAMEX?B?\(\s*\w+,\s*(\w+)\s*,\s*(\w+)\s*,[^\n]*?"[^"]*"\s*,\s*"([^"]*)"', open(os.path.join(drv, fn), encoding='latin-1').read(), re.M):
        title[m.group(1)] = (m.group(3), m.group(2))
os.makedirs(out, exist_ok=True)
base = 'https://raw.githubusercontent.com/libretro-thumbnails/MAME/master/Named_Snaps/'

def fix(t):
    return re.sub(r'[&*/:`<>?\\|]', '_', t)

def variants(t):
    yield t
    s = re.sub(r'\s*\([^)]*\)', '', t).strip()
    yield s
    for extra in ('(World)', '(US)', '(Japan)', '(set 1)', '(rev 1)', '(bootleg)'):
        yield f'{s} {extra}'

missing = []
for gname in games:
    dst = os.path.join(out, gname + '.png')
    if os.path.exists(dst) or gname not in title:
        continue
    ok = False
    for t in variants(title[gname][0]):
        u = base + urllib.parse.quote(fix(t)) + '.png'
        try:
            data = urllib.request.urlopen(urllib.request.Request(u, headers={'User-Agent': 'Mozilla/5.0'}), timeout=20).read()
            open(dst, 'wb').write(data); ok = True; break
        except Exception:
            pass
    if not ok:
        missing.append(f'{gname} ({title[gname][0]})')
print('sin captura:', len(missing)); print('\n'.join(missing))
