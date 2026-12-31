/* SPDX-License-Identifier: GPL-3.0-only */
/* lab_kit.h - the common half of our small button mods: Marker Button, Best Exposure, Calm Trigger, Turn Panorama.
 * Sony A7 III (ILCE-7M3), firmware 4.04, SMOD v2, RAM only.
 *
 * How it works
 *   No hooks: nothing of Sony's code is changed. One thread while the mod is ON reads Sony's own table of every button's state
 *   (as Focus Lab and the Button mods do) and calls kit_step() every KIT_STEP_MS. What only Sony's UI thread may do is done in
 *   kit_draw(), which the shared overlay hub calls at the end of every redraw. Messages stand on the live picture in the same
 *   box as those of the Button mods, one at a time.
 *
 * A mod defines, before it includes this file
 *   KIT_NAME "Marker Button"   its name in the MODS list        KIT_TAG  "MARK"  the orange word in its box
 *   KIT_LOG  "/tmp_bt/mods/marker_button.log" (RAM disk)        KIT_PLACE        KP_* below: its word in the overlay table
 *   (KIT_USE_FILES, _CAMERA, _HISTO, _FOCUS, _MOTION, KIT_MY_BYTES come from the mod's build script, see lab_kit_build.py)
 *   struct my { ... };         its own fields, all 0 at every ON: M->field
 * and supplies
 *   uint32_t kit_begin(void)            UI thread, at ON: 0 = fine, else why not (0x60..0x7f, stands in the log)
 *   void     kit_step(uint32_t now)     the thread, every KIT_STEP_MS; may take its time (nap, ask)
 *   uint32_t kit_ui(uint32_t w, uint32_t a)   UI thread: what ask(w, a) wanted; the answer, never 0
 *   int      kit_wants_paint(void)      UI thread: is there anything of its own to draw?   (KIT_OWN_PAINT 1)
 *   void     kit_paint(void *canvas)    UI thread, inside a scene, nothing over the live view
 *   int      kit_hello(void)            the thread, once after ON and after every change of a setting: 1 = said, 0 = again later
 *   void     kit_end(void)              the thread, as its last act: everything back as it was
 */
#ifndef LAB_KIT_H
#define LAB_KIT_H

#if !defined KIT_USE_FILES || !defined KIT_USE_CAMERA || !defined KIT_USE_HISTO || !defined KIT_USE_FOCUS || !defined KIT_USE_MOTION
#error build it with lab_kit_build.py: it gives these switches to the C code and to lab_kit.S
#endif
#ifndef KIT_OWN_PAINT
#define KIT_OWN_PAINT 0
#endif
#ifndef KIT_STEP_MS
#define KIT_STEP_MS 20
#endif

#include <stdint.h>
#include "cinema_sys.h"
#include "lab_hub.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"             /* no mod needs all of it */
#include "../mod_common/mod_off_kept.h"
#include "../button_keys/button_keys.h"                        /* BK_TAB_*, struct bk_shared: the table of overlays and the box */
#include "lab_kit_table.h"
#include "lab_kit_prints.h"

enum { KP_MARKER = 4, KP_EXPOSURE, KP_CALM, KP_PANORAMA };      /* words 4..7 of the table (0..3 are the Button mods), 8 is free */
#define KIT_BOX (KIT_PLACE + 1u)                                /* whose message stands on the screen: 1..4 are the Button mods */
static const char *kit_who(uint32_t place)
{
    return place == 1u ? "ITS BUTTON MOD" : place == KP_MARKER ? "MARKER BUTTON" : place == KP_EXPOSURE ? "BEST EXPOSURE" : place == KP_CALM ? "CALM TRIGGER" : "TURN PANORAMA";
}

/* ---------------- firmware ---------------- */
#define X(n, at) A_##n,
enum { KIT_TABLE(X, X) A_COUNT };
#undef X
extern const uint32_t kit_api[] __attribute__((visibility("hidden")));
#define X(n, at) KIT_FP_##n,
#define Y(n, at) 0u,
static const uint32_t KIT_FP[A_COUNT] = { KIT_TABLE(X, Y) };
#undef X
#undef Y
#define CALL(n, type) ((type)(uintptr_t)kit_api[A_##n])

#define EV_REPAINT      0x150701a0u   /* Sony's "a key follows" notice: nothing acts on it, but it wakes the UI loop */
#define EV_REMOTE       0x15020012u   /* infrared remote: SHUTTER pressed. The still view then takes one picture */

/* Sony's view status word: what lies on top of the live view (as in focus_lab.c). */
#define VIEW_HIDES (0x00000002u /* a menu */ | 0x200000f0u /* playback */ | 0x00004000u /* a warning */ | \
                    0x08000000u /* Fn */ | 0x00800000u /* Quick Navi */ | 0x00100000u /* card repair */ | 0x00400000u)
#define VIEW_DEDICATED 0x11u          /* byte next to that word: a page of its own (Drive Mode ...) is open */
#define VIEW_PLAYING   0x20u          /* a video plays */
#define VIEW_REVIEW    0x23u          /* the photo just taken is shown */

/* av-cam's variables, read only (PA = VA - 0x60000000) */
#define PG_PATH         0x04339000u
#define T_PATH          0xe28u        /* camera path: 2 photo live view, 8 movie standby, 9 recording */
#define PG_REC          0x04312000u
#define T_REC           0x2adu        /* Sony's b1_Movie_Rec */
#define PG_CODE         0x03869000u   /* a piece of the camera core's code: proof that this is 4.04 */
#define CODE_AT         0x99cu
static const uint8_t FP_CORE[24] = { 0xc4, 0xf8, 0x98, 0x00, 0x1b, 0x78, 0xc4, 0xf8, 0xa0, 0x00, 0x84, 0xf8,
                                     0x9d, 0x30, 0x6b, 0x6b, 0xc4, 0xf8, 0xb0, 0x30, 0xab, 0x6b, 0xc4, 0xf8 };

/* Buttons. C1 has two ids, both are down during one press. */
enum { K_C1, K_C1B, K_C2, K_C3, K_TRASH, K_S1, K_S2, K_POWER, K_N };
static const uint32_t KEY_ID[K_N] = { 0x150102e0u, 0x150103a0u, 0x150103b0u, 0x150103e0u, 0x15010100u, 0x15010020u, 0x15010030u, 0x15010010u };
#define BIT(k) (1u << (k))
#define KIT_BUTTONS "C1|C2|C3|Trash"  /* options of a "Button" line; the choice is 0..3 */
static uint32_t button_bits(uint32_t c) { return c == 0u ? BIT(K_C1) | BIT(K_C1B) : c == 1u ? BIT(K_C2) : c == 2u ? BIT(K_C3) : BIT(K_TRASH); }
static const char *button_name(uint32_t c) { return c == 0u ? "C1" : c == 1u ? "C2" : c == 2u ? "C3" : "TRASH"; }

