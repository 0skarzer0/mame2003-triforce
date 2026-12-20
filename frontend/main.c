/*
 * mame2003 (0.78) para Triforce: frontend libretro minimo.
 *  - ROMs: imagen FAT16 dentro de la DIMM (lectura DI cifrada de Triforce), montada como "dimm:".
 *  - Video: GX, textura RGB565 escalada a pantalla completa (con rotacion).
 *  - Audio: DMA del AI a 48 kHz estereo, con bufer circular.
 *  - Mandos: JVS de la placa base (botones + volante/pedales analogicos) y, ademas,
 *    mando de GameCube en los puertos 2-4 (para probar en Dolphin).
 */
#include <gccore.h>
#include <ogc/si.h>
#include <ogc/lwp_watchdog.h>
#include <ogc/disc_io.h>
#include <fat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>
#include <sys/stat.h>
#include "libretro.h"

static u32 mem_free_kb(void);
static int start_g = -1;
static u32 aram_base, aram_end, aram_top;

/* ---------------------------------------------------------------- claves y DIMM */
#ifndef KEY_A
#define KEY_A 0x4756534Au   /* bytes 0..11 de la cabecera del disco (GVSJ8P...) */
#define KEY_B 0x38500000u
#define KEY_C 0x01000000u
#endif
/* Claves del lector (cifrado de los comandos DI de Triforce: la media board descifra con su clave y la multiplica
 * por la semilla del comando; con semilla 1 no cambia).
 * - tf_entry (punto de entrada del ELF, -Wl,-e,tf_entry) copia 0x80000000..0x8000001F antes de que libogc lo borre
 *   (la libreria de Sega guarda ahi la clave del proximo comando);
 * - dimm_sync() prueba varias hipotesis y se queda con la que lee bien el sector de arranque de la FAT (55 AA). */
u32 tf_lowmem[8] __attribute__((aligned(32))) = { 0x5A5A5A5A, 0x5A5A5A5A, 0x5A5A5A5A, 0x5A5A5A5A, 0x5A5A5A5A, 0x5A5A5A5A, 0x5A5A5A5A, 0x5A5A5A5A };
static u32 key_a = KEY_A, key_b = KEY_B, key_c = KEY_C;
__asm__(".section .text\n"
        ".globl tf_entry\n"
        "tf_entry:\n"
        /* en la placa se entra en modo real (MSR[DR]=0): entonces direcciones fisicas */
        "  lis 3,0x8000\n"
        "  lis 7,tf_lowmem@ha\n"
        "  addi 7,7,tf_lowmem@l\n"
        "  mfmsr 9\n"
        "  andi. 9,9,0x10\n"
        "  bne 2f\n"
        "  clrlwi 3,3,2\n"
        "  clrlwi 7,7,2\n"
        "2:\n"
        "  mr 10,7\n"
        "  li 8,8\n"
        "  mtctr 8\n"
        "1:\n"
        "  lwz 4,0(3)\n"
        "  stw 4,0(7)\n"
        "  addi 3,3,4\n"
        "  addi 7,7,4\n"
        "  bdnz 1b\n"
        "  dcbf 0,10\n"           /* PPCEarlyInit invalida la cache: volcar la copia a memoria */
        "  sync\n"
        "  b __app_start\n"
        ".previous\n");

#ifndef FATBASE
#define FATBASE 0x01000000u /* offset de la imagen FAT dentro de la DIMM */
#endif

#define DI ((volatile u32 *)0xCC006000)
#define PI_RESET ((volatile u32 *)0xCC003024)
static u8 bounce[0x10000] __attribute__((aligned(32)));
static u32 di_last_sr;
static u32 di_tmo = 50000000u;   /* vueltas de espera de un comando DI */

/* comando DI cifrado con semilla 1; dir 0 = lectura (DMA al procesador), 1 = escritura */
static bool di_cmd(u32 op, u32 w1, u32 w2, void *buf, u32 len, int dir)
{
    if (dir) DCFlushRange(buf, len); else DCInvalidateRange(buf, len);
    DI[0] = 0x54;                         /* borra TC/DE/BRK, interrupciones desactivadas */
    DI[2] = ((1u << 16) | op) ^ key_a;
    DI[3] = w1 ^ key_b;
    DI[4] = w2 ^ key_c;
    DI[5] = (u32)buf & 0x1FFFFFFF;
    DI[6] = len;
    __asm__ volatile("sync" ::: "memory");
    DI[7] = 3 | (dir ? 4 : 0);
    __asm__ volatile("sync" ::: "memory");
    for (u32 n = 0; n < di_tmo; n++)
        if (!(DI[7] & 1)) {
            di_last_sr = DI[0];
            if (!dir) DCInvalidateRange(buf, len);
            return !(di_last_sr & 0x04);  /* DEINT = error del dispositivo */
        }
    di_last_sr = 0xFFFFFFFF;
    return false;
}

/* comando DI inmediato, sin DMA (lo usa la biblioteca de Sega para el Execute 0xAB de la media board) */
static bool di_imm(u32 op, u32 w1, u32 w2)
{
    DI[0] = 0x54;
    DI[2] = ((1u << 16) | op) ^ key_a;
    DI[3] = w1 ^ key_b;
    DI[4] = w2 ^ key_c;
    __asm__ volatile("sync" ::: "memory");
    DI[7] = 1;
    __asm__ volatile("sync" ::: "memory");
    for (u32 n = 0; n < di_tmo; n++)
        if (!(DI[7] & 1)) { di_last_sr = DI[0]; return !(di_last_sr & 0x04); }
    di_last_sr = 0xFFFFFFFF;
    return false;
}

static bool di_read(u32 offset, u32 len, void *dst) { return di_cmd(0xA8, offset >> 2, len, dst, len, 0); }

static bool __attribute__((unused)) di_write(u32 offset, u32 len, const void *src)
{
    return di_cmd(0xAA, offset >> 2, len, (void *)src, len, 1);
}

static void di_reset(void)
{
    u32 v = *PI_RESET;
    *PI_RESET = (v & ~4u) | 1u;
    udelay(12);
    *PI_RESET = v | 5u;
    udelay(200000);
}

static int dimm_try(void)
{
    u8 *b = bounce;
    memset(b, 0, 512);
    if (!di_read(FATBASE, 512, b)) return 0;
    return b[510] == 0x55 && b[511] == 0xAA;
}

static char dimm_sync_msg[160];
static bool dimm_sync(void)
{
    static u8 inq[32] __attribute__((aligned(32)));
    const char *res[5];
    int ok = 0, n = 0;
    /* 1: claves que dejo SegaBoot en 0x80000000 */
    if (tf_lowmem[0] != 0x5A5A5A5A && (tf_lowmem[0] | tf_lowmem[1] | tf_lowmem[2])) {
        key_a = tf_lowmem[0]; key_b = tf_lowmem[1]; key_c = tf_lowmem[2];
        ok = dimm_try(); res[n++] = ok ? "1 OK" : "1 no";
    } else res[n++] = "1 -";
    /* 2: reset del lector + 2 comandos de relleno + claves de la cabecera */
    if (!ok) {
        key_a = KEY_A; key_b = KEY_B; key_c = KEY_C;
        di_reset();
        di_cmd(0x12, 0, 32, inq, 32, 0);
        di_cmd(0x12, 0, 32, inq, 32, 0);
        ok = dimm_try(); res[n++] = ok ? "2 OK" : "2 no";
    }
    /* 3: reset + cabecera, sin relleno */
    if (!ok) {
        di_reset();
        ok = dimm_try(); res[n++] = ok ? "3 OK" : "3 no";
    }
    /* 4: reset + claves a cero */
    if (!ok) {
        key_a = key_b = key_c = 0;
        di_reset();
        ok = dimm_try(); res[n++] = ok ? "4 OK" : "4 no";
    }
    char *m = dimm_sync_msg; m[0] = 0;
    for (int i = 0; i < n; i++) { strcat(m, res[i]); strcat(m, "  "); }
    sprintf(m + strlen(m), "DISR %08x", (unsigned)di_last_sr);
    return ok;
}

/* ---------------------------------------------------------------- diagnostico
 * (la escritura en la zona de trabajo de la DIMM, 0x1F000000, no llega a la Pi en la placa real) */
#include <tuxedo/ppc/exception.h>

static u32 tf_mark_n;
static void tf_mark(const char *paso)
{
    (void)paso; (void)di_write;   /* en la placa real la escritura en la DIMM no llega a la Pi: solo se cuenta */
    ++tf_mark_n;
}

/* informe de excepcion pintado a mano en el XFB (la pantalla de libogc se queda en blanco en la Triforce):
 * columna izquierda: excepcion, paso, PC, LR, DAR, DSISR, MSR, r1, r3; derecha: LR de la pila. */
