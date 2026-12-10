# Lista los juegos padre de catver.ini (mame2003) con categoria "Driving": driver, estado 0.78 y si hay zip.
import re, os, sys, configparser
cat = {}
for l in open(sys.argv[1], encoding='latin-1'):
    m = re.match(r'^(\w+)=(.*)$', l.strip())
    if m and 'Driving' in m.group(2): cat[m.group(1)] = m.group(2)
info = {}
for fn in os.listdir('drivers078'):
    for m in re.finditer(r'^GAMEX?B?\(\s*\w+,\s*(\w+)\s*,\s*(\w+)\s*,[^\n]*?"([^"]*)"\s*(?:,\s*([^)\n]*))?\)', open('drivers078/' + fn, encoding='latin-1').read(), re.M):
        info[m.group(1)] = (fn[:-2], m.group(2), m.group(3), m.group(4) or '')
rs = set(f[:-4] for f in os.listdir(sys.argv[2]))
for g, c in sorted(cat.items(), key=lambda x: (info.get(x[0], ('',))[0], x[0])):
    if g not in info or info[g][1] != '0': continue
    d, p, title, flags = info[g]
    st = 'NOWORK' if 'NOT_WORKING' in flags else ''
    print(f'{g:10} {d:10} {"zip" if g in rs else "-":4} {st:7} {c:32} {title}')