/* ---------------- state ---------------- */
#define KIT_MAGIC   (0x3154494bu + ((uint32_t)KIT_PLACE << 24))
#define KIT_TEXT    64u
#define SHOW_MS     1500u
#define NOTE_MS     3000u             /* something to read */
#define HOLD_MS     600u
#define NONE        (~0u)

struct kit_state {
    uint8_t  cfg[8];                  /* the loader writes one byte per line of the mod's page */
    uint32_t magic, on;
    uint32_t worker;                  /* 1 while the thread lives */
    uint32_t ge, lab;                 /* GraphicsEngine; our second hub page */
    uint32_t pg_path, pg_rec, view_word;
    uint32_t key[K_N], keys_ms;       /* the buttons' records, 0 = not found */
    uint32_t down, front_ms;          /* held right now; when something last lay over the live view */
    uint32_t wish, arg, answer;       /* the thread's question to the UI thread */
    uint32_t hello, hello_ms;
    uint32_t msg_end, turn;
    uint32_t draws, logged, mem, claimed;
    uint32_t relay, awake_ms;         /* camera commands */
    uint32_t ex_mode, ex_num, ex_den, ex_bias, ex_step, ex_sw, ex_iso, ex_ael, fm_act;       /* what Sony's model says (KW_READ) */
    uint32_t ring;                    /* motion: the camera core's list */
    uint32_t tn_last, tn_seen, tn_ms; /* number of the last picture taken from the list, the newest one seen, when that came */
    uint32_t tn_count, tn_t0;         /* pictures so far, and since when: the rate */
    uint32_t fm_set, fm_kind, drive;  /* focus mode and drive mode as Sony's UI has them (KW_FOCUS) */
    uint32_t fm_owed;                 /* the camera is in MF because of us: the AF mode to go back to */
    char     text[2][KIT_TEXT];       /* the thread writes one while the UI thread draws the other */
};
#define KIT_BSS 448u
_Static_assert(sizeof(struct kit_state) <= KIT_BSS, "kit_state must fit KIT_BSS");
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define S ((volatile struct kit_state *)(uintptr_t)__smod_bss)
#define M ((volatile struct my *)(uintptr_t)(__smod_bss + KIT_BSS))
_Static_assert(sizeof(struct my) <= KIT_MY_BYTES && !(sizeof(struct my) & 3u), "struct my does not fit KIT_MY_BYTES");

static uint32_t kit_begin(void);
static void kit_step(uint32_t now);
static uint32_t kit_ui(uint32_t w, uint32_t a);
static int kit_hello(void);
static void kit_end(void);
#if KIT_OWN_PAINT
static int kit_wants_paint(void);
static void kit_paint(void *canvas);
#endif

static inline uint32_t rd32(uint32_t a) { return *(const volatile uint32_t *)(uintptr_t)a; }
static inline uint32_t rd16(uint32_t a) { return *(const volatile uint16_t *)(uintptr_t)a; }
static inline uint32_t rd8(uint32_t a) { return *(const volatile uint8_t *)(uintptr_t)a; }
static inline void wr32(uint32_t a, uint32_t v) { *(volatile uint32_t *)(uintptr_t)a = v; }
static volatile struct bk_shared *shared(void) { return (volatile struct bk_shared *)(uintptr_t)(S->lab + BK_TAB_SHARED); }
static void note_down(const char *tag, uint32_t v) { if (S->logged < 200u) { S->logged++; cs_log(KIT_LOG, tag, v); } }

/* 1 = these bytes are there (asks the kernel, reads nothing). */
static int mapped(uint32_t p, uint32_t len)
{
    uint32_t page = p & ~0xfffu;
    return p >= 0x10000u && !(p & 3u) && p + len > p && msh_msync(page, p + len - page) == 0;
}

/* Cached read-only view of /dev/mem: av-cam's variables are Normal write-back memory (no O_SYNC). */
static uint32_t view_mem(uint32_t pa, uint32_t bytes)
{
    int fd = (int)cs_sc3(CS_NR_OPEN, (long)"/dev/mem", CS_O_RDONLY_CLOEXEC, 0);
    if (fd < 0) return 0u;
    long m = cs_sc6(CS_NR_MMAP2, 0, (long)bytes, 1 /* PROT_READ */, 1 /* MAP_SHARED */, fd, (long)(pa >> 12));
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
    return cs_is_err(m) || !m ? 0u : (uint32_t)m;
}
static void unview(volatile uint32_t *at, uint32_t bytes)
{
    uint32_t a = *at;
    *at = 0u;
    __sync_synchronize();
    if (a) cs_sc3(CS_NR_MUNMAP, (long)a, (long)bytes, 0);
}

static uint32_t path_now(void) { return rd32(S->pg_path + T_PATH); }
static int in_movie(void) { return path_now() >= 8u; }
static int recording(void) { return path_now() == 9u || rd8(S->pg_rec + T_REC) == 1u; }

/* Nothing on top of the live view? */
static int front(void)
{
    uint32_t w = S->view_word;
    return !(rd32(w) & VIEW_HIDES) && !rd8(w + VIEW_DEDICATED) && !rd8(w + VIEW_PLAYING) && !rd8(w + VIEW_REVIEW);
}

#if KIT_USE_MOTION
/* ---------------- how fast the camera turns (from Motion Log, whose clips of the real camera gave the numbers) ----------------
 * The camera core keeps the last 16 pictures' turning speeds, measured by the stabiliser chip's gyroscope: 59.94 a second (PAL: 50),
 * whatever frame rate is set. One step is 0.0557 degrees a second (tilt: 0.0233), plus a resting value that is different for
 * every camera and drifts slowly. */
#define PG_RING    0x0460e000u
#define RING_BYTES 0x2000u
#define OFF_NEWEST 0xfaau             /* number of the newest, 0..15; raised first, the numbers follow */
#define OFF_RING   0xfb2u             /* 16 x 20 bytes */
struct turn { int32_t up, side, tilt; uint32_t focal, t; };            /* mm; when it was measured (cs_now_ms), good to a few ms */

static void turns_begin(void)
{
    volatile struct kit_state *s = S;
    s->tn_last = s->tn_seen = rd16(s->ring + OFF_NEWEST) & 15u;
    s->tn_ms = cs_now_ms() - 1000u;
    s->tn_count = 0u;
}
/* Is it running at all? Without new numbers for 100 ms nobody may wait for a calm moment. */
static int turns_alive(void) { return S->tn_count > 2u && cs_now_ms() - S->tn_ms < 100u; }