static GXRModeObj *rmode;
static void *xfb;
static const u16 tf_hexfont[16] = {
    0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249,
    0x7BEF, 0x7BCF, 0x2BED, 0x6BAE, 0x7927, 0x6B6E, 0x79E7, 0x79E4 };
static void tf_box(int x, int y, int w, int h, u32 c)
{
    u32 *fb = (u32 *)xfb; int fw = rmode->fbWidth;
    for (int j = y; j < y + h && j < rmode->xfbHeight; j++)
        for (int i = x & ~1; i < x + w && i < fw; i += 2) fb[(j * fw + i) >> 1] = c;
}
static void tf_hex(int x, int y, u32 v)
{
    for (int d = 0; d < 8; d++) {
        u16 g = tf_hexfont[(v >> (28 - 4 * d)) & 15];
        for (int r = 0; r < 5; r++)
            for (int c = 0; c < 3; c++)
                if (g & (1 << (14 - r * 3 - c))) tf_box(x + d * 20 + c * 6, y + r * 6, 6, 6, 0xEB80EB80);
    }
}

static PPCExcptPanicFn tf_old_panic;
static void tf_panic(unsigned exid, PPCContext *ctx)
{
    u32 dar, dsisr;
    __asm__ volatile("mfspr %0,19" : "=r"(dar));
    __asm__ volatile("mfspr %0,18" : "=r"(dsisr));
    if (!xfb || !rmode) { if (tf_old_panic) tf_old_panic(exid, ctx); for (;;) ; }
    VIDEO_SetBlack(FALSE);
    tf_box(0, 0, rmode->fbWidth, rmode->xfbHeight, 0x10801080);
    tf_box(0, 0, rmode->fbWidth, 12, 0x515A51F0);
    u32 izq[9] = { exid, tf_mark_n, ctx->pc, ctx->lr, dar, dsisr, ctx->msr, ctx->gpr[1], ctx->gpr[3] };
    for (int i = 0; i < 9; i++) tf_hex(30, 24 + i * 40, izq[i]);
    u32 sp = ctx->gpr[1];
    for (int i = 0; i < 11 && sp >= 0x80000000u && sp < 0x81800000u && !(sp & 3); i++) {
        tf_hex(340, 24 + i * 40, ((u32 *)sp)[1]);
        sp = ((u32 *)sp)[0];
    }
    for (;;) ;
}

static bool dimm_ok(void) { return true; }
static bool dimm_no(void) { return false; }
static bool dimm_read(sec_t sector, sec_t count, void *buf)
{
    u8 *out = buf;
    while (count) {
        sec_t n = count > sizeof(bounce) / 512 ? sizeof(bounce) / 512 : count;
        if (((u32)out & 31) == 0) {
            if (!di_read(FATBASE + sector * 512, n * 512, out)) return false;
        } else {
            if (!di_read(FATBASE + sector * 512, n * 512, bounce)) return false;
            memcpy(out, bounce, n * 512);
        }
        out += n * 512; sector += n; count -= n;
    }
    return true;
}
static bool dimm_write(sec_t s, sec_t c, const void *b) { (void)s; (void)c; (void)b; return false; }

static const DISC_INTERFACE dimm_io = {
    0x44494D4D, FEATURE_MEDIUM_CANREAD,
    dimm_ok, dimm_ok, dimm_read, dimm_write, dimm_ok, dimm_ok
};

/* ---------------------------------------------------------------- JVS */
static u32 si_out[32] __attribute__((aligned(32)));
static u32 si_in[32] __attribute__((aligned(32)));
static volatile int si_done;
static int si_busy;
static u64 si_t0;
static u32 jvs_nok, jvs_nto, jvs_nrej;   /* respuestas recibidas, plazos vencidos, envios rechazados */
static void si_cb(s32 chan, u32 type) { (void)chan; (void)type; si_done = 1; }

/* lanza un paquete 0x70 (comando 0x40 = JVS) sin esperar: la respuesta se recoge con jvs_wait / jvs_poll */
static int jvs_start(const u8 *frame, u8 len)
{
    u8 *o = (u8 *)si_out;
    memset(si_out, 0, sizeof(si_out));
    memset(si_in, 0, sizeof(si_in));
    o[0] = 0x70; o[1] = 2 + len; o[2] = 0x40; o[3] = len;
    memcpy(o + 4, frame, len);
    /* la placa base real exige la suma de control en el ultimo byte: ~(suma de los 127 anteriores)
     * (biblioteca de Sega de Mario Kart GP; Dolphin no la comprueba) */
    { u8 sum = 0; for (int i = 0; i < 127; i++) sum += o[i]; o[127] = (u8)~sum; }
    DCFlushRange(si_out, sizeof(si_out));
    si_done = 0;
    if (!SI_Transfer(SI_CHAN0, si_out, 128, si_in, 128, si_cb, 0)) { jvs_nrej++; return 0; }
    si_busy = 1; si_t0 = gettime();
    return 1;
}

/* 1 = respuesta lista, 0 = sigue en curso, -1 = plazo vencido (300 ms) */
static int jvs_check(void)
{
    if (!si_busy) return -1;
    if (si_done) { si_busy = 0; jvs_nok++; return 1; }
    if (ticks_to_millisecs(gettime() - si_t0) > 300) { si_busy = 0; jvs_nto++; return -1; }
    return 0;
}

static int jvs_transfer(const u8 *frame, u8 len)
{
    if (si_busy) { int r; while (!(r = jvs_check())) ; }
    if (!jvs_start(frame, len)) return 0;
    int r; while (!(r = jvs_check())) ;
    return r > 0;
}

static int jvs_unescape(const u8 *s, int n, u8 *d, int cap)
{
    int w = 0;
    for (int i = 0; i < n; i++) {
        u8 v = s[i];
        if (v == 0xD0) { if (++i >= n) return -1; v = s[i] + 1; }
        if (w >= cap) return -1;
        d[w++] = v;
    }
    return w;
}

/* estado de entrada comun */
static u8 jvs_sys, jvs_p1[2], jvs_p2[2];
static u16 jvs_an[4];
static int jvs_ok, jvs_analog, jvs_stage;

static void jvs_init(void)
{
    static const u8 reset[] = {0xE0, 0xFF, 0x03, 0xF0, 0xD9, 0xCB};  /* reset del bus (dos veces) */
    static const u8 addr[] = {0xE0, 0xFF, 0x03, 0xF1, 0x01, 0xF4};   /* asigna la direccion 1 */
    jvs_transfer(reset, sizeof(reset));
    jvs_transfer(reset, sizeof(reset));
    jvs_transfer(addr, sizeof(addr));
}

static void jvs_parse(void)
{
    jvs_ok = 0; jvs_stage = 2;
    const u8 *r = (const u8 *)si_in;
    if (r[0] != 0x01 || r[2] != 0x40 || r[4] != 0xE0) return;
    jvs_stage = 3;
    u8 d[48];
    int n = jvs_unescape(r + 5, r[3] - 1, d, sizeof(d));
    /* d: 00 len status | 01 sys p1a p1b p2a p2b | 01 a0h a0l a1h a1l ... | sum */
    if (n < 9 || d[0] != 0x00 || d[2] != 0x01 || d[3] != 0x01) return;
    jvs_stage = 4;
    jvs_sys = d[4]; jvs_p1[0] = d[5]; jvs_p1[1] = d[6]; jvs_p2[0] = d[7]; jvs_p2[1] = d[8];
    jvs_ok = 1;
    if (n >= 18 && d[9] == 0x01) {
        for (int i = 0; i < 4; i++) jvs_an[i] = (d[10 + 2 * i] << 8) | d[11 + 2 * i];
        /* Dolphin devuelve 0x8000 fijo en todos: sin volante real */
        if (!(jvs_an[0] == 0x8000 && jvs_an[1] == 0x8000 && jvs_an[2] == 0x8000)) jvs_analog = 1;
    }
}

static void jvs_poll(void)
{
    static int fails;
    /* 20 02 02: switches 2 jugadores x 2 bytes; 22 04: 4 canales analogicos */
    static const u8 f[9] = {0xE0, 0x01, 0x06, 0x20, 0x02, 0x02, 0x22, 0x04, 0x01 + 0x06 + 0x20 + 0x02 + 0x02 + 0x22 + 0x04};
    int r = jvs_check();
    if (r == 0) return;                   /* la anterior sigue en curso */
    if (r > 0) jvs_parse(); else { jvs_ok = 0; jvs_stage = 1; }
    if (!jvs_ok && ++fails >= 120) { fails = 0; jvs_init(); }
    jvs_start(f, 9);
}

