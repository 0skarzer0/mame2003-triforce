#!/bin/bash
# Se ejecuta dentro del chroot de devkitPro: compila el frontend y enlaza el nucleo.
set -e
export DEVKITPRO=/opt/devkitpro DEVKITPPC=/opt/devkitpro/devkitPPC
P=$DEVKITPPC/bin/powerpc-eabi-
M=/root/src/mame2003Wii
O=/root/src/tfout
mkdir -p $O
${P}gcc -O2 -mogc -mcpu=750 -meabi -mhard-float -fno-asynchronous-unwind-tables -fno-unwind-tables -DGEKKO -Wall -Wno-unused \
  -I$DEVKITPRO/libogc/include -I$M/src/libretro \
  -c /root/src/frontend/main.c -o $O/main.o
${P}gcc -mogc -mcpu=750 -meabi -mhard-float -Wl,-Map,$O/mame.map \
  $O/main.o $M/mame2003_libretro_ngc.a \
  -L$DEVKITPRO/libogc/lib/cube -L$DEVKITPRO/portlibs/ppc/lib -Wl,-e,tf_entry -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc -lfat -lz -logc -lm -o $O/mame.elf
$DEVKITPRO/tools/bin/elf2dol $O/mame.elf $O/mame.dol
${P}size $O/mame.elf
ls -la $O/mame.dol
