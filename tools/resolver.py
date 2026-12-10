# Compila el nucleo + frontend en bucle y va anadiendo a extra.json lo que falte:
#   CPU_X / SOUND_X sin declarar  -> CPUS / SOUNDS
#   simbolo sin definir           -> el .c que lo define
#   fuente de driver que no compila -> se apunta y se quita su juego
# Uso (en WSL): python3 resolver.py <raiz mame2003Wii> <chroot>
import json, os, re, subprocess, sys
root, chroot = sys.argv[1], sys.argv[2]
here = os.path.dirname(os.path.abspath(__file__))
xf = os.path.join(here, 'extra.json')
extra = json.load(open(xf))
src = os.path.join(root, 'src')

def all_c():
    for d, _, fs in os.walk(src):
        for f in fs:
            if f.endswith('.c'):
                yield os.path.relpath(os.path.join(d, f), src).replace('\\', '/')

defs = {}
def index():
    rx = re.compile(r'^(?!static)[A-Za-z_][\w \*]*?\b(\w+)\s*(?:\(|\[|=|;)', re.M)
    rx2 = re.compile(r'^(?:READ|WRITE)(?:16|32)?_HANDLER\(\s*(\w+)\s*\)|^(?:VIDEO_START|VIDEO_UPDATE|VIDEO_EOF|MACHINE_INIT|PALETTE_INIT|INTERRUPT_GEN|DRIVER_INIT|NVRAM_HANDLER|MACHINE_STOP|VIDEO_STOP)\(\s*(\w+)\s*\)|^static MACHINE_DRIVER_START|^MACHINE_DRIVER_START\(\s*(\w+)\s*\)', re.M)
    pref = {'VIDEO_START': 'video_start_', 'VIDEO_UPDATE': 'video_update_', 'VIDEO_EOF': 'video_eof_', 'MACHINE_INIT': 'machine_init_',
            'PALETTE_INIT': 'palette_init_', 'DRIVER_INIT': 'init_', 'NVRAM_HANDLER': 'nvram_handler_', 'MACHINE_STOP': 'machine_stop_',
            'VIDEO_STOP': 'video_stop_', 'INTERRUPT_GEN': '', 'MACHINE_DRIVER_START': 'construct_'}
    for f in all_c():
        if f.startswith(('libretro', 'cpu/', 'sound/')) or '/' not in f:
            continue
        t = open(os.path.join(src, f), encoding='latin-1').read()
        for m in rx.finditer(t):
            defs.setdefault(m.group(1), f)
        for m in re.finditer(r'^(VIDEO_START|VIDEO_UPDATE|VIDEO_EOF|MACHINE_INIT|PALETTE_INIT|DRIVER_INIT|NVRAM_HANDLER|MACHINE_STOP|VIDEO_STOP|MACHINE_DRIVER_START|INTERRUPT_GEN)\(\s*(\w+)\s*\)', t, re.M):
            defs.setdefault(pref[m.group(1)] + m.group(2), f)
        for m in re.finditer(r'^(?:READ|WRITE)(?:16|32)?_HANDLER\(\s*(\w+)\s*\)', t, re.M):
            defs.setdefault(m.group(1), f)
        for m in re.finditer(r'^\s*GAMEX?B?\(\s*\w+\s*,\s*(\w+)', t, re.M):
            defs.setdefault('driver_' + m.group(1), f)
index()

def run(cmd):
    return subprocess.run(['chroot', chroot, '/bin/bash', '-lc',
        'export DEVKITPRO=/opt/devkitpro DEVKITPPC=/opt/devkitpro/devkitPPC; ' + cmd],
        capture_output=True, text=True, errors='replace').stdout

for it in range(40):
    subprocess.run(['python3', os.path.join(here, 'gen.py'), root], check=True)
    if extra.get('clean'):
        run('cd /root/src/mame2003Wii && find src -name "*.o" -delete; rm -f *.a')
        extra['clean'] = False
    out = run('cd /root/src/mame2003Wii && make platform=ngc -j12 -k 2>&1 | grep -E " error|Error 1" ; bash /root/src/frontend/build.sh 2>&1 | grep -E "undefined reference|mame.dol"')
    changed = False
    for m in set(re.findall(r"'CPU_(\w+)' undeclared", out)):
        if m not in extra['cpus']:
            extra['cpus'].append(m); changed = True; extra['clean'] = True
    for m in set(re.findall(r"'SOUND_(\w+)' undeclared", out)):
        if m not in extra['sounds']:
            extra['sounds'].append(m); changed = True; extra['clean'] = True
    for s in set(re.findall(r"undefined reference to .(\w+)'", out)):
        f = defs.get(s)
        if f and f not in extra['sources']:
            extra['sources'].append(f); changed = True
        elif not f:
            print('sin definir y sin fuente:', s)
    errs = set(re.findall(r'(src/\S+?\.c):\d+:\d+: error', out))
    json.dump(extra, open(xf, 'w'), indent=1)
    print('vuelta', it, 'cpus', extra['cpus'], 'sounds', extra['sounds'], 'fuentes+', len(extra['sources']))
    if errs and not changed:
        print('errores de compilacion en:', errs); print(out[-3000:]); break
    if 'mame.dol' in out and not changed and 'undefined' not in out:
        print('OK'); break
    if not changed:
        print(out[-3000:]); break