/* ---------------------------------------------------------------- libretro: callbacks */
#include <stdarg.h>
static int log_to_screen = 1;
static void log_cb(enum retro_log_level level, const char *fmt, ...)
{
    if (!log_to_screen || level < RETRO_LOG_WARN) return;
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
}
static unsigned pix_fmt = RETRO_PIXEL_FORMAT_0RGB1555, rotation;
static const char *sysdir = "dimm:/MAME";

static bool env_cb(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: pix_fmt = *(const unsigned *)data; return true;
    case RETRO_ENVIRONMENT_SET_ROTATION: rotation = *(const unsigned *)data; return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **)data = sysdir; return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        if (!strcmp(v->key, "mame2003-frameskip")) v->value = "-1";   /* automatico */
        else if (!strcmp(v->key, "mame2003-skip_disclaimer")) v->value = "enabled";
        else if (!strcmp(v->key, "mame2003-skip_warnings")) v->value = "enabled";
        else if (!strcmp(v->key, "mame2003-sample_rate")) v->value = "48000";
        else v->value = NULL;
        return v->value != NULL;
    }
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = log_cb; return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool *)data = false; return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL: return true;
    default: return false;
    }
}

/* --- video */
static GXRModeObj *rmode;
static void *xfb;
static void *gp_fifo;
static u16 *tex;                 /* 512x512 RGB565 en baldosas 4x4 */
static GXTexObj texobj;
static int tex_w, tex_h, tex_scan = -1, have_frame;
extern int tf_auto_level, tf_speed_pct, tf_drawn_fps;
static u32 tf_drawn;   /* cuadros pintados (para el indicador del MAME) */
static u8 vf_sharp[7] = {0, 0, 0, 63, 0, 0, 0};   /* copia sin filtro vertical (coeficientes de 6 bits: 64 = 0) */

/* contador de fps: cuadros pintados por segundo; la GPU lo dibuja como una textura
   pequena (32x8 RGB565) encima del juego, en la esquina superior izquierda */
static int show_fps = 1, fps_val = -1, fps_count, fps_built = -2, fps_n;
static u64 fps_t0;
static u16 fpstex[32 * 8] __attribute__((aligned(32)));
static GXTexObj fpsobj;
static const u16 font3x5[10] = { 0x7B6F, 0x2492, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF };

