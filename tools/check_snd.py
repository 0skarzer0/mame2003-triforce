# Comprueba que el enum SOUND_* (sndintrf.h) y la tabla sndintf[] (sndintrf.c) tienen el mismo orden con los HAS_ activos.
import re, sys
root = sys.argv[1]
mk = open(root + '/Makefile.common', encoding='latin-1').read()
on = set(re.findall(r'^SOUNDS\+=(\w+)@', mk, re.M))
def active(cond):
    return eval(re.sub(r'HAS_(\w+)', lambda m: '1' if m.group(1) in on else '0', cond).replace('||', ' or ').replace('&&', ' and ').replace('!', ' not '))
def seq(text, pat):
    out, stack = [], [True]
    for l in text.split('\n'):
        m = re.match(r'\s*#if\s+(.*)', l)
        if m: stack.append(stack[-1] and active(m.group(1))); continue
        if re.match(r'\s*#endif', l): stack.pop(); continue
        if re.match(r'\s*#else', l): stack[-1] = (not stack[-1]) and stack[-2]; continue
        m = re.search(pat, l)
        if m and stack[-1]: out.append(m.group(1))
    return out
h = open(root + '/src/sndintrf.h', encoding='latin-1').read()
h = h[h.index('enum'):]; h = h[:h.index('SOUND_COUNT')]
e = seq(h, r'^\s*(SOUND_\w+),')
c = open(root + '/src/sndintrf.c', encoding='latin-1').read()
c = c[c.index('struct snd_interface sndintf[]'):]
t = seq(c, r'^\s*(SOUND_\w+),')
e = ['SOUND_YM2151' if x == 'SOUND_YM2151_ALT' else x for x in e]
t = ['SOUND_YM2151' if x == 'SOUND_YM2151_ALT' else x for x in t]
for i, (a, b) in enumerate(zip(e, t)):
    if a != b: print('DESFASE en', i, a, b); break
else: print('ok', len(e), len(t))
