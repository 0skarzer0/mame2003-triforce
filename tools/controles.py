# Para cada juego del menu, que controles declara en sus INPUT_PORTS (0.78):
# pedales, volante (paddle/dial/ad_stick), marchas (toggle o "gear"), botones.
# Uso: python -I controles.py drivers078 lista_juegos.txt > controles078.txt
import re, sys, os, glob

src = sys.argv[1]
games = open(sys.argv[2]).read().split()
text = {f: open(f, encoding='latin-1').read() for f in glob.glob(os.path.join(src, '*.c'))}
rx_game = re.compile(r'GAMEX?\s*\(\s*[^,]+,\s*(\w+)\s*,\s*(\w+)\s*,\s*(\w+)\s*,\s*(\w+)\s*,')

def ports_block(name):
    for f, t in text.items():
        m = re.search(r'INPUT_PORTS_START\s*\(\s*%s\s*\)(.*?)INPUT_PORTS_END' % name, t, re.S)
        if m:
            b = m.group(1)
            inc = re.search(r'PORT_INCLUDE\s*\(\s*(\w+)\s*\)', b)
            if inc:
                b = ports_block(inc.group(1)) + b
            return b
    return ''

for g in games:
    inp = None
    for t in text.values():
        for m in rx_game.finditer(t):
            if m.group(1) == g:
                inp = m.group(4); break
        if inp: break
    b = ports_block(inp) if inp else ''
    feats = []
    for k in ['IPT_PEDAL2', 'IPT_PEDAL ', 'IPT_PEDAL|', 'IPT_PEDAL,', 'IPT_PADDLE', 'IPT_DIAL', 'IPT_AD_STICK_X', 'IPT_AD_STICK_Y', 'IPT_TRACKBALL_X']:
        if k in b: feats.append(k.strip(' |,'))
    if 'IPT_PEDAL' in b and 'IPT_PEDAL2' not in b.replace('IPT_PEDAL2', '') and 'IPT_PEDAL' not in feats:
        feats.append('IPT_PEDAL')
    if re.search(r'IPT_PEDAL[^2]', b) and 'IPT_PEDAL' not in feats: feats.append('IPT_PEDAL')
    if 'PORT_TOGGLE' in b or re.search(r'IPT_\w+\s*\|\s*IPF_TOGGLE', b): feats.append('TOGGLE')
    gear = [l.strip() for l in b.splitlines() if re.search(r'gear|shift|high|low', l, re.I) and 'IPT_' in l]
    btns = sorted(set(re.findall(r'IPT_BUTTON(\d)', b)))
    joy = sorted(set(re.findall(r'IPT_JOYSTICK_(UP|DOWN|LEFT|RIGHT)', b)))
    print('%-9s in=%-10s %-40s btn=%s joy=%s %s' % (g, inp, ' '.join(dict.fromkeys(feats)), ''.join(btns), ','.join(j[0] for j in joy), ' | '.join(gear)[:90]))