static int at_frames;
static void fps_tick(void)
{
    u64 now = gettime();
    fps_count++; at_frames++;
    if (!fps_t0) fps_t0 = now;
    u32 ms = ticks_to_millisecs(now - fps_t0);
    if (ms >= 1000) {
        fps_val = fps_count * 1000 / ms;
        fps_count = 0; fps_t0 = now;
    }
    if (fps_val < 0 || fps_val == fps_built) return;
    char d[8]; snprintf(d, sizeof(d), "%d", fps_val > 999 ? 999 : fps_val);
    fps_n = strlen(d);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) {
            int dg = (x - 1) / 4, col = (x - 1) % 4, row = y - 1;
            int on = x >= 1 && dg < fps_n && col < 3 && row >= 0 && row < 5 &&
                     ((font3x5[d[dg] - '0'] >> (14 - row * 3 - col)) & 1);
            fpstex[((y >> 2) * 8 + (x >> 2)) * 16 + (y & 3) * 4 + (x & 3)] = on ? 0xFFFF : 0x0000;
        }
    DCFlushRange(fpstex, sizeof(fpstex));
    GX_InitTexObj(&fpsobj, fpstex, 32, 8, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjLOD(&fpsobj, GX_NEAR, GX_NEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
    fps_built = fps_val;
}

static void draw_fps(void)
{
    if (!show_fps || fps_built < 0) return;
    float tw = fps_n * 4 + 1, th = 7, S = 3;           /* texeles usados y escala */
    float x0 = 8 / 320.0f - 1, y0 = 1 - 8 / 240.0f;
    float x1 = x0 + tw * S / 320.0f, y1 = y0 - th * S / 240.0f;
    float u = tw / 32, v = th / 8;
    GX_LoadTexObj(&fpsobj, GX_TEXMAP0);
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
    GX_Position2f32(x0, y0); GX_TexCoord2f32(0, 0);
    GX_Position2f32(x1, y0); GX_TexCoord2f32(u, 0);
    GX_Position2f32(x1, y1); GX_TexCoord2f32(u, v);
    GX_Position2f32(x0, y1); GX_TexCoord2f32(0, v);
    GX_End();
}

static void video_cb(const void *data, unsigned w, unsigned h, size_t pitch)
{
    if (!data || w > 512 || h > 512) return;
    fps_tick();
    int tw = (w + 3) & ~3, th = (h + 3) & ~3;
    for (unsigned by = 0; by < (unsigned)th; by += 4)
        for (unsigned bx = 0; bx < (unsigned)tw; bx += 4) {
            u16 *t = tex + (by * tw) + bx * 4;
            for (int y = 0; y < 4; y++)
                for (int x = 0; x < 4; x++) {
                    unsigned sx = bx + x, sy = by + y;
                    u16 c = 0;
                    if (sx < w && sy < h) {
                        if (pix_fmt == RETRO_PIXEL_FORMAT_XRGB8888) {
                            u32 p = ((const u32 *)((const u8 *)data + sy * pitch))[sx];
                            c = ((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x1F);
                        } else
                            c = ((const u16 *)((const u8 *)data + sy * pitch))[sx];
                    }
                    *t++ = c;
                }
        }
    DCFlushRange(tex, tw * th * 2);
    tf_drawn++;
    /* horizontales de hasta 240 lineas: pixel exacto, cada linea al doble y scanlines; el resto como antes */
    int scan = !(rotation & 1) && h <= 240;
    if (tw != tex_w || th != tex_h || scan != tex_scan) {
        tex_w = tw; tex_h = th; tex_scan = scan;
        GX_InitTexObj(&texobj, tex, tw, th, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);
        GX_InitTexObjLOD(&texobj, scan ? GX_NEAR : GX_LINEAR, scan ? GX_NEAR : GX_LINEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
    }
    have_frame = 1;
    /* recorta al area util (w,h) */
    static float u1, v1;
    u1 = (float)w / tw; v1 = (float)h / th;
    GX_InvalidateTexAll();
    GX_LoadTexObj(&texobj, GX_TEXMAP0);
    GX_SetViewport(0, 0, rmode->fbWidth, rmode->efbHeight, 0, 1);
    GX_SetCopyFilter(rmode->aa, rmode->sample_pattern, GX_TRUE, scan ? vf_sharp : rmode->vfilter);
    float ytop = 1, ybot = -1, xr = 1;
    /* verticales (girados, o mas altos que anchos): proporcion 3:4 en la pantalla 4:3, centrados con bandas
       negras a los lados (ancho 9/16), sin estirar en horizontal */
    if ((rotation & 1) || h > w) {
        xr = 0.5625f;
        GX_SetCopyClear((GXColor){0, 0, 0, 0xff}, 0x00ffffff);
    }
    if (scan) {   /* 2 lineas de pantalla por linea del juego, centrado en vertical */
        float hh = (float)(2 * h) / rmode->efbHeight;
        ytop = hh; ybot = -hh;
        GX_SetCopyClear((GXColor){0, 0, 0, 0xff}, 0x00ffffff);
    }
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
    /* esquinas en pantalla (-1..1) con la textura rotada segun 'rotation' (en sentido antihorario) */
    float uv[4][2] = {{0, 0}, {u1, 0}, {u1, v1}, {0, v1}};
    float pos[4][2] = {{-xr, ytop}, {xr, ytop}, {xr, ybot}, {-xr, ybot}};
    for (int i = 0; i < 4; i++) {
        int k = (i + 4 - rotation) & 3;
        GX_Position2f32(pos[i][0], pos[i][1]);
        GX_TexCoord2f32(uv[k][0], uv[k][1]);
    }
    GX_End();
    if (scan) {
        /* oscurece la segunda linea de pantalla de cada linea del juego (negro al 60 %):
           textura 4x4 de rayas (filas 1 y 3 negras semitransparentes) repetida en vertical */
        static u16 scantex[16] __attribute__((aligned(32)));
        static GXTexObj scanobj;
        static int scan_init;
        if (!scan_init) {
            for (int i = 0; i < 16; i++) scantex[i] = ((i / 4) & 1) ? 0x4000 : 0x0000;  /* RGB5A3: alfa 4/7, negro */
            DCFlushRange(scantex, sizeof(scantex));
            GX_InitTexObj(&scanobj, scantex, 4, 4, GX_TF_RGB5A3, GX_REPEAT, GX_REPEAT, GX_FALSE);
            GX_InitTexObjLOD(&scanobj, GX_NEAR, GX_NEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
            scan_init = 1;
        }
        GX_InvalidateTexAll();
        GX_LoadTexObj(&scanobj, GX_TEXMAP0);
        GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
        float vr = h / 2.0f;   /* 4 filas de textura = 2 lineas del juego */
        GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
        GX_Position2f32(-1, ytop); GX_TexCoord2f32(0, 0);
        GX_Position2f32(1, ytop); GX_TexCoord2f32(1, 0);
        GX_Position2f32(1, ybot); GX_TexCoord2f32(1, vr);
        GX_Position2f32(-1, ybot); GX_TexCoord2f32(0, vr);
        GX_End();
        GX_SetTevOp(GX_TEVSTAGE0, GX_REPLACE);
        GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
    }
    GX_DrawDone();
    GX_CopyDisp(xfb, GX_TRUE);
    GX_Flush();
}

static void gx_setup(void)
{
    gp_fifo = memalign(32, 256 * 1024);
    memset(gp_fifo, 0, 256 * 1024);
    GX_Init(gp_fifo, 256 * 1024);
    GXColor bg = {0, 0, 0, 0xff};
    GX_SetCopyClear(bg, 0x00ffffff);
    GX_SetViewport(0, 0, rmode->fbWidth, rmode->efbHeight, 0, 1);
    f32 yscale = GX_GetYScaleFactor(rmode->efbHeight, rmode->xfbHeight);
    u32 xfbh = GX_SetDispCopyYScale(yscale);
    GX_SetScissor(0, 0, rmode->fbWidth, rmode->efbHeight);
    GX_SetDispCopySrc(0, 0, rmode->fbWidth, rmode->efbHeight);
    GX_SetDispCopyDst(rmode->fbWidth, xfbh);
    GX_SetCopyFilter(rmode->aa, rmode->sample_pattern, GX_TRUE, rmode->vfilter);
    GX_SetFieldMode(rmode->field_rendering, ((rmode->viHeight == 2 * rmode->xfbHeight) ? GX_ENABLE : GX_DISABLE));
    GX_SetPixelFmt(GX_PF_RGB8_Z24, GX_ZC_LINEAR);
    GX_SetCullMode(GX_CULL_NONE);
    GX_SetDispCopyGamma(GX_GM_1_0);

    GX_ClearVtxDesc();
    GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
    GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XY, GX_F32, 0);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
    GX_SetNumChans(0);
    GX_SetNumTexGens(1);
    GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
    GX_SetNumTevStages(1);
    GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLORNULL);
    GX_SetTevOp(GX_TEVSTAGE0, GX_REPLACE);
    GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
    GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);

    Mtx44 p; Mtx m;
    guOrtho(p, 1, -1, -1, 1, 0, 10);
    GX_LoadProjectionMtx(p, GX_ORTHOGRAPHIC);
    guMtxIdentity(m);
    GX_LoadPosMtxImm(m, GX_PNMTX0);
    GX_SetCurrentMtx(GX_PNMTX0);
    tex = memalign(32, 512 * 512 * 2);
}

/* --- audio: bufer circular de muestras estereo (pares de s16) */
#define RING 16384               /* pares; potencia de 2 */
#define CHUNK 800                /* pares por bloque DMA (16,7 ms a 48 kHz) */
static u32 ring[RING];
static volatile u32 rd, wr;
static u32 dmabuf[2][CHUNK] __attribute__((aligned(32)));
static int dmacur;

static void audio_dma_cb(void)
{
    u32 *b = dmabuf[dmacur];
    for (int i = 0; i < CHUNK; i++)
        b[i] = (rd != wr) ? ring[rd++ & (RING - 1)] : 0;
    DCFlushRange(b, sizeof(dmabuf[0]));
    AUDIO_InitDMA((u32)b, sizeof(dmabuf[0]));
    dmacur ^= 1;
}

static size_t audio_batch_cb(const int16_t *data, size_t frames)
{
    const u32 *p = (const u32 *)data;
    for (size_t i = 0; i < frames; i++) {
        if (wr - rd >= RING - 1) break;
        ring[wr & (RING - 1)] = p[i];
        wr++;
    }
    return frames;
}
static void audio_sample_cb(int16_t l, int16_t r) { int16_t s[2] __attribute__((aligned(4))) = {l, r}; audio_batch_cb(s, 1); }

static void audio_setup(void)
{
    AUDIO_Init(NULL);
    AUDIO_SetDSPSampleRate(AI_SAMPLERATE_48KHZ);
    AUDIO_RegisterDMACallback(audio_dma_cb);
    memset(dmabuf, 0, sizeof(dmabuf));
    DCFlushRange(dmabuf, sizeof(dmabuf));
    AUDIO_InitDMA((u32)dmabuf[0], sizeof(dmabuf[0]));
    dmacur = 1;
    AUDIO_StartDMA();
}

/* --- entrada */
static u32 pad_held[4];
static s8 pad_sx[4], pad_sy[4];
static u8 pad_trl[4], pad_trr[4];

static int in_game;
static void cab_update(void);
/* ---------------------------------------------------------------- envio nuevo desde la Pi
 * La NetDIMM no puede reiniciar la Triforce por si sola: es el programa quien debe hacerlo. Cada ~0,5 s se lee la
 * cabecera de la imagen en la DIMM; si las lecturas fallan varias veces seguidas o la cabecera cambia, es que la Pi
 * esta subiendo otro juego: reinicio en caliente (como encender), SegaBoot arranca y carga lo que llegue. */
static u32 mb_reads, mb_errs, mb_changes;
/* Reinicio de la placa SIN reiniciar el lector (bit 2 del registro PI 0xCC003024 a 1).
 * SYS_HOTRESET de libogc (y el hot reset del SDK) ponen ese bit a 0 y reinician tambien el lector, y entonces
 * SegaBoot puede decir "media board is not found" o quedarse en negro. Mario Kart GP, al recibir otro juego,
 * escribe 7 (nada en reinicio) y recarga sin tocar el lector. Aqui: esperar a que el lector este libre,
 * apagar el video y bajar solo los bits de sistema (0 y 1). */
static void tf_reboot(void)
{
    for (u32 n = 0; n < 50000000u && (DI[7] & 1); n++) ;
    u32 msr;
    __asm__ volatile("mfmsr %0; rlwinm %0,%0,0,17,15; mtmsr %0" : "=r"(msr));   /* sin interrupciones */
    *(volatile u16 *)0xCC002002 = 0;      /* VI apagado, como el SDK */
    PI_RESET[0] = 7;
    __asm__ volatile("sync" ::: "memory");
    for (u32 n = 0; n < 100000u; n++) __asm__ volatile("nop");
    PI_RESET[0] = 4;                      /* sistema en reinicio, lector intacto */
    __asm__ volatile("sync" ::: "memory");
    for (u32 n = 0; n < 20000000u; n++) __asm__ volatile("nop");
    SYS_ResetSystem(SYS_HOTRESET, 0, 0);  /* respaldo: el reinicio de libogc (el que funciono el 10-dic) */
    for (;;) ;
}

/* Buzon de la NetDIMM (como Mario Kart GP, biblioteca de Sega 0x80251640/0x802503b4/0x8024ff28):
 *  - leer 32 bytes en 0x80000040: tamano de la DIMM (LE) + "GCAM"; si no esta, escribir 01 00 .. y reintentar
 *  - parametro del Execute: 1 si el bit 0x100 del u16 LE de 0x80000000 esta a 0
 *  - buzon = tamano - 0x700000: +0x00 peticiones de la NetDIMM, +0x20 respuestas del juego
 *  - cada sondeo: Execute (DI 0xAB, (param<<8)|0xAB, 0, 4) y leer 32 bytes del buzon; u16 LE en +2 != 0 y sin el
 *    bit 0x80 del byte 3 = peticion. El paquete 7 (modo host, lo manda la Pi antes de enviar) hace que el juego
 *    conteste y llame a OSResetSystem. */
static u8 bz_buf[32] __attribute__((aligned(32)));
static int bz_st;           /* 0 preparando, 1 sondeando, -1 desactivado (el lector no contesta) */
static u32 bz_base, bz_param, bz_try, bz_n, bz_pk;
static u8 bz_last[8];

static bool bz_exec(void) { return di_imm((bz_param << 8) | 0xAB, 0, 4); }

static void bz_poll(void)
{
    if (bz_st < 0) return;
    u32 old = di_tmo;
    di_tmo = 3000000u;
    bool ok = true;
    if (bz_st == 0) {
        memset(bz_buf, 0, 32);
        if (!(ok = di_read(0x80000000u, 32, bz_buf))) goto fin;
        bz_param = ((bz_buf[0] | bz_buf[1] << 8) & 0x100) ? 0 : 1;
        memset(bz_buf, 0, 32);
        if (!(ok = di_read(0x80000040u, 32, bz_buf))) goto fin;
        if (!memcmp(bz_buf + 4, "GCAM", 4)) {
            u32 sz = bz_buf[0] | bz_buf[1] << 8 | bz_buf[2] << 16 | (u32)bz_buf[3] << 24;
            bz_base = sz - 0x700000u;
            bz_st = 1;
        } else {
            memset(bz_buf, 0, 32); bz_buf[0] = 1;
            ok = di_write(0x80000040u, 32, bz_buf);
            if (++bz_try > 20) bz_st = -2;
        }
        goto fin;
    }
    if (!(ok = bz_exec())) goto fin;
    memset(bz_buf, 0, 32);
    if (!(ok = di_read(bz_base, 32, bz_buf))) goto fin;
    bz_n++;
    if ((bz_buf[2] | bz_buf[3]) && !(bz_buf[3] & 0x80)) {
        /* Cualquier peticion reinicia (asi funciono el 10-dic con mame-buzon1); solo se ignora la 0x17
         * (set_time_hack de timehack.py, cada 5 min), venga en el byte 2 o en el 3. El filtro "solo el
         * manejador 7 del grupo 0" de Mario Kart no reaccionaba al envio de la Pi (20-dic). */
        bool rst = bz_buf[2] != 0x17 && (bz_buf[3] & 0x7F) != 0x17;
        bz_pk++;
        memcpy(bz_last, bz_buf, 8);
        /* respuesta: la misma cabecera con el bit 0x80 del byte 3, como los manejadores de Sega */
        static u8 rsp[32] __attribute__((aligned(32)));
        memset(rsp, 0, 32);
        rsp[0] = bz_buf[0]; rsp[1] = bz_buf[1]; rsp[2] = bz_buf[2]; rsp[3] = bz_buf[3] | 0x80;
        for (int t = 0; t < 10; t++) {         /* esperar a que la casilla de respuestas este libre */
            bz_exec();
            memset(bz_buf, 0, 32);
            if (!di_read(bz_base + 0x20, 32, bz_buf) || !(bz_buf[2] | bz_buf[3])) break;
        }
        bz_exec();
        di_write(bz_base + 0x20, 32, rsp);
        bz_exec();
        if (!rst) goto fin;
        printf("\x1b[2J\x1b[3;3H La NetDIMM pide reiniciar (paquete %02x %02x %02x %02x %02x %02x %02x %02x)\n"
               "   reiniciando...\n", bz_last[0], bz_last[1], bz_last[2], bz_last[3], bz_last[4], bz_last[5],
               bz_last[6], bz_last[7]);
        for (int i = 0; i < 90; i++) VIDEO_WaitVSync();
        tf_reboot();
    }
fin:
    di_tmo = old;
    if (!ok) bz_st = -1;
}

/* boton de reset de la GameCube: la media board lo "pulsa" cuando la NetDIMM pide reiniciar (los juegos lo atienden) */
static volatile int rst_flag;
static u32 rst_seen;
static void rst_cb(u32 irq, void *ctx) { (void)irq; (void)ctx; rst_flag = 1; }
static void mb_watch(void)
{
    static u8 buf[32] __attribute__((aligned(32)));
    static int rst_prev = -1;
    int down = SYS_ResetButtonDown() ? 1 : 0;
    if (rst_prev < 0) rst_prev = down;    /* solo cuenta el cambio: la linea podria estar fija en la Triforce */
    int edge = down && !rst_prev;
    rst_prev = down;
    /* tapa del lector (DICVR): la media board la "abre" cuando la NetDIMM pide reiniciar; la biblioteca de Sega
     * (manejador de interrupciones del lector de Mario Kart GP) lo atiende reiniciandose */
    static int cvr_init, cvr_prev;
    u32 cvr = DI[1];
    if (!cvr_init) { DI[1] = 4; cvr_prev = cvr & 1; cvr_init = 1; cvr = DI[1]; }
    int cover = (cvr & 4) || ((cvr & 1) && !cvr_prev);
    cvr_prev = cvr & 1;
    if (cover) rst_seen |= 0x100;
    if (rst_flag || edge || cover) {
        rst_seen++;
        printf("\x1b[2J\x1b[3;3H Reset pedido por la NetDIMM (%s): reiniciando...\n", cover ? "tapa" : "boton");
        VIDEO_WaitVSync(); VIDEO_WaitVSync();
        tf_reboot();
    }
    static u8 base[32];
    static int have, frames, errrow, chrow;
    if (++frames < 30) return;
    frames = 0;
    memset(buf, 0, sizeof(buf));
    mb_reads++;
    int bad = 0;
    if (!di_read(0, 32, buf)) { mb_errs++; errrow++; }
    else {
        errrow = 0;
        if (!have) { memcpy(base, buf, 32); have = 1; }
        else if (memcmp(base, buf, 32)) { mb_changes++; bad = 1; }
    }
    bz_poll();
    chrow = bad ? chrow + 1 : 0;
    if (errrow >= 3 || chrow >= 2) {
        printf("\x1b[2J\x1b[3;3H La Pi esta enviando otro juego: reiniciando...\n");
        VIDEO_WaitVSync(); VIDEO_WaitVSync();
        tf_reboot();
    }
}

static void input_poll_cb(void)
{
    mb_watch();
    jvs_poll();
    PAD_ScanPads();
    for (int i = 0; i < 4; i++) {
        pad_held[i] = PAD_ButtonsHeld(i);
        pad_sx[i] = PAD_StickX(i); pad_sy[i] = PAD_StickY(i);
        pad_trl[i] = PAD_TriggerL(i); pad_trr[i] = PAD_TriggerR(i);
    }
    if (in_game) cab_update();
}

/* JVS jugador: byte0 = start service up down left right b1 b2 ; byte1 = b3 b4 b5 b6 ... */
static int jvs_button(int port, unsigned id)
{
    if (!jvs_ok || port > 1) return 0;
    const u8 *p = port ? jvs_p2 : jvs_p1;
    switch (id) {
    case RETRO_DEVICE_ID_JOYPAD_START: return (p[0] & 0x80) != 0;
    case RETRO_DEVICE_ID_JOYPAD_UP: return (p[0] & 0x20) != 0;
    case RETRO_DEVICE_ID_JOYPAD_DOWN: return (p[0] & 0x10) != 0;
    case RETRO_DEVICE_ID_JOYPAD_LEFT: return (p[0] & 0x08) != 0;
    case RETRO_DEVICE_ID_JOYPAD_RIGHT: return (p[0] & 0x04) != 0;
    case RETRO_DEVICE_ID_JOYPAD_B: return (p[0] & 0x02) != 0;   /* boton 1 de MAME */
    case RETRO_DEVICE_ID_JOYPAD_Y: return (p[0] & 0x01) != 0;   /* boton 2 */
    case RETRO_DEVICE_ID_JOYPAD_X: return (p[1] & 0x80) != 0;   /* boton 3 */
    case RETRO_DEVICE_ID_JOYPAD_A: return (p[1] & 0x40) != 0;   /* boton 4 */
    case RETRO_DEVICE_ID_JOYPAD_SELECT: return (p[0] & 0x40) != 0; /* service = moneda */
    }
    return 0;
}

static int pad_button(int port, unsigned id)
{
    u32 h = pad_held[port];
    switch (id) {
    case RETRO_DEVICE_ID_JOYPAD_START: return (h & PAD_BUTTON_START) != 0;
    case RETRO_DEVICE_ID_JOYPAD_UP: return (h & PAD_BUTTON_UP) || pad_sy[port] > 50;
    case RETRO_DEVICE_ID_JOYPAD_DOWN: return (h & PAD_BUTTON_DOWN) || pad_sy[port] < -50;
    case RETRO_DEVICE_ID_JOYPAD_LEFT: return (h & PAD_BUTTON_LEFT) || pad_sx[port] < -50;
    case RETRO_DEVICE_ID_JOYPAD_RIGHT: return (h & PAD_BUTTON_RIGHT) || pad_sx[port] > 50;
    case RETRO_DEVICE_ID_JOYPAD_B: return (h & PAD_BUTTON_A) != 0;
    case RETRO_DEVICE_ID_JOYPAD_Y: return (h & PAD_BUTTON_B) != 0;
    case RETRO_DEVICE_ID_JOYPAD_X: return (h & PAD_BUTTON_X) != 0;
    case RETRO_DEVICE_ID_JOYPAD_A: return (h & PAD_BUTTON_Y) != 0;
    case RETRO_DEVICE_ID_JOYPAD_SELECT: return (h & PAD_TRIGGER_Z) != 0;
    }
    return 0;
}

/* ---- mueble (jugador 1) ----
   Cada mando llega al MAME por separado (nombres en el nucleo: libretro/joystick.c) y las combinaciones
   estan en las asignaciones por defecto del MAME (inptport.c):
     volante = izq/der (o eje analogico), acelerador = boton 1, freno = boton 2,
     palanca arriba = boton 3, palanca abajo = boton 4, Start = Start y moneda,
     palanca arriba/abajo + Start = arriba/abajo, freno + Start = menu del MAME,
     acelerador + Start = salto de cuadros (auto, 0..5).
   Aqui solo queda lo que el MAME no puede hacer: Start mantenido 3 s = volver al selector y, dentro
   del menu del MAME, mover el cursor con repeticion lenta (acelerador = aceptar, freno = volver). */
int tf_ui_active(void);
int tf_game_controls(int *gear_mode, int gear_btns[4], int *ngears);

static int want_exit;
static int gctl, start_hold, gas_prev = 1, brake_prev = 1;
static u32 vpad;                       /* bits = RETRO_DEVICE_ID_JOYPAD_* */
static u32 at_pad;                     /* pulsaciones del modo de prueba automatica */
static u8 pulse[16];                   /* cuadros que queda pulsado cada boton */
static int wheel_v, gas_v, brake_v;    /* -32767..32767 y 0..32767 */
#define BIT(id) (1u << (id))
#define THR 9000

static int raw(unsigned id) { return jvs_button(0, id) || pad_button(0, id) || pad_button(1, id); }

static void cab_reset(void)
{
    int gm, gb[4], ng;
    gctl = tf_game_controls(&gm, gb, &ng);
    start_hold = 0;
    want_exit = 0; vpad = 0;
    gas_prev = brake_prev = 1;
    memset(pulse, 0, sizeof(pulse));
}

static void cab_update(void)
{
    /* entradas fisicas */
    int l = raw(RETRO_DEVICE_ID_JOYPAD_LEFT), r = raw(RETRO_DEVICE_ID_JOYPAD_RIGHT);
    if (jvs_analog) {
        wheel_v = (int)jvs_an[0] - 0x8000;
        gas_v = jvs_an[1] >> 1; brake_v = jvs_an[2] >> 1;
    } else {
        wheel_v = pad_sx[1] * 256; gas_v = pad_trr[1] * 128; brake_v = pad_trl[1] * 128;
    }
    if (l) wheel_v = -32767;
    if (r) wheel_v = 32767;
    if (raw(RETRO_DEVICE_ID_JOYPAD_B)) gas_v = 32767;
    if (raw(RETRO_DEVICE_ID_JOYPAD_Y)) brake_v = 32767;
    int gas = gas_v > THR, brake = brake_v > THR;
    int up = raw(RETRO_DEVICE_ID_JOYPAD_UP), down = raw(RETRO_DEVICE_ID_JOYPAD_DOWN);
    int st = raw(RETRO_DEVICE_ID_JOYPAD_START);
    u32 v = 0;

    /* Start mantenido 3 s: volver al selector */
    start_hold = st ? start_hold + 1 : 0;
    if (start_hold == 180) want_exit = 1;

    if (tf_ui_active()) {
        /* menu del MAME: palanca arriba/abajo, volante izquierda/derecha, acelerador = aceptar, freno = volver.
           Pulsaciones sueltas (MAME repite muy deprisa); si se mantiene, repite cada 8 cuadros tras 30 */
        static int ui_hold[4];
        int ui_in[4] = { up, down, wheel_v < -THR, wheel_v > THR };
        static const u8 ui_id[4] = { RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
                                     RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT };
        for (int i = 0; i < 4; i++) {
            if (!ui_in[i] || st) { ui_hold[i] = 0; continue; }
            int n = ui_hold[i]++;
            if (n == 0 || (n >= 30 && (n - 30) % 8 == 0)) pulse[ui_id[i]] = 2;
        }
        if (gas && !gas_prev && !st) pulse[RETRO_DEVICE_ID_JOYPAD_L] = 2;     /* aceptar (UI Select) */
        if (brake && !brake_prev && !st) pulse[RETRO_DEVICE_ID_JOYPAD_R] = 2; /* volver (UI Cancel) */
        if (st) {   /* freno + Start cierra el menu */
            v |= BIT(RETRO_DEVICE_ID_JOYPAD_START);
            if (brake) v |= BIT(RETRO_DEVICE_ID_JOYPAD_Y);
        }
    } else {
        if (!(gctl & 4)) {   /* volante digital */
            if (wheel_v < -THR) v |= BIT(RETRO_DEVICE_ID_JOYPAD_LEFT);
            if (wheel_v > THR) v |= BIT(RETRO_DEVICE_ID_JOYPAD_RIGHT);
        }
        if (gas) v |= BIT(RETRO_DEVICE_ID_JOYPAD_B);
        if (brake) v |= BIT(RETRO_DEVICE_ID_JOYPAD_Y);
        if (up) v |= BIT(RETRO_DEVICE_ID_JOYPAD_X);
        if (down) v |= BIT(RETRO_DEVICE_ID_JOYPAD_A);
        if (st) v |= BIT(RETRO_DEVICE_ID_JOYPAD_START);
    }
    gas_prev = gas; brake_prev = brake;
    for (int i = 0; i < 16; i++)
        if (pulse[i]) { v |= BIT(i); pulse[i]--; }
    vpad = v;
}

static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id)
{
    if (port > 3) return 0;
    if (device == RETRO_DEVICE_JOYPAD) {
        if (port == 0 && in_game) return ((vpad | at_pad) >> id) & 1;
        /* menu del selector y jugador 2: lectura directa (jugador 1 tambien con el mando del puerto 2) */
        int v = jvs_button(port, id) || pad_button(port, id);
        if (port == 0) v = v || pad_button(1, id);
        return v;
    }
    if (device == RETRO_DEVICE_ANALOG && port == 0 && in_game) {
        if (index == RETRO_DEVICE_INDEX_ANALOG_LEFT && id == RETRO_DEVICE_ID_ANALOG_X) return wheel_v;
        if (index == RETRO_DEVICE_INDEX_ANALOG_LEFT && id == RETRO_DEVICE_ID_ANALOG_Y && (gctl & 8)) return -gas_v;
        if (index == RETRO_DEVICE_INDEX_ANALOG_RIGHT && id == RETRO_DEVICE_ID_ANALOG_Y) return -gas_v;   /* PEDAL */
        if (index == RETRO_DEVICE_INDEX_ANALOG_RIGHT && id == RETRO_DEVICE_ID_ANALOG_X) return -brake_v; /* PEDAL2 */
    }
    return 0;
}


