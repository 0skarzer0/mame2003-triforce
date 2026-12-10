# mame2003 (0.78) en Sega Triforce

MAME 0.78 (núcleo libretro [netux79/mame2003Wii](https://github.com/netux79/mame2003Wii)) compilado para la
GameCube de una **Sega Triforce Type 1**, con un frontend propio, para jugar a juegos de coches en un mueble con
volante. Las ROMs van en una FAT16 dentro de la misma imagen de la DIMM. Forma parte de
[triforce-crazytaxi](https://github.com/0skarzer0/triforce-crazytaxi).

No incluye ROMs, BIOS, SegaBoot ni imágenes.

## Estado
| Dónde | Resultado |
|---|---|
| Dolphin (modo Triforce) | Menú y juegos (Out Run, Hang-On, Pole Position, Chase H.Q....) con mandos |
| Placa real | Menú con las ROMs de la DIMM y mandos JVS del mueble (volante analógico incluido). Juegos sin probar aún |

## Lo aprendido en la placa real
- **Apploader y `boot.id` de Type 1** (`tools/tf_type1.py`): con los de GameCube se queda en "Now loading".
- **Claves del lector**: la DIMM se lee con comandos DI cifrados. Las claves buenas son las que deja SegaBoot en
  0x80000000/4/8, no las de la cabecera (esas solo valen en Dolphin). `tf_entry` (punto de entrada del ELF) las copia
  antes de que libogc borre esa zona. Ojo: la placa entra en **modo real** (hay que usar direcciones físicas) y
  `PPCEarlyInit` invalida la caché sin volcarla (hace falta `dcbf`).
- **JVS**: el paquete SI 0x70 a la placa base lleva una suma de control en el byte 127 (`~` suma de los bytes 0-126).
  Sin ella la placa contesta todo a ceros. Dolphin no la comprueba. Además la transferencia (128 bytes de ida y
  128 de vuelta) tarda varios milisegundos: se lanza sin esperar y la respuesta se recoge en el cuadro siguiente.
- **Reinicio al enviar otro juego** (probado en la placa): la NetDIMM deja las órdenes de la Pi en un buzón de la DIMM
  (tamaño de la DIMM − 7 MB; 0x1F900000 en una de 512 MB). El tamaño y la firma `GCAM` se leen en la media board
  (DI 0x80000040). Cada medio segundo el programa lanza el comando DI inmediato 0xAB (`Execute`, como la biblioteca
  de Sega) y lee los 32 bytes del buzón; si hay una petición (u16 LE en +2 distinto de 0, sin el bit 0x80 del
  byte 3), contesta en buzón+0x20 con la misma cabecera y el bit 0x80, y se reinicia. Antes de enviar, la Pi pide
  "modo host", y eso basta. Leer el buzón sin el `Execute` previo cuelga el lector.
- Al apagar, la DIMM se vacía: conviene ponerlo como juego por defecto de la DIMM en la WiPi para que la Pi lo
  envíe sola al encender.

## Compilar
- `patches/mame2003Wii-triforce.patch`: cambios al núcleo sobre netux79/mame2003Wii `cf060a2` (plataforma `ngc`,
  lista de juegos de coches, memoria, mandos). `tools/gen.py` regenera `driver.c` y `Makefile.common`.
- `frontend/`: frontend libretro (DIMM, vídeo GX, audio, JVS, menú). `build.sh` enlaza con devkitPPC + libogc.
- `tools/empaquetar.py mame.dol salida.bin`: paquete netboot + FAT con las ROMs en DIMM+0x1000000 + Type 1.
  Necesita [cdmn1/triforce-ikrg](https://github.com/cdmn1/triforce-ikrg) en `TRIFORCE_IKRG` y las ROMs (set 0.78) en
  `MAME_ROMS` (`MAME/ROMS/*.zip`).
- `tools/rehacer.sh` es el guion del entorno de desarrollo (chroot de devkitPro en WSL); hay que adaptar las rutas.

## Agradecimientos
- Equipo de MAME y [netux79/mame2003Wii](https://github.com/netux79/mame2003Wii) (licencia de MAME: uso no comercial).
- [devkitPro](https://devkitpro.org/) (devkitPPC, libogc).
- [cdmn1/triforce-ikrg](https://github.com/cdmn1/triforce-ikrg) y [Dolphin](https://github.com/dolphin-emu/dolphin).
