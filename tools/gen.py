# Genera driver.c y Makefile.common recortados (solo juegos de coches) para mame2003 en GameCube/Triforce.
# Uso: python3 gen.py <raiz de mame2003Wii>
import re, sys, os, shutil

root = sys.argv[1]
src = os.path.join(root, 'src')

GAMES = """
outrun shangonb hangon endurobl polepos polepos2 topracer rallyx nrallyx contcirc chasehq
sci nightstr dblaxle topspeed wecleman hotchase turbo sspeedr superbug firetrk montecar
f1gp f1gp2 grchamp crshrace buggychl spyhunt turbotag maxrpm powerdrv demoderb roadf ssrj
carpolo wrally ssprint csprint konamigt rf2 travrusa motorace rallybik excitebk roadblst
bnj brubber fastlane safarir carjmbre aquajack hydra apb citybomb speedfrk offroad
indyheat roadriot
""".split()

DRIVERS_SRC = """
machine/system16_machine.c vidhrdw/system16_vidhrdw.c vidhrdw/sys16spr.c
sndhrdw/system16_sndhrdw.c drivers/outrun.c drivers/sharrier.c machine/polepos_machine.c
vidhrdw/polepos_vidhrdw.c sndhrdw/polepos_sndhrdw.c drivers/polepos.c
vidhrdw/rallyx_vidhrdw.c drivers/rallyx.c vidhrdw/taitoic.c sndhrdw/taitosnd.c
machine/cchip.c vidhrdw/taito_z_vidhrdw.c drivers/taito_z.c vidhrdw/topspeed_vidhrdw.c
drivers/topspeed.c vidhrdw/konamiic.c vidhrdw/wecleman_vidhrdw.c drivers/wecleman.c
machine/turbo_machine.c vidhrdw/turbo_vidhrdw.c drivers/turbo.c vidhrdw/sspeedr_vidhrdw.c
drivers/sspeedr.c vidhrdw/firetrk_vidhrdw.c drivers/firetrk.c vidhrdw/f1gp_vidhrdw.c
drivers/f1gp.c machine/grchamp_machine.c vidhrdw/grchamp_vidhrdw.c drivers/grchamp.c
vidhrdw/megasys1_vidhrdw.c vidhrdw/crshrace_vidhrdw.c drivers/crshrace.c
machine/buggychl_machine.c vidhrdw/buggychl_vidhrdw.c drivers/buggychl.c machine/mcr.c
sndhrdw/mcr_sndhrdw.c vidhrdw/mcr3_vidhrdw.c drivers/mcr3.c sndhrdw/trackfld_sndhrdw.c
vidhrdw/hyperspt_vidhrdw.c drivers/hyperspt.c vidhrdw/ssrj_vidhrdw.c drivers/ssrj.c
machine/carpolo_machine.c vidhrdw/carpolo_vidhrdw.c drivers/carpolo.c
machine/wrally_machine.c vidhrdw/wrally_vidhrdw.c drivers/wrally.c vidhrdw/crtc6845.c
machine/atarigen.c machine/slapstic.c vidhrdw/atarimo_vidhrdw.c sndhrdw/atarijsa.c
vidhrdw/atarisy2_vidhrdw.c drivers/atarisy2.c vidhrdw/nemesis_vidhrdw.c drivers/nemesis.c
vidhrdw/travrusa_vidhrdw.c drivers/travrusa.c machine/toaplan1_machine.c
vidhrdw/toaplan1_vidhrdw.c drivers/toaplan1.c machine/vsnes_machine.c
vidhrdw/vsnes_vidhrdw.c vidhrdw/ppu2c03b.c drivers/vsnes.c vidhrdw/atarisy1_vidhrdw.c
drivers/atarisy1.c machine/btime_machine.c vidhrdw/btime_vidhrdw.c drivers/btime.c
vidhrdw/fastlane_vidhrdw.c drivers/fastlane.c drivers/safarir.c sndhrdw/irem.c
vidhrdw/carjmbre_vidhrdw.c drivers/carjmbre.c vidhrdw/atarirle_vidhrdw.c
vidhrdw/atarig1_vidhrdw.c drivers/atarig1.c machine/asic65.c vidhrdw/atarig42_vidhrdw.c
drivers/atarig42.c sndhrdw/cinemat_sndhrdw.c vidhrdw/cinemat_vidhrdw.c drivers/cinemat.c
machine/leland_machine.c sndhrdw/leland_sndhrdw.c vidhrdw/leland_vidhrdw.c
drivers/leland.c drivers/ataxx.c drivers/aburner.c drivers/megasys1.c
machine/konami_machine.c sndhrdw/rastan_sndhrdw.c drivers/system16.c
sndhrdw/williams_sndhrdw.c
""".split()