/* ---------------------------------------------------------------- menu */
extern const struct GameDriver *drivers[];
struct GameDriver { const char *source_file; const struct GameDriver *clone_of; const char *name; const void *bios; const char *description; const char *year; const char *manufacturer; };

#define MAXG 256
static char names[MAXG][16];
static const char *descs[MAXG];
static const struct GameDriver *gdrv[MAXG];
static int ngames;

static void scan_games(void)
{
    char path[64];
    struct stat st;
    for (int i = 0; drivers[i] && ngames < MAXG; i++) {
        snprintf(path, sizeof(path), "dimm:/MAME/ROMS/%s.zip", drivers[i]->name);
        if (stat(path, &st) == 0) {
            strncpy(names[ngames], drivers[i]->name, 15);
            descs[ngames] = drivers[i]->description;
            gdrv[ngames] = drivers[i];
            ngames++;
        }
    }
}

/* preview 192x144 YUY2 en dimm:/MAME/SNAP/<juego>.yuv (o la del juego padre) */
#define SNAP_W 192
#define SNAP_H 144
#define SNAP_X 432
#define SNAP_Y 100
static u32 snapbuf[SNAP_W / 2 * SNAP_H];

static int load_snap(const char *name)
{
    char p[64];
    snprintf(p, sizeof(p), "dimm:/MAME/SNAP/%s.yuv", name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    int ok = fread(snapbuf, 1, sizeof(snapbuf), f) == sizeof(snapbuf);
    fclose(f);
    return ok;
}

static void draw_snap(int g)
{
    const struct GameDriver *d = gdrv[g];
    int ok = load_snap(d->name);
    if (!ok && d->clone_of && d->clone_of->name) ok = load_snap(d->clone_of->name);
    u32 *fb = (u32 *)xfb;
    int stride = rmode->fbWidth / 2;
    for (int y = -2; y < SNAP_H + 2; y++)
        for (int x = -1; x < SNAP_W / 2 + 1; x++) {
            u32 v = 0xEB80EB80;   /* marco blanco */
            if (y >= 0 && y < SNAP_H && x >= 0 && x < SNAP_W / 2)
                v = ok ? snapbuf[y * (SNAP_W / 2) + x] : 0x10801080;
            fb[(SNAP_Y + y) * stride + SNAP_X / 2 + x] = v;
        }
    /* ano y fabricante debajo (columna de consola ~52) */
    printf("\x1b[%d;%dH%.4s %.19s", (SNAP_Y + SNAP_H + 12) / 16 + 1, (SNAP_X - 20) / 8 + 1,
           d->year ? d->year : "", d->manufacturer ? d->manufacturer : "");
    if (!ok) printf("\x1b[%d;%dH(sin imagen)", (SNAP_Y + SNAP_H / 2) / 16, (SNAP_X - 20) / 8 + 7);
}

static int menu_buttons(void)
{
    input_poll_cb();
    int b = 0;
    for (unsigned id = 0; id < 16; id++)
        if (input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, id)) b |= 1 << id;
    return b;
}