/* The next picture's numbers, oldest first. Call it at least every 200 ms, as long as it gives 1. */
static int turns_next(struct turn *o)
{
    volatile struct kit_state *s = S;
    uint32_t now = cs_now_ms(), i = rd16(s->ring + OFF_NEWEST), k, e;
    if (i > 15u) return 0;
    if (i != s->tn_seen) {
        if (now - s->tn_ms > 230u) { s->tn_last = (i - 1u) & 15u; s->tn_count = 0u; }       /* it had stopped, or we were away too long: start anew */
        if (!s->tn_count) s->tn_t0 = now;
        s->tn_count += (i - s->tn_seen) & 15u;
        s->tn_seen = i;
        s->tn_ms = now;
    }
    if (s->tn_last == i) return 0;
    k = (s->tn_last + 1u) & 15u;
    if (k == i && now - s->tn_ms < 2u) return 0;                       /* still being written */
    e = s->ring + OFF_RING + 20u * k;
    o->up = (int16_t)rd16(e);
    o->side = (int16_t)rd16(e + 2u);
    o->tilt = (int16_t)rd16(e + 4u);
    o->focal = rd16(e + 6u);
    o->t = s->tn_ms - (((i - k) & 15u) * 1071u >> 6);                  /* 16.7 ms each */
    s->tn_last = k;
    return 1;
}
#endif