CPUS = "Z80 8080 M6502 M6800 M6802 M6803 M6808 M68705 M6809 M68000 Z8000 I8039 N7751 T11 N2A03 M68010 HD6309 I186 I86 CCPU M68EC020 TMS32010".split()
SOUNDS = """
CUSTOM SAMPLES DAC DISCRETE AY8910 YM2203 YM2151_ALT YM2610 YM2610B YM3812 YM3526 SN76477
SN76496 YM2413 YM2612 YM3438 RF5C68 NAMCO ADPCM OKIM6295 MSM5205 MSM5232 TMS5220 VLM5030
UPD7759 HC55516 K007232 SEGAPCM POKEY K005289 K051649 YM3812 NES
""".split()

# --- tanda extra (resolver.py) ---
import json
_x = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'extra.json')
if os.path.exists(_x):
    _e = json.load(open(_x))
    GAMES += [g for g in _e['games'] if g not in GAMES]
    DRIVERS_SRC += [f for f in _e['sources'] if f not in DRIVERS_SRC]
    CPUS += _e['cpus']; SOUNDS += _e['sounds']

# --- driver.c ---
orig = os.path.join(src, 'driver.c.orig')
if not os.path.exists(orig):
    shutil.copy(os.path.join(src, 'driver.c'), orig)
lines = open(orig, encoding='latin-1').read().split('\n')
cut = lines.index('#else\t/* DRIVER_RECURSIVE */')
body = lines[:cut + 1] + ['', '\t/* juegos de coches (mame2003 Triforce) */']
body += ['\tDRIVER( %s )' % g for g in GAMES]
body += ['', '#endif\t/* DRIVER_RECURSIVE */', '', '#endif\t/* TINY_COMPILE */', '']
open(os.path.join(src, 'driver.c'), 'w', encoding='latin-1').write('\n'.join(body))

# --- Makefile.common ---
morig = os.path.join(root, 'Makefile.common.orig')
if not os.path.exists(morig):
    shutil.copy(os.path.join(root, 'Makefile.common'), morig)
mk = open(morig, encoding='latin-1').read().split('\n')
out = []
skipping = False
for l in mk:
    m = re.match(r'^#?(CPUS|SOUNDS)\+=(\w+)@', l)
    if m:
        keep = m.group(2) in (CPUS if m.group(1) == 'CPUS' else SOUNDS)
        out.append(('' if keep else '#') + '%s+=%s@' % (m.group(1), m.group(2)))
        continue
    if l.startswith('SOURCES_C += $(CORE_DIR)/vidhrdw/dkong_vidhrdw.c'):
        skipping = True
        out.append('SOURCES_C += ' + ' \\\n\t'.join('$(CORE_DIR)/' + f for f in DRIVERS_SRC)
                   + ' \\\n\t$(CORE_DIR)/driver.c $(CORE_DIR)/cheat.c')
        continue
    if skipping:
        if 'driver.c $(CORE_DIR)/cheat.c' in l:
            skipping = False
        continue
    out.append(l)
open(os.path.join(root, 'Makefile.common'), 'w', encoding='latin-1').write('\n'.join(out))
missing = [f for f in DRIVERS_SRC if not os.path.exists(os.path.join(src, f))]
print('juegos', len(GAMES), 'fuentes', len(DRIVERS_SRC), 'faltan', missing)