static int menu(void)
{
    static int sel;
    int prev = ~0, delay = 0;
    for (;;) {
        printf("\x1b[2J\x1b[2;2H mame2003 (0.78) Triforce\n\n");
        int top = sel > 14 ? sel - 14 : 0;
        for (int i = top; i < ngames && i < top + 18; i++)
            printf(" %s %-9s %.36s\n", i == sel ? ">" : " ", names[i], descs[i]);
        if (!ngames) printf("  No hay ROMs en dimm:/MAME/ROMS\n");
        printf("\n  palanca: elegir   START o acelerador: jugar\n");
        printf("  en juego: START 3 s = volver aqui   freno + START = menu MAME\n");
        if (ngames) draw_snap(sel);
        for (int fr = 0;; fr++) {
            VIDEO_WaitVSync();
            int b = menu_buttons();
            int pressed = b & ~prev;
            if (b && b == prev && ++delay > 20) { pressed = b; delay = 16; }
            if (b != prev) delay = 0;
            prev = b;
            if (!ngames) continue;
            if (pressed & (1 << RETRO_DEVICE_ID_JOYPAD_DOWN)) { sel = (sel + 1) % ngames; break; }
            if (pressed & (1 << RETRO_DEVICE_ID_JOYPAD_UP)) { sel = (sel + ngames - 1) % ngames; break; }
            if (pressed & ((1 << RETRO_DEVICE_ID_JOYPAD_START) | (1 << RETRO_DEVICE_ID_JOYPAD_B))) {
                /* espera a soltar para que el juego no reciba la pulsacion */
                while (menu_buttons()) VIDEO_WaitVSync();
                return sel;
            }
        }
    }
}