/* ---------------- words ---------------- */
static uint32_t t_add(char *t, uint32_t k, const char *a) { while (a && *a && k < KIT_TEXT - 1u) t[k++] = *a++; t[k] = 0; return k; }
static uint32_t t_num(char *t, uint32_t k, uint32_t v)
{
    char d[11];
    uint32_t n = 0u;
    do { d[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n && k < KIT_TEXT - 1u) t[k++] = d[--n];
    t[k] = 0;
    return k;
}
static uint32_t t_clock(char *t, uint32_t k, uint32_t sec)             /* 75 -> 1:15 */
{
    k = t_num(t, k, sec / 60u);
    k = t_add(t, k, sec % 60u < 10u ? ":0" : ":");
    return t_num(t, k, sec % 60u);
}

static void repaint(void);
/* Puts a line into the box for ms; only the thread calls it. */
static void say(uint32_t ms, const char *a, const char *b)
{
    volatile struct kit_state *s = S;
    uint32_t t = ~s->turn & 1u;
    char *to = (char *)(uintptr_t)s->text[t];
    if (!s->on) return;
    (void)t_add(to, t_add(to, 0u, a), b);
    __sync_synchronize();
    s->turn = t;
    s->msg_end = (cs_now_ms() + ms) | 1u;
    __sync_synchronize();
    shared()->shown = KIT_BOX;
    repaint();
}

/* ---------------- UI thread: drawing ---------------- */
typedef struct { uint8_t r, g, b, a; } gpu_color_t;
typedef struct { int16_t x, y, w, h; } gpu_rect_t;
#define CANVAS_IN_SCENE 0x404u
static const gpu_color_t C_BG = { 0x10, 0x10, 0x14, 0xff }, C_WHITE = { 0xff, 0xff, 0xff, 0xff }, C_HOT = { 0xff, 0x8c, 0x1a, 0xff },
                         C_GREEN = { 0x3c, 0xd0, 0x5a, 0xff }, C_GREY = { 0x70, 0x70, 0x78, 0xff };

static void gpu_rect(void *canvas, int x, int y, int w, int h, const gpu_color_t *c)
{
    gpu_rect_t r = { (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
    CALL(FILLRECT, void (*)(void *, const gpu_color_t *, const gpu_rect_t *))(canvas, c, &r);
}

/* The 5 x 7 block font of the Button mods. */
#define R(x, y, w, h) ((x) | (y) << 3 | (w) << 6 | (h) << 9)
static const uint16_t FONT[][7] = {
    { R(0,0,1,7), R(4,0,1,7), R(1,0,3,1), R(1,6,3,1) },                              /* 0 */
    { R(2,0,1,7), R(1,1,1,1), R(1,6,3,1) },
    { R(0,0,5,1), R(4,1,1,2), R(0,3,5,1), R(0,4,1,2), R(0,6,5,1) },
    { R(0,0,4,1), R(4,0,1,7), R(1,3,3,1), R(0,6,4,1) },
    { R(0,0,1,3), R(0,3,4,1), R(4,0,1,7) },
    { R(0,0,5,1), R(0,1,1,2), R(0,3,5,1), R(4,4,1,2), R(0,6,5,1) },
    { R(0,0,1,7), R(1,0,4,1), R(1,3,4,1), R(4,4,1,2), R(1,6,4,1) },
    { R(0,0,4,1), R(4,0,1,7) },
    { R(0,0,1,7), R(4,0,1,7), R(1,0,3,1), R(1,3,3,1), R(1,6,3,1) },
    { R(0,0,1,4), R(4,0,1,7), R(1,0,3,1), R(1,3,3,1), R(0,6,4,1) },
    { R(0,1,1,6), R(4,1,1,6), R(1,0,3,1), R(1,3,3,1) },                              /* A */
    { R(0,0,1,7), R(1,0,3,1), R(1,3,3,1), R(1,6,3,1), R(4,1,1,2), R(4,4,1,2) },
    { R(0,1,1,5), R(1,0,4,1), R(1,6,4,1) },
    { R(0,0,1,7), R(1,0,3,1), R(1,6,3,1), R(4,1,1,5) },
    { R(0,0,1,7), R(1,0,4,1), R(1,3,3,1), R(1,6,4,1) },
    { R(0,0,1,7), R(1,0,4,1), R(1,3,3,1) },
    { R(0,1,1,5), R(1,0,4,1), R(1,6,4,1), R(4,3,1,3), R(2,3,2,1) },
    { R(0,0,1,7), R(4,0,1,7), R(1,3,3,1) },
    { R(1,0,1,7) },                                                                  /* I, narrow */
    { R(4,0,1,6), R(1,6,3,1), R(0,4,1,2) },
    { R(0,0,1,7), R(1,3,2,1), R(3,2,1,1), R(4,0,1,2), R(3,4,1,1), R(4,5,1,2) },
    { R(0,0,1,7), R(1,6,4,1) },
    { R(0,0,1,7), R(4,0,1,7), R(1,1,1,1), R(3,1,1,1), R(2,2,1,2) },
    { R(0,0,1,7), R(4,0,1,7), R(1,1,1,2), R(2,3,1,1), R(3,4,1,2) },
    { R(0,1,1,5), R(4,1,1,5), R(1,0,3,1), R(1,6,3,1) },
    { R(0,0,1,7), R(1,0,3,1), R(4,1,1,2), R(1,3,3,1) },
    { R(0,1,1,5), R(4,1,1,4), R(1,0,3,1), R(1,6,2,1), R(3,5,1,1), R(4,6,1,1) },
    { R(0,0,1,7), R(1,0,3,1), R(4,1,1,2), R(1,3,3,1), R(4,4,1,3) },
    { R(1,0,4,1), R(0,1,1,2), R(1,3,3,1), R(4,4,1,2), R(0,6,4,1) },
    { R(0,0,5,1), R(2,1,1,6) },
    { R(0,0,1,6), R(4,0,1,6), R(1,6,3,1) },
    { R(0,0,1,4), R(4,0,1,4), R(1,4,1,2), R(3,4,1,2), R(2,6,1,1) },
    { R(0,0,1,7), R(4,0,1,7), R(1,6,3,1), R(2,3,1,3) },
    { R(0,0,1,2), R(4,0,1,2), R(1,2,1,1), R(3,2,1,1), R(2,3,1,1), R(0,5,1,2), R(4,5,1,2) },
    { R(0,0,1,3), R(4,0,1,3), R(1,3,3,1), R(2,4,1,3) },
    { R(0,0,5,1), R(4,1,1,1), R(3,2,1,1), R(2,3,1,1), R(1,4,1,1), R(0,5,1,1), R(0,6,5,1) },
    { R(1,3,3,1) },                                                                  /* - */
    { R(0,5,2,2) },                                                                  /* . */
    { R(0,1,2,2), R(0,4,2,2) },                                                      /* : */
    { R(4,0,1,2), R(3,2,1,1), R(2,3,1,1), R(1,4,1,1), R(0,5,1,2) },                  /* / */
    { R(1,0,1,1), R(0,1,1,5), R(1,6,1,1) },                                          /* ( */
    { R(0,0,1,1), R(1,1,1,5), R(0,6,1,1) },                                          /* ) */
    { R(2,1,1,5), R(0,3,2,1), R(3,3,2,1) },                                          /* + */
};
#undef R

static int glyph(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    return c == '-' ? 36 : c == '.' ? 37 : c == ':' ? 38 : c == '/' ? 39 : c == '(' ? 40 : c == ')' ? 41 : c == '+' ? 42 : -1;
}
static int advance(char c) { return c == '.' || c == ':' || c == '(' || c == ')' ? 3 : c == ' ' || c == 'I' || c == 'i' ? 4 : 6; }
static int width(const char *t) { int w = 0; while (*t) w += advance(*t++) * 2; return w; }
static void put(void *canvas, const char *t, int x, int y, int end, const gpu_color_t *c)
{
    for (; *t && x + advance(*t) * 2 <= end; x += advance(*t++) * 2) {
        int g = glyph(*t);
        for (int i = 0; g >= 0 && i < 7 && FONT[g][i]; i++) {
            int r = FONT[g][i];
            gpu_rect(canvas, x + (r & 7) * 2, y + ((r >> 3) & 7) * 2, ((r >> 6) & 7) * 2, ((r >> 9) & 7) * 2, c);
        }
    }
}

#define BOX_Y 38                               /* under Sony's upper line, above every box of the other mods */
#define BOX_H 30
static void draw_box(void *canvas, const char *t)
{
    int name = width(KIT_TAG), w = 12 + name + 10 + width(t) + 10, x;
    if (w > 636) w = 636;
    x = (640 - w) >> 1;
    gpu_rect(canvas, x, BOX_Y, w, BOX_H, &C_BG);
    gpu_rect(canvas, x, BOX_Y, 4, BOX_H, &C_HOT);
    put(canvas, KIT_TAG, x + 12, BOX_Y + 8, 640, &C_HOT);
    put(canvas, t, x + 12 + name + 10, BOX_Y + 8, x + w - 4, &C_WHITE);
}

/* ---------------- UI thread: what the thread asks for ---------------- */
enum { KW_KEY = 0x100, KW_CAPTURE, KW_READ, KW_BIAS, KW_AEL, KW_FOCUS };         /* below: the mod's own */

#if KIT_USE_CAMERA
#define I_EXP_MODE      0x0fu, 0x12cu /* CmnViewModelWrpCameraExposureMode::getExposureModeActVal: 1 P, 2 A, 3 S, 4 M */
#define I_SHUT_NUM      0x35u, 0x1b8u /* CmnViewModelWrpCameraShutter::getShutterSpeed, ...Denom */
#define I_SHUT_DEN      0x35u, 0x1b9u
#define I_BIAS          0x33u, 0x1aeu /* CmnViewModelWrpCameraExposureBias::getExposureBias, ...Step */
#define I_BIAS_STEP     0x33u, 0x1b1u /* 1 = 1/4, 2 = 1/3, 3 = 1/2 EV */
#define I_BIAS_SW       0x33u, 0x1abu
#define I_ISO           0x48u, 0x1f4u /* the ISO the user has chosen (WrapperIso::getIso), 0 = AUTO */
#define I_AEL           0x42u, 0x1e2u /* CmnViewModelWrpCameraAel::getAel: 0 = locked, 1 = off, 2 = spot */
enum { EXP_P = 1, EXP_A, EXP_S, EXP_M };
enum { AEL_ON, AEL_OFF };

/* One value out of Sony's model, NONE if it is not there. The same five calls as in Sony's getters (viewUnified2 +0x3af960). */
static uint32_t model_int(uint32_t info, uint32_t value)
{
    uint32_t list[8], v = NONE;
    CALL(LIST_CTOR, void (*)(void *, uint32_t))(list, 0u);
    if (CALL(MODEL, int (*)(const char *, uint32_t, void *, uint32_t))("@M00B", info, list, 0u)) {
        const uint32_t *p = CALL(FIND, const uint32_t *(*)(void *, uint32_t))(list, value);
        if (p) v = p[4];
    }
    CALL(LIST_DTOR, void (*)(void *))(list);
    return v;
}
#endif

static const uint32_t KEY_MENU[4][2] = { { 0x1070c71u, 0x107199cu }, { 0x1070c72u, 0x107199fu }, { 0x10713c6u, 0x107199eu }, { 0x1071742u, 0x107199bu } };

static uint32_t kit_serve(uint32_t w, uint32_t a)
{
    if (w == KW_KEY) return CALL(CUSTOM_KEY, uint32_t (*)(uint32_t, uint32_t, uint32_t))(0u, KEY_MENU[a & 3u][0], KEY_MENU[a & 3u][1]) & 0xffu ? 2u : 1u;
    if (w == KW_CAPTURE) return 1u + CALL(CAPTURE, uint32_t (*)(void))();
#if KIT_USE_CAMERA
    volatile struct kit_state *s = S;
    if (w == KW_READ) {
        s->ex_mode = model_int(I_EXP_MODE);
        s->ex_num = model_int(I_SHUT_NUM);
        s->ex_den = model_int(I_SHUT_DEN);
        s->ex_bias = model_int(I_BIAS);
        s->ex_step = model_int(I_BIAS_STEP);
        s->ex_sw = model_int(I_BIAS_SW);
        s->ex_iso = model_int(I_ISO);
        s->ex_ael = model_int(I_AEL);
        return 1u;
    }
    if (w == KW_BIAS) { CALL(SET_BIAS, void (*)(uint32_t, uint32_t, int32_t))(s->ex_sw == 1u ? 1u : 2u, s->ex_step, (int32_t)a); return 1u; }
    if (w == KW_AEL) { CALL(SET_AEL, void (*)(uint32_t))(a); return 1u; }
#endif
#if KIT_USE_FOCUS
    if (w == KW_FOCUS) {
        S->fm_act = CALL(FOCUS_ACT, uint32_t (*)(void))();
        S->fm_set = CALL(FOCUS_SET, uint32_t (*)(void))();
        S->fm_kind = CALL(FOCUS_KIND, uint32_t (*)(void))();
        S->drive = CALL(DRIVE, uint32_t (*)(void))();
        return 1u;
    }
#endif
    return kit_ui(w, a);
}

/* Called by the shared hub at the end of every redraw, inside GraphicsEngine::postRender. */
__attribute__((used, visibility("hidden"))) void kit_draw(void)
{
    volatile struct kit_state *s = S;
    if (s->magic != KIT_MAGIC || !s->on || !front()) return;
    uint32_t w = s->wish;
    if (w && __sync_bool_compare_and_swap(&s->wish, w, 0u)) {
        uint32_t a = kit_serve(w, s->arg);
        __sync_synchronize();
        s->answer = a;
        if (!s->on) return;
    }
    int box = s->msg_end && shared()->shown == KIT_BOX, own = 0;
#if KIT_OWN_PAINT
    own = kit_wants_paint();
#endif
    if (!box && !own) return;
    void *canvas = CALL(CANVAS, void *(*)(void))();
    if (!canvas) return;
    int in_scene = *((const volatile uint8_t *)canvas + CANVAS_IN_SCENE) & 1;
    CALL(SCISSOR, void (*)(int, int, int, int))(0, 0, 640, 480);
    if (!in_scene) CALL(BEGIN, void (*)(const void *))((const void *)0);
    if (box) draw_box(canvas, (const char *)(uintptr_t)s->text[s->turn & 1u]);
#if KIT_OWN_PAINT
    if (own) kit_paint(canvas);
#endif
    if (!in_scene) CALL(END, void (*)(void))();
    s->draws++;
}

/* ---------------- the thread: buttons, waiting, questions ---------------- */

/* Sony's button table: instance -> list of listeners -> the one of kind 3 -> records of 0x44 bytes, id at +4, state at
 * +0x14 (1 = down). The way InfraInput::GetEventStatus walks it. */
static void find_keys(void)
{
    volatile struct kit_state *s = S;
    uint32_t in = rd32(kit_api[A_INPUT]), n;
    if (!mapped(in, 0xa0u)) return;
    n = rd32(in + 0x9cu);
    for (int hop = 0; hop < 16 && mapped(n, 0x30u); hop++, n = rd32(n)) {
        if (rd32(n + 0x14u) != 3u) continue;
        uint32_t count = rd32(n + 0x28u), r = rd32(n + 0x2cu);
        if (!count || count > 1024u || !mapped(r, count * 0x44u)) return;
        for (int k = 0; k < K_N; k++) {
            uint32_t a = r, i = 0u;
            while (i < count && rd32(a + 4u) != KEY_ID[k]) { i++; a += 0x44u; }
            s->key[k] = i < count ? a : 0u;
        }
        return;
    }
}

/* The buttons as they are now, and the end of a message. */
static uint32_t look(void)
{
    volatile struct kit_state *s = S;
    uint32_t now = cs_now_ms(), down = 0u, lost = 0u;
    for (int k = 0; k < K_N; k++) {
        uint32_t r = s->key[k];
        if (!r || rd32(r + 4u) != KEY_ID[k]) lost = 1u;
        else if (rd32(r + 0x14u) == 1u) down |= BIT(k);
    }
    if (lost && now - s->keys_ms > 2000u) { s->keys_ms = now; find_keys(); }
    s->down = down;
    if (!front()) s->front_ms = now;
    if (s->msg_end && (int32_t)(now - s->msg_end) >= 0) {
        s->msg_end = 0u;
        __sync_synchronize();
        if (__sync_bool_compare_and_swap(&shared()->shown, KIT_BOX, 0u)) repaint();
    }
    return now;
}
static int finger(void) { return (S->down & (BIT(K_S1) | BIT(K_S2))) != 0u; }

/* Sleeps in slices and keeps watching the buttons: 0 = the mod is being switched off. */
static int nap(uint32_t ms)
{
    uint32_t t0 = cs_now_ms();
    while (S->on) {
        uint32_t left = ms - (look() - t0);
        if ((int32_t)left <= 0) return 1;
        cs_sleep_ms(left > KIT_STEP_MS ? KIT_STEP_MS : (long)left);
    }
    return 0;
}

static void post_event(uint32_t id)
{
    uint32_t mgr = rd32(kit_api[A_EV_MGR]);
    void *ev = mgr ? CALL(NEW, void *(*)(uint32_t))(0x10u) : (void *)0;
    if (!ev) return;
    CALL(EV_CTOR, void (*)(void *, uint32_t, uint32_t, uint32_t))(ev, id, 4u, 1u);
    CALL(EV_PUSH, void (*)(uint32_t, void *, uint32_t))(mgr, ev, 1u);
}

/* Have Sony repaint the whole screen, both buffers: its own counter "full repaints to do", then something that wakes the
 * UI loop (Focus Lab does the same). */
static void repaint(void)
{
    volatile uint8_t *n = (volatile uint8_t *)(uintptr_t)kit_api[A_PAINT_N];
    if (*n < 2u) *n = 2u;
    post_event(EV_REPAINT);
}

/* Has the UI thread do something and waits for its answer; 0 = nobody took it within ms (something lies over the live view,
 * or the screen is off). */
static uint32_t ask_for(uint32_t w, uint32_t arg, uint32_t ms)
{
    volatile struct kit_state *s = S;
    uint32_t t0 = cs_now_ms(), a;
    s->answer = 0u;
    s->arg = arg;
    while (s->on && cs_now_ms() - t0 < ms && front()) {
        repaint();
        __sync_synchronize();
        s->wish = w;
        for (int i = 0; i < 6 && !s->answer && s->on; i++) cs_sleep_ms(10);
        if (__sync_bool_compare_and_swap(&s->wish, w, 0u)) continue;
        while (!(a = s->answer) && s->on) cs_sleep_ms(10);
        return a;
    }
    return 0u;
}
static uint32_t ask(uint32_t w, uint32_t arg) { return ask_for(w, arg, 1500u); }

/* One press of the mods' own kind: 1 = pressed shortly (when it is let go), 2 = held for HOLD_MS (once), 0 = nothing. `p`
 * keeps three words between the calls. A press that began under a menu, or with the shutter button, is none. */
struct press { uint32_t was, since, used; };
static uint32_t pressed(volatile struct press *p, uint32_t bits, uint32_t now, int always)
{
    uint32_t d = S->down & bits, r = 0u;
    if (d && !p->was) { p->since = now; p->used = 0u; }
    if (d && !always && (finger() || now - S->front_ms < 200u)) p->used = 1u;
    if (d && !p->used && now - p->since >= HOLD_MS) { p->used = 1u; r = 2u; }
    else if (!d && p->was && !p->used) r = 1u;
    p->was = d;
    return r;
}

/* Two of these mods on one button: whoever was there first keeps it. Four words in the hub page, one per button. */
#define KIT_KEYS_OFF 0x9c0u
static uint32_t claim_button(uint32_t c)                               /* 0 = it is ours, else the KP_ number of the other mod, 1 = a Button mod's */
{
    uint32_t at = S->lab + KIT_KEYS_OFF, was;
    for (uint32_t k = 0u; k < 4u; k++) if (k != c) (void)__sync_bool_compare_and_swap((volatile uint32_t *)(uintptr_t)(at + 4u * k), (uint32_t)KIT_PLACE, 0u);
    if (c > 3u) return 0u;
    if (rd32(S->lab + BK_TAB_WORDS + 4u * c)) return 1u;               /* Button C1 .. Button Trash is ON: that button is its */
    was = __sync_val_compare_and_swap((volatile uint32_t *)(uintptr_t)(at + 4u * c), 0u, (uint32_t)KIT_PLACE);
    return was == KIT_PLACE ? 0u : was;
}

/* Is the button free for us? Says what is wrong if not. 1 = free, 0 = no, -1 = nobody could tell (screen covered). */
static int button_ok(uint32_t c)
{
    uint32_t who = claim_button(c), a;
    char t[KIT_TEXT];
    if (who) { (void)t_add(t, t_add(t, 0u, button_name(c)), " IS USED BY "); say(NOTE_MS, t, kit_who(who)); return 0; }
    a = ask(KW_KEY, c);
    if (a != 2u) return a ? 1 : -1;
    (void)t_add(t, t_num(t, 0u, c + 1u), " TO NOT SET");
    say(NOTE_MS, "SONY MENU: SET CUSTOM BUTTON ", t);
    return 0;
}

#if KIT_USE_CAMERA
/* ---------------- the camera: commands and photos (from Shot Lab) ---------------- */
#define OBJ_CAMERA      8u
#define OBJ_DISPLAY     5u
#define MSG_CAT_CAMERA  0x3100u
#define MSG_CAT_DISPLAY 0x3200u
#define MSG_SHUT_DRIVE  0x6504u       /* SYNC_SHUT_DRIVE: the shutter speed dial, so many clicks (pvt_SetShutterDrive 0x49c46c) */
#define P_SHUT_CLICKS   0x9574u       /* 8 bits, signed */
#define MSG_FOCUS_MODE  0x7564u       /* Sony's own "set focus mode" (prv_ActionSetFocusMode 0x4a57f0) */
#define P_FOCUS_MODE    0x95dfu
#define V_FOCUS_MF      0x137
#define RC_INHIBITED    0xa000

struct par { uint32_t id; int32_t v; char t; };                        /* 'i' int, 'u' unsigned, 'b' bool, 'c' 8 bits signed */
static int obj_send(uint32_t object, uint32_t cat, uint32_t msg, const struct par *p, int n, int sync)
{
    typedef void (*ctor2_t)(void *, uint32_t, uint32_t);
    typedef void (*ctor1_t)(void *, uint32_t);
    typedef void (*fn1_t)(void *);
    typedef void (*add_t)(void *, uint32_t, const void *);
    uint32_t cmd[4], reply[4], par[4];
    void *obj = CALL(OBJ_HANDLE, void *(*)(uint32_t))(object);
    if (!obj) return -1;
    CALL(MSG_CTOR, ctor2_t)(cmd, cat, msg);
    if (sync) CALL(MSG_CTOR0, fn1_t)(reply);
    if (object == OBJ_CAMERA) {                                        /* Sony's sender numbers them */
        CALL(PUINT_CTOR, ctor1_t)(par, ++S->relay);
        CALL(MSG_RELAY, add_t)(cmd, 1u, par);
        CALL(PUINT_DTOR, fn1_t)(par);
    }
    for (int i = 0; i < n; i++) {
        int k = p[i].t == 'u' ? A_PUINT_CTOR : p[i].t == 'b' ? A_PBOOL_CTOR : p[i].t == 'c' ? A_PCHAR_CTOR : A_PINT_CTOR;
        ((ctor1_t)(uintptr_t)kit_api[k])(par, (uint32_t)p[i].v);
        CALL(MSG_ADD, add_t)(cmd, p[i].id, par);
        ((fn1_t)(uintptr_t)kit_api[k + 1])(par);
    }
    int rc = sync ? CALL(SEND_SYNC, int (*)(void *, void *, void *))(obj, cmd, reply) : CALL(SEND_ASYNC, int (*)(void *, void *))(obj, cmd);
    if (sync) CALL(MSG_DTOR, fn1_t)(reply);
    CALL(MSG_DTOR, fn1_t)(cmd);
    return rc;
}

static void stay_awake(void)                                           /* no power save in the middle of a series */
{
    uint32_t now = cs_now_ms();
    if (now - S->awake_ms < 5000u) return;
    S->awake_ms = now;
    CALL(AWAKE, void (*)(void))();
}

static int still_live(void) { return path_now() == 2u; }

/* One photo, the way the infrared remote asks for it: Sony's own release, with everything that is set in the camera. Only
 * from the live view with nobody at the shutter button. began (may be 0) gets the time the camera left the live view.
 * 1 = taken and over, 0 = the mod is being switched off, -1 = the camera did not start one, -2 = not over within ms. */
static int photo(uint32_t ms, volatile uint32_t *began)
{
    uint32_t t0 = cs_now_ms(), rest = 0u;
    if (!still_live() || !front()) return -1;
    post_event(EV_REMOTE);
    while (still_live()) {
        if (!S->on) return 0;
        if (cs_now_ms() - t0 > 2500u) return -1;
        cs_sleep_ms(4);
    }
    if (began) *began = cs_now_ms();
    t0 = cs_now_ms();
    while (rest < 8u) {
        stay_awake();
        if (cs_now_ms() - t0 > ms) return -2;
        if (!S->on) return 0;
        cs_sleep_ms(20);
        (void)look();
        rest = still_live() ? rest + 1u : 0u;
    }
    return 1;
}
#endif

#if KIT_USE_FILES
/* ---------------- the memory card, with Sony's file functions (from Motion Log) ---------------- */
/* Drive letters of the memory cards: slot 1 in [0], slot 2 in [1], 0 = none (the drive table names each drive's device). */
static void cards(char letter[2])
{
    uint32_t mask = CALL(FS_DRIVES, uint32_t (*)(void))();
    letter[0] = letter[1] = 0;
    for (uint32_t i = 0; i < 26u; i++) {
        uint32_t rec = mask >> i & 1u ? rd32(kit_api[A_FS_TABLE] + 4u * i) : 0u;
        if (!rec) continue;
        const volatile char *d = (const volatile char *)(uintptr_t)(rec + 0x954u);
        int slot = d[0] == '/' && d[1] == 'd' && d[5] == 'm' && d[6] == 'm' && d[7] == 'c' ? (d[8] == 'b') :
                   d[0] == '/' && d[1] == 'd' && d[5] == 'm' && d[6] == 's' ? 1 : -1;
        if (slot >= 0 && !letter[slot]) letter[slot] = (char)('A' + i);
    }
}

/* A clip of all cards: its name without ".MP4", and its date and time (0 = there is none). after = 0: the newest one;
 * otherwise the oldest of those that are newer than `after` (when the next recording has begun already, the newest one is
 * not the one that just ended). S->mem holds Sony's buffer for one search (2,112 bytes). */
#define SEARCH_BYTES 2112u
static uint32_t find_clip(char name[12], char *card, const char letter[2], uint32_t after)
{
    uint32_t best = 0u, at = S->mem;
    name[0] = 0;
    for (int c = 0; c < 2 && at; c++) {
        char path[KIT_TEXT];
        if (!letter[c]) continue;
        path[0] = letter[c];
        (void)t_add(path, 1u, ":/PRIVATE/M4ROOT/CLIP/*.MP4");
        for (uint32_t i = 0; i < SEARCH_BYTES; i += 4u) wr32(at + i, 0u);
        int rc = CALL(FS_FIRST, int (*)(const char *, int, uint32_t))(path, 0x80, at);
        for (int n = 0; !rc && n < 20000; n++) {
            const volatile char *f = (const volatile char *)(uintptr_t)rd32(at);
            uint32_t when = rd16(at + 0x14u) << 16 | rd16(at + 0x16u);
            if (f && when && (after ? when > after && (!best || when < best) : when >= best)) {
                int k = 0;
                while (k < 8 && f[k] && f[k] != '.') { name[k] = f[k]; k++; }
                name[k] = 0;
                best = when;
                *card = letter[c];
            }
            rc = CALL(FS_NEXT, int (*)(uint32_t))(at);
        }
    }
    return best;
}

/* A small file: CARD:/FOLDER/NAME.TXT, written anew. 1 = done. */
static int save_text(char card, const char *folder, const char *name, const char *t, uint32_t bytes)
{
    char path[KIT_TEXT];
    int fd = -1, ok;
    path[0] = card;
    uint32_t k = t_add(path, 1u, ":/");
    k = t_add(path, k, folder);
    (void)CALL(FS_MKDIR, int (*)(const char *))(path);                 /* an error when it is there already */
    k = t_add(path, k, "/");
    (void)t_add(path, t_add(path, k, name), ".TXT");
    if (CALL(FS_OPEN, int (*)(const char *, int *, int))(path, &fd, 6)) return 0;
    ok = CALL(FS_WRITE, int (*)(int, const void *, uint32_t))(fd, t, bytes) == (int)bytes;
    if (CALL(FS_CLOSE, int (*)(int))(fd)) ok = 0;
    return ok;
}
#endif

/* ---------------- ON / OFF (called by the loader on Sony's UI thread) ---------------- */
static uint32_t fnv(uint32_t at, uint32_t n)
{
    uint32_t h = 0x811c9dc5u;
    while (n--) h = (h ^ rd8(at++)) * 0x01000193u;
    return h;
}

/* 0 = all as in 4.04, otherwise the number (from 1) of the first function that is not. */
static uint32_t stock(void)
{
    for (uint32_t i = 0u; i < A_COUNT; i++) {
        uint32_t fn = kit_api[i] & ~1u, w;
        if (!KIT_FP[i] || fnv(fn, 16u) == KIT_FP[i]) continue;
        /* Recipe Lab listens in at this one while it is ON: the loader's jump stands in front, the rest is Sony's. */
        w = rd32(fn & ~3u);
        if (i == A_EV_PUSH && w == 0xf004f8dfu && rd32(fn + 4u) == 0xbf00bf00u && rd32(fn + 12u) == 0x4616460du) continue;
        if (i == A_EV_PUSH && (w & 0xd000f800u) == 0x9000f000u && fnv(fn + 4u, 12u) == KIT_PUSH_TAIL) continue;
        return i + 1u;
    }
    return 0u;
}

static int core_is_404(void)
{
    uint32_t m = view_mem(PG_CODE, 0x1000u);
    int ok = m != 0u;
    for (uint32_t i = 0u; m && i < sizeof(FP_CORE); i++) if (rd8(m + CODE_AT + i) != FP_CORE[i]) ok = 0;
    unview(&m, 0x1000u);
    return ok;
}

/* A place for this mod's overlay: the nine words that the Button mods hung into our second hub page (button_keys.h). Whoever
 * comes first makes it. 1 = the hub calls kit_draw from now on. */
static int place_on(uint8_t *ge)
{
    volatile struct pr_hub *x = lab_hub_find(ge);
    if (!x) {
        if (!lab_hub_register(ge, LAB_SLOT_FRAME, 0u)) return 0;       /* makes the page; nobody can be in it yet */
        x = lab_hub_find(ge);
        if (!x) return 0;
    }
    uint32_t page = (uint32_t)(uintptr_t)x, code = page + BK_TAB_CODE;
    volatile struct bk_shared *h = (volatile struct bk_shared *)(uintptr_t)(page + BK_TAB_SHARED);
    if (x->prev_cb && (x->prev_cb != (code | 1u) || h->magic != BK_TAB_MAGIC)) return 0;              /* somebody else's */
    if (!x->prev_cb) {
        for (uint32_t i = 0u; i < BK_TAB_N; i++) wr32(page + BK_TAB_WORDS + 4u * i, 0u);
        for (uint32_t i = 0u; i < sizeof(struct bk_shared) / 4u; i++) wr32(page + BK_TAB_SHARED + 4u * i, 0u);
        for (uint32_t i = 0u; i < 14u; i++) *(volatile uint16_t *)(uintptr_t)(code + 2u * i) = (uint16_t)rd16(page + PR_HUB_CODE_OFF + 2u * i);
        h->magic = BK_TAB_MAGIC;
        __sync_synchronize();
        pr_cacheflush(code, code + 28u);
        x->prev_cb = code | 1u;
    }
    S->lab = page;
    __sync_synchronize();
    wr32(page + BK_TAB_WORDS + 4u * KIT_PLACE, (uint32_t)(uintptr_t)&kit_draw);
    __sync_synchronize();
    *(volatile uint8_t *)(ge + PR_GFXENG_EN_OFF) = 1u;
    return 1;
}
static void place_off(void)
{
    wr32(S->lab + BK_TAB_WORDS + 4u * KIT_PLACE, 0u);
    __sync_synchronize();
    pr_nap_20ms();                                                     /* a redraw that is in kit_draw right now ends */
}

static void unmap_all(void)
{
    volatile struct kit_state *s = S;
    unview(&s->pg_path, 0x1000u);
    unview(&s->pg_rec, 0x1000u);
    unview(&s->mem, 0x1000u);
#if KIT_USE_MOTION
    unview(&s->ring, RING_BYTES);
#endif
}

static void *kit_worker(void *arg)
{
    volatile struct kit_state *s = S;
    (void)arg;
    find_keys();
    while (s->on) {
        uint32_t now = look(), box = shared()->shown;
        if (s->hello && front() && now - s->front_ms >= 400u && now - s->hello_ms >= 400u && !finger() && !box) {
            s->hello_ms = now;
            s->hello = kit_hello() ? 0u : s->hello - 1u;
        }
        kit_step(now);
        cs_sleep_ms(KIT_STEP_MS);
    }
    kit_end();
    __sync_synchronize();
    s->worker = 0u;
    return (void *)0;
}

static void kit_on(uint32_t rec)
{
    volatile struct kit_state *s = S;
    uint32_t why, tid = 0u;
    uint8_t *ge;
    s->magic = 0u;
    for (uint32_t i = 0u; i < sizeof(struct my) / 4u; i++) wr32((uint32_t)(uintptr_t)M + 4u * i, 0u);
    why = stock();
    if (!why && !core_is_404()) why = 0x80u;
    if (!why) {
        s->pg_path = view_mem(PG_PATH, 0x1000u);
        s->pg_rec = view_mem(PG_REC, 0x1000u);
        s->view_word = rd32(kit_api[A_VIEW_SLOT]);
        long m = cs_sc6(CS_NR_MMAP2, 0, 0x1000, 3, 0x22 /* PRIVATE | ANONYMOUS */, -1, 0);
        s->mem = cs_is_err(m) || !m ? 0u : (uint32_t)m;
#if KIT_USE_MOTION
        s->ring = view_mem(PG_RING, RING_BYTES);
        if (!s->ring) why = 0x83u;
#endif
        if (!s->pg_path || !s->pg_rec || !s->mem) why = 0x81u;
        else if (!mapped(s->view_word, 0x24u)) why = 0x82u;
    }
#if KIT_USE_MOTION
    if (!why) turns_begin();
#endif
    if (!why) why = kit_begin();
    if (!why) {
        s->on = s->worker = 1u;
        s->hello = 5u;
        s->wish = s->msg_end = 0u;
        s->relay = 0x5b000000u + ((uint32_t)KIT_PLACE << 20);          /* running numbers of our own: Sony's sender counts from 1 */
        s->front_ms = s->keys_ms = s->hello_ms = cs_now_ms();
        ge = CALL(GE_INST, uint8_t *(*)(void))();
        s->ge = (uint32_t)(uintptr_t)ge;
        s->magic = KIT_MAGIC;
        __sync_synchronize();
        if (!ge || !place_on(ge)) why = 0x84u;
    }
    if (!why) {
        if (CALL(PTHREAD_CREATE, int (*)(uint32_t *, void *, void *(*)(void *), void *))(&tid, (void *)0, kit_worker, (void *)0)) {
            why = 0x85u;
            place_off();
        } else CALL(PTHREAD_DETACH, int (*)(uint32_t))(tid);
    }
    if (why) {                                                         /* the MODS page says ERR, and the name says why */
        s->on = s->worker = s->magic = 0u;
        unmap_all();
        cs_log(KIT_LOG, "kit_refused", why);
        if (mod_show_err(rec, KIT_NAME, (uint32_t)(uintptr_t)&kit_draw)) mok_name(rec, why < 0x81u ? KIT_NAME ": not for 4.04" : KIT_NAME ": no start");
        return;
    }
    cs_log(KIT_LOG, "kit_on", (uint32_t)s->cfg[0] << 24 | (uint32_t)s->cfg[1] << 16 | (uint32_t)s->cfg[2] << 8 | s->cfg[3]);
}

static int name_says_more(uint32_t rec)                                /* "Marker Button: ..." after a refused ON */
{
    uint32_t i = 0u;
    for (; KIT_NAME[i]; i++) if (rd8(rec + i) != (uint8_t)KIT_NAME[i]) return 0;
    return rd8(rec + i) == ':';
}

static void kit_off(uint32_t rec)
{
    volatile struct kit_state *s = S;
    if (s->magic != KIT_MAGIC) {                                       /* it was refused: the name back, the next ON tries again */
        if (mok_ours(rec, (uint32_t)(uintptr_t)&kit_draw) && name_says_more(rec)) mok_name(rec, KIT_NAME);
        return;
    }
    s->on = 0u;
    __sync_synchronize();
    place_off();
    for (int i = 0; i < 500 && s->worker; i++) cs_sleep_ms(10);        /* the thread must be gone before the code may go */
#ifdef KIT_GONE
    if (!s->worker) KIT_GONE();                                        /* the UI thread again: what only it may put back (lab_kit_expo.h) */
#endif
    (void)claim_button(4u);
    if (__sync_bool_compare_and_swap(&shared()->shown, KIT_BOX, 0u) || KIT_OWN_PAINT)
        *(volatile uint8_t *)(uintptr_t)kit_api[A_PAINT_N] = 2u;       /* wipe it off the screen */
    lab_release((uint8_t *)(uintptr_t)s->ge, KIT_PLACE + 1u);
    s->magic = 0u;
    cs_log(KIT_LOG, s->worker ? "kit_off_busy" : "kit_off", s->draws);
    cs_sleep_ms(20);
    if (!s->worker) unmap_all();
}

/* SMOD v2 lifecycle, through kit_life in lab_kit.S: rec = the loader's record of this mod. */
__attribute__((used, visibility("hidden"))) void kit_start(int on, uint32_t rec) { if (on) kit_on(rec); else kit_off(rec); }

/* A setting was changed while the mod is ON. */
__attribute__((used)) void kit_cfg(int reason) { (void)reason; S->hello = 5u; }
#pragma GCC diagnostic pop
#endif
