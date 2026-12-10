#!/bin/bash
# Recompila el frontend dentro del chroot, copia el DOL y reempaqueta la imagen de la DIMM.
set -e
wsl -e bash -lc 'cp /mnt/d/mejoresGameCube/mame2003tf/frontend/main.c /mnt/d/mejoresGameCube/mame2003tf/frontend/build.sh ~/dkp-root/root/src/frontend/; chroot ~/dkp-root /bin/bash -lc "bash /root/src/frontend/build.sh 2>&1 | grep -E \"error|mame.dol\""; cp ~/dkp-root/root/src/tfout/mame.dol /mnt/d/mejoresGameCube/mame2003tf/mame2003tf.dol'
cd /d/mejoresGameCube && python -I mame2003tf/empaquetar.py mame2003tf/mame2003tf.dol pruebas/mame2003tf.bin | tail -1