/* ---------------------------------------------------------------- main */
/* ---------------------------------------------------------------- ARAM
   16 MB que la CPU no ve directamente: solo por DMA. El nucleo aparca ahi las ROM de graficos
   ya descodificadas (tf_aram_evict_dispose) y las recupera si un driver las vuelve a pedir. */
static u8 aram_bounce[64 * 1024] ATTRIBUTE_ALIGN(32);
static u32 aram_used_kb;
extern void tf_aram_forget(void);

static void aram_dma(u32 dir, u32 mram, u32 aaddr, u32 len)
{
    AR_StartDMA(dir, mram, aaddr, len);
    while (AR_GetDMAStatus()) ;
}

void tf_aram_reset(void) { aram_top = aram_base; aram_used_kb = 0; }

unsigned int tf_aram_put(const void *src, unsigned int len)
{
    u32 need = (len + 31) & ~31u;
    if (!aram_base || aram_top + need > aram_end) return 0;
    u32 a = aram_top;
    for (u32 off = 0; off < len; off += sizeof(aram_bounce)) {
        u32 n = len - off < sizeof(aram_bounce) ? len - off : sizeof(aram_bounce);
        memcpy(aram_bounce, (const u8 *)src + off, n);
        u32 n32 = (n + 31) & ~31u;
        DCFlushRange(aram_bounce, n32);
        aram_dma(AR_MRAMTOARAM, (u32)aram_bounce, a + off, n32);
    }
    aram_top += need;
    aram_used_kb = (aram_top - aram_base) >> 10;
    return a;
}

void tf_aram_get(void *dst, unsigned int aaddr, unsigned int len)
{
    for (u32 off = 0; off < len; off += sizeof(aram_bounce)) {
        u32 n = len - off < sizeof(aram_bounce) ? len - off : sizeof(aram_bounce);
        u32 n32 = (n + 31) & ~31u;
        DCInvalidateRange(aram_bounce, n32);
        aram_dma(AR_ARAMTOMRAM, (u32)aram_bounce, aaddr + off, n32);
        memcpy((u8 *)dst + off, aram_bounce, n);
    }
}

static void aram_init(void)
{
    aram_base = (AR_Init(NULL, 0) + 31) & ~31u;
    aram_end = AR_GetSize();
    if (aram_end <= aram_base) aram_base = 0;
    tf_aram_reset();
}

/* registro del primer malloc que falla (enlazado con --wrap=malloc,calloc,realloc) */
void *__real_malloc(size_t); void *__real_calloc(size_t, size_t); void *__real_realloc(void *, size_t);
static u32 oom_size, oom_used, oom_peak;
static void oom_note(size_t n)
{
    struct mallinfo mi = mallinfo();
    if (!oom_size) { oom_size = n; oom_used = mi.uordblks; }
}
static u32 big_sz[40], big_use[40]; static int nbig;
static void peak_note_n(size_t n) { struct mallinfo mi = mallinfo(); if ((u32)mi.uordblks > oom_peak) oom_peak = mi.uordblks;
    if (n >= 200000 && nbig < 40) { big_sz[nbig] = n; big_use[nbig++] = mi.uordblks; } }
void *__wrap_malloc(size_t n) { void *p = __real_malloc(n); if (!p && n) oom_note(n); else if (n > 65536) peak_note_n(n); return p; }
void *__wrap_calloc(size_t a, size_t b) { void *p = __real_calloc(a, b); if (!p && a * b) oom_note(a * b); else if (a * b > 65536) peak_note_n(a * b); return p; }
void *__wrap_realloc(void *o, size_t n) { void *p = __real_realloc(o, n); if (!p && n) oom_note(n); else if (n > 65536) peak_note_n(n); return p; }

/* memoria libre real: lo que queda de arena sin pedir a sbrk + huecos libres del heap
   (sondear con malloc no sirve: malloc no falla aunque no quede memoria) */
static u32 mem_free_kb(void)
{
    struct mallinfo mi = mallinfo();
    u32 top = (u32)sbrk(0), hi = (u32)SYS_GetArena1Hi();
    return ((hi > top ? hi - top : 0) + (u32)mi.fordblks) >> 10;
}

static void on_exit_hang(void)
{
    printf("\n  El nucleo ha terminado (exit). Memoria libre: %u KB\n", mem_free_kb());
    for (;;) VIDEO_WaitVSync();
}

/* ---------------------------------------------------------------- prueba automatica
   Si existe dimm:/MAME/autotest.txt (con el indice inicial), arranca cada juego, mete moneda y START,
   pisa el acelerador y mide los fps entre los segundos 8 y 16. Tabla en pantalla:
   numero = fps medios, ERR = no carga. */
static short at_res[MAXG];
static void at_table(int cur)
{
    printf("\x1b[2J\x1b[1;1H autotest  %d/%d  (fps medios en partida; ERR = no carga; .. = pendiente)", cur, ngames);
    for (int i = 0; i < ngames; i++) {
        int col = i / 25, row = i % 25;
        printf("\x1b[%d;%dH%-8.8s", row + 3, col * 12 + 1, names[i]);
        if (at_res[i] == -1) printf("ERR");
        else if (at_res[i] == -2) printf("..");
        else if (at_res[i] == -3) printf("  ");
        else printf("%3d", at_res[i]);
    }
}

static u32 at_free(void) { return mem_free_kb(); }

