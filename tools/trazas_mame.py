# Añade trazas (printf) a los fallos de arranque de mame.c. Uso: python3 trazas_mame.py <mame.c.orig> <mame.c>
import re, sys
s = open(sys.argv[1], encoding='latin-1').read()
s = re.sub(r'goto (cant_[a-z_]+);', r'{ printf("fallo: \1\\n"); goto \1; }', s)
s = s.replace('if (Machine->drv->video_start && (*Machine->drv->video_start)())',
              'if (Machine->drv->video_start && (printf("video_start...\\n"), (*Machine->drv->video_start)()))')
open(sys.argv[2], 'w', encoding='latin-1').write(s)