static void autotest(int start, int count)
{
    int end = start + count; if (end > ngames) end = ngames;
    for (int i = 0; i < ngames; i++) at_res[i] = (i < start || i >= end) ? -3 : -2;
    log_to_screen = 0;
    for (int g = start; g < end; g++) {
        CON_Init(xfb, 20, 20, rmode->fbWidth, rmode->xfbHeight, rmode->fbWidth * VI_DISPLAY_PIX_SZ);
        at_table(g);
        printf("\x1b[28;1H probando %d %s  (libre %u KB)", g, names[g], at_free());
        static char path[64];
        snprintf(path, sizeof(path), "dimm:/MAME/ROMS/%s.zip", names[g]);
        struct retro_game_info info = {path, NULL, 0, NULL};
        rotation = 0; tex_w = tex_h = 0;
        oom_size = oom_used = oom_peak = 0; nbig = 0;
        tf_aram_forget();
        if (!retro_load_game(&info)) { at_res[g] = -1; continue; }
        rd = wr = 0; log_to_screen = 0;
        fps_t0 = 0; fps_val = -1; fps_count = 0;
        cab_reset(); in_game = 1;
        u64 t0 = gettime();
        int n0 = 0, counting = 0;
        for (;;) {
            u32 ms = ticks_to_millisecs(gettime() - t0);
            at_pad = 0;
            if (ms > 4000 && ms < 4300) at_pad |= BIT(RETRO_DEVICE_ID_JOYPAD_SELECT);
            if (ms > 5000 && ms < 5300) at_pad |= BIT(RETRO_DEVICE_ID_JOYPAD_START);
            if (ms > 6000) at_pad |= BIT(RETRO_DEVICE_ID_JOYPAD_B);
            if (ms >= 8000 && !counting) { counting = 1; n0 = at_frames; }
            if (ms >= 16000) { at_res[g] = (at_frames - n0 + 4) / 8; break; }
            retro_run();
            VIDEO_WaitVSync();
        }
        at_pad = 0; in_game = 0;
        retro_unload_game();
        rd = wr = 0;
    }
    CON_Init(xfb, 20, 20, rmode->fbWidth, rmode->xfbHeight, rmode->fbWidth * VI_DISPLAY_PIX_SZ);
    at_table(end);
    printf("\x1b[28;1H autotest terminado %d-%d  (libre %u KB)", start, end - 1, at_free());
    for (;;) VIDEO_WaitVSync();
}

int main(void)
{
    tf_old_panic = PPCExcptCurPanicFn;
    PPCExcptCurPanicFn = tf_panic;
    tf_mark("main");
    VIDEO_Init();
    rmode = &TVNtsc480Prog;   /* el monitor del mueble es de 31 kHz */
    xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode));
    VIDEO_Configure(rmode);
    VIDEO_SetNextFramebuffer(xfb);
    VIDEO_SetBlack(FALSE);
    VIDEO_Flush();
    VIDEO_WaitVSync();
    if (rmode->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();
    /* 2 s en negro antes de seguir: en la placa real hace falta esta espera tras SegaBoot
       (sin ella se queda en negro); antes era la pantalla azul de diagnostico, ya quitada */
    for (u32 i = 0; i < (u32)rmode->fbWidth * rmode->xfbHeight / 2; i++) ((u32 *)xfb)[i] = 0x10801080;   /* negro */
    for (int i = 0; i < 120; i++) VIDEO_WaitVSync();
    CON_Init(xfb, 20, 20, rmode->fbWidth, rmode->xfbHeight, rmode->fbWidth * VI_DISPLAY_PIX_SZ);
    tf_mark("video ok");
    printf("\n  mame2003 Triforce: arrancando\n  PAD_Init...\n");
    PAD_Init();
    SYS_SetResetCallback(rst_cb);
    SI_DisablePolling(0x80000000); /* canal 0 = placa base: sin sondeo de mando (Sega no lo sondea) */
    tf_mark("jvs_init");
    printf("  jvs_init...\n");
    jvs_init();
    printf("  jvs_init hecho\n");
    atexit(on_exit_hang);

    tf_mark("fatMount");
    printf("\n  memoria 0x80000000: %08x %08x %08x %08x\n                      %08x %08x %08x %08x\n",
           tf_lowmem[0], tf_lowmem[1], tf_lowmem[2], tf_lowmem[3], tf_lowmem[4], tf_lowmem[5], tf_lowmem[6], tf_lowmem[7]);
    if (!dimm_sync()) {   /* solo se ve si falla */
        printf("  sincronia con la DIMM: %s -> MAL\n  claves %08x %08x %08x\n", dimm_sync_msg, key_a, key_b, key_c);
        for (int i = 0; i < 300; i++) VIDEO_WaitVSync();
    }
    for (int i = 0; i < 180; i++) VIDEO_WaitVSync();   /* la pausa de antes tras la sincronia (por si la placa la necesita) */
    printf("\n  montando la DIMM...\n");
    if (!fatMount("dimm", &dimm_io, 0, 8, 64)) {
        printf("  ERROR: no se pudo montar la FAT de la DIMM (offset %#x)\n", FATBASE);
        for (;;) VIDEO_WaitVSync();
    }
    retro_set_environment(env_cb);
    retro_set_video_refresh(video_cb);
    retro_set_audio_sample(audio_sample_cb);
    retro_set_audio_sample_batch(audio_batch_cb);
    retro_set_input_poll(input_poll_cb);
    retro_set_input_state(input_state_cb);
    tf_mark("aram_init");
    aram_init();
    tf_mark("retro_init");
    retro_init();
    tf_mark("scan_games");
    scan_games();
    tf_mark("gx_setup");
    gx_setup();
    tf_mark("audio_setup");
    audio_setup();
    tf_mark("menu");
    { FILE *f = fopen("dimm:/MAME/autotest.txt", "r");
      if (f) {
          char kw[16] = "", nm[16] = "";
          int st = 0, n = 999;
          if (fscanf(f, "%15s", kw) == 1 && !strcmp(kw, "JUEGO")) {
              /* "JUEGO <nombre>": arranca ese juego directamente (diagnostico) */
              if (fscanf(f, "%15s", nm) == 1)
                  for (int i = 0; i < ngames; i++) if (!strcmp(names[i], nm)) start_g = i;
          } else {
              rewind(f);
              if (fscanf(f, "AUTOTEST %d %d", &st, &n) < 1) st = 0;
              fclose(f); f = NULL;
              autotest(st, n);
          }
          if (f) fclose(f);
      } }

    for (;;) {
        CON_Init(xfb, 20, 20, rmode->fbWidth, rmode->xfbHeight, rmode->fbWidth * VI_DISPLAY_PIX_SZ);
        int g = start_g >= 0 ? start_g : menu();
        start_g = -1;
        static char path[64];
        snprintf(path, sizeof(path), "dimm:/MAME/ROMS/%s.zip", names[g]);
        printf("\x1b[2J\x1b[2;2H cargando %s (%s)...\n", names[g], descs[g]);
        struct retro_game_info info = {path, NULL, 0, NULL};
        rotation = 0; tex_w = tex_h = 0;
        oom_size = oom_used = oom_peak = 0; nbig = 0;
        tf_aram_forget();
        if (!retro_load_game(&info)) {
            { struct mallinfo mi = mallinfo();
              printf("  ERROR al cargar %s. En uso %u KB, libre %u KB.\n  pico %u KB; primer fallo: pedia %u KB con %u KB en uso. ARAM usada %u KB. Pulsa START.\n",
                     names[g], (u32)mi.uordblks >> 10, mem_free_kb(), oom_peak >> 10, oom_size >> 10, oom_used >> 10, aram_used_kb);
              for (int k = 0; k < nbig; k++) printf("%s%uK@%uK", k % 6 ? "  " : "\n  ", big_sz[k] >> 10, big_use[k] >> 10); }
            while (!(menu_buttons() & (1 << RETRO_DEVICE_ID_JOYPAD_START))) VIDEO_WaitVSync();
            continue;
        }
        rd = wr = 0;
        log_to_screen = 0;
        fps_t0 = 0; fps_val = -1; fps_count = 0;
        cab_reset();
        in_game = 1;
        {
            struct retro_system_av_info av;
            retro_get_system_av_info(&av);
            float gfps = av.timing.fps > 1 ? av.timing.fps : 60;
            u64 t0 = gettime();
            u32 frames = 0, drawn0 = tf_drawn, slow = 0, fast = 0;
            tf_auto_level = 0; tf_speed_pct = 100; tf_drawn_fps = 0;
            for (;;) {
                retro_run();
                VIDEO_WaitVSync();
                if (want_exit) break;   /* Start mantenido 3 s */
                if (++frames < 30) continue;
                /* cada medio segundo: velocidad real y ajuste del salto automatico (como el MAME original) */
                u32 ms = ticks_to_millisecs(gettime() - t0);
                if (!ms) ms = 1;
                tf_speed_pct = (int)(frames * 1000.0f / ms / gfps * 100 + 0.5f);
                tf_drawn_fps = (int)((tf_drawn - drawn0) * 1000 / ms);
                /* lento = por debajo del 97 % de lo que permite el monitor (59,94 Hz) o el propio juego */
                float efps = frames * 1000.0f / ms, cap = gfps < 59.94f ? gfps : 59.94f;
                if (efps < cap * 0.97f) { fast = 0; if (++slow >= 1 && tf_auto_level < 11) { if (tf_auto_level < 5) tf_auto_level++; slow = 0; } }
                else { slow = 0; if (++fast >= 4 && tf_auto_level > 0) { tf_auto_level--; fast = 0; } }
                frames = 0; drawn0 = tf_drawn; t0 = gettime();
            }
        }
        in_game = 0;
        retro_unload_game();
        log_to_screen = 1;
        rd = wr = 0;
        while (menu_buttons()) VIDEO_WaitVSync();
    }
}
