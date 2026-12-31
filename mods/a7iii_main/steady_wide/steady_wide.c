/* SPDX-License-Identifier: GPL-3.0-only */
/* steady_wide.c -> SteadyWide.mod ("Steady Wide"). Sony A7 III (ILCE-7M3), firmware 4.04, SMOD v2, 0 hooks, RAM only.
 *
 * Lets the stabilised sensor move further, with one setting for live view and video and one for photos.
 *
 * Where the camera core (av-cam) takes its limits from, worked out anew 60 times a second in 0x638ce3f8 (E-mount lenses, lens type 4):
 *   photos      the larger of what the lens allows and Sony's table at 0x64702ee4: 9 bytes x 10 um at 9 focal lengths (mm x 16).
 *               One reader (0x638ced96, look-up 0x63d22f84). This mod puts nine other focal lengths and wider numbers there.
 *   live view   the smallest of  focal length x 1340 / 4096 / 16  (0.30 degrees), 500 um, the lens's own limit and about 80 % of
 *   and video   the photo number. 500 and 1340 are the two halves of one word (settings item 0xf0024, +0x1a and +0x1c).
 * The numbers here: photos never below Sony's, never above 750 um where Sony has less, so never above Sony's largest (1080 um). Live view
 * and video 750 um at most, and always at most those 80 % of the photo number: that share is Sony's and stays.
 *
 * Adapted lenses (lens type 5) use 0x638cf07c instead, where 1340 alone decides the photo too, without any cap. So the wider word
 * stands only while a lens of type 4 is on: a small thread looks at the lens type ten times a second. It is also the only one
 * that writes while the mod is ON, so nothing here needs a lock.
 *
 * While ON the cap is never 500: 501 stands for "Sony" (the chip gets the same number, 128). Steady Range asks for exactly 500, so it
 * refuses while this mod is ON, and this mod refuses while Steady Range is ON.
 * Found and worked out in notes/steady_wide.md. */
#include <stdint.h>
#include "mod_off_kept.h"

#define LOG_PATH "/tmp_bt/mods/steady_wide.log"
#define SW_NAME  "Steady Wide"

/* pages of the camera core's memory, physical address >> 12; the first two are written */
enum { PG_WORD, PG_TABLE, PG_LENS, PG_LIMIT, PG_OWN, N_PG };
static const uint16_t PAGE[N_PG] = { 0x4614, 0x4702, 0x431f, 0x4613, 0x4320 };
#define PG_LIRO  0x35c6u              /* "ORIL" at +4 */
#define AT_BLOCK 0xa9eu               /* av-cam 0x64614a9e: working copy of item 0xf0024 */
#define AT_WORD  0xab8u               /* its +0x1a and +0x1c */
#define AT_VALUE 0xee4u               /* av-cam 0x64702ee4: 9 bytes, 3 empty, then 9 words. Sony's list of settings starts right behind them */
#define AT_FOCAL 0xef0u
#define AT_TYPE  0xb50u               /* av-cam 0x6431fb50 */

enum { SONY, X15, X2, MAX, FLAT, N_SET };        /* FLAT: only on the way from one set of focal lengths to the other */
static const uint8_t VALUE[N_SET][9] = {
    {  1,  9, 38, 55, 90, 108, 98, 60, 61 },
    {  2, 14, 57, 75, 75,  90, 108, 98, 75 },
    {  2, 18, 75, 75, 75,  90, 108, 98, 75 },
    { 75, 75, 75, 75, 75,  90, 108, 98, 75 },
    { 75, 75, 75, 75, 75,  75, 75, 75, 75 },
};
static const uint16_t FOCAL[2][9] = {            /* mm x 16 */
    { 16, 128, 560, 1040, 2560, 3200, 4800, 8000, 16000 },          /* Sony: 1 8 35 65 160 200 300 500 1000 */
    { 16, 128, 560,  896, 1904, 2558, 3200, 4805,  6748 },          /*       1 8 35 56 119 159.9 200 300.3 421.75 */
};
/* cap (um) and number for the 0.30 degrees. 8041 cannot wrap round in the core's 16 bits below a focal length of 2086 mm. */
static const uint16_t CAP[4] = { 501, 750, 750, 750 }, DEG[4] = { 1340, 2011, 2681, 8041 };
#define SONY_CAP 500u

struct sw_state {
    uint8_t  cfg[8];                  /* written by the loader: [0] live view and video, [1] photos */
    uint32_t on, worker;              /* the thread shall run; the thread lives */
    uint32_t wrote;                   /* something of ours may stand in the camera */
    uint32_t wide;                    /* a lens of type 4 is on */
    uint32_t bad;                     /* why the thread keeps its hands off, 0 = it does not */
    uint32_t half;                    /* a write of our own did not hold: what stands there is ours */
    uint32_t page[N_PG];
    uint32_t last[6], same, lines;    /* for the log */
};
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define S ((volatile struct sw_state *)(uintptr_t)__smod_bss)
extern const uint32_t sw_api[2] __attribute__((visibility("hidden")));       /* pthread_create, pthread_detach */

#define R8(p, at)  (*(volatile uint8_t *)(uintptr_t)(S->page[p] + (at)))
#define R16(p, at) (*(volatile uint16_t *)(uintptr_t)(S->page[p] + (at)))
#define R32(p, at) (*(volatile uint32_t *)(uintptr_t)(S->page[p] + (at)))
#define FENCE()    __asm__ volatile("dmb ish" ::: "memory")

static long sc6(long n, long a, long b, long c, long d, long e, long f)
{
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c, r3 __asm__("r3") = d, r4 __asm__("r4") = e;
    register long r5 __asm__("r5") = f, r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}
static void nap(long ms) { long t[2] = { 0, ms * 1000000 }; sc6(162, (long)t, 0, 0, 0, 0, 0); }          /* below 1000 */

/* One page of the core's memory, cached (no O_SYNC): the memory type the core itself uses, so both see the same bytes. 0 = not mapped. */
static uint32_t map_page(uint32_t page, int writable)
{
    int fd = (int)sc6(5, (long)"/dev/mem", 0x80000 | (writable ? 2 : 0), 0, 0, 0, 0);
    if (fd < 0) return 0u;
    long m = sc6(192, 0, 0x1000, writable ? 3 : 1, 1, fd, (long)page);
    sc6(6, fd, 0, 0, 0, 0, 0);
    return !m || (unsigned long)m > 0xfffff000ul ? 0u : (uint32_t)m;
}
static void unmap(uint32_t m) { if (m) sc6(91, (long)m, 0x1000, 0, 0, 0, 0); }
static void unmap_all(void) { for (int i = 0; i < N_PG; i++) { unmap(S->page[i]); S->page[i] = 0u; } }

/* One line of the log. Every # becomes the next number. */
static void say(const char *t, const uint32_t *v)
{
    char b[128];
    int n = 0;
    for (; *t && n < 110; t++) {
        if (*t != '#') { b[n++] = *t; continue; }
        char d[10];
        int k = 0;
        uint32_t x = *v++;
        do { d[k++] = (char)('0' + x % 10u); x /= 10u; } while (x);
        while (k) b[n++] = d[--k];
    }
    int fd = (int)sc6(5, (long)LOG_PATH, 0x441, 0644, 0, 0, 0);
    if (fd >= 0) { sc6(4, fd, (long)b, n, 0, 0, 0); sc6(6, fd, 0, 0, 0, 0, 0); }
}

/* ---- the word with the cap and the 0.30 degrees ---- */
enum { NO_MEM = -1, NO_404 = -2, NO_WORD = -3, NO_RANGE = -4, NO_TABLE = -5, NO_LENS = -6, NO_THREAD = -7, NO_WRITE = -8 };
static const char WHY[9][48] = { "", "no access to the memory", "not firmware 4.04", "the video numbers are not Sony's",
    "Steady Range is ON", "the photo table is not Sony's", "an adapted lens is on", "no thread", "a write did not hold" };

static uint32_t word(uint32_t cap, uint32_t deg) { return deg << 16 | cap; }

/* 0 = the settings around it are the known ones and the word is Sony's or ours */
static int word_look(void)
{
    static const uint8_t HEAD[4] = { 0x25, 0x21, 0xff, 0x1e };
    for (uint32_t i = 0; i < 4u; i++) if (R8(PG_WORD, AT_BLOCK + i) != HEAD[i]) return NO_WORD;
    for (uint32_t i = 0x1eu; i < 0x26u; i++) if (R8(PG_WORD, AT_BLOCK + i)) return NO_WORD;
    if (R8(PG_WORD, AT_BLOCK + 0x26u) != 0x32u) return NO_WORD;
    uint32_t w = R32(PG_WORD, AT_WORD), deg = w >> 16;
    if (w == word(SONY_CAP, DEG[SONY])) return 0;
    for (int i = 0; i < 4; i++) if (w == word(CAP[i], DEG[i])) return 0;
    return (w & 0xffffu) == SONY_CAP && (deg == 2010u || deg == 2680u || deg == 8040u) ? NO_RANGE : NO_WORD;
}
static int word_put(uint32_t w)
{
    uint32_t old = R32(PG_WORD, AT_WORD);
    R32(PG_WORD, AT_WORD) = w;        /* aligned: the core finds the old pair or the new one, never a mix */
    FENCE();
    if (R32(PG_WORD, AT_WORD) == w) return 0;
    R32(PG_WORD, AT_WORD) = old;
    return NO_WRITE;
}

/* ---- the photo table ---- */
/* which values, + 8 for our focal lengths; below 0 = not known */
static int table_look(void)
{
    int f = 0, v = 0, i;
    for (; f < 2; f++) { for (i = 0; i < 9 && R32(PG_TABLE, AT_FOCAL + 4u * (uint32_t)i) == FOCAL[f][i]; i++) { } if (i == 9) break; }
    for (; v < N_SET; v++) { for (i = 0; i < 9 && R8(PG_TABLE, AT_VALUE + (uint32_t)i) == VALUE[v][i]; i++) { } if (i == 9) break; }
    for (i = 9; i < 12; i++) if (R8(PG_TABLE, AT_VALUE + (uint32_t)i)) return NO_TABLE;
    return f == 2 || v == N_SET ? NO_TABLE : v + 8 * f;
}
static void values(int v) { for (uint32_t i = 0; i < 9u; i++) R8(PG_TABLE, AT_VALUE + i) = VALUE[v][i]; FENCE(); }

/* The core may be reading at any moment. While focal lengths change, all nine values are the same, so it finds 750 um whatever pair
 * it meets; between the steps every look-up that began before has long ended. Upwards from the fourth focal length on the way in and
 * downwards on the way out they also stay in rising order at every moment. No value is ever above 108 (1080 um). */
static int table_put(int v)
{
    int f = v != SONY;
    if (R32(PG_TABLE, AT_FOCAL + 32u) != FOCAL[f][8] || table_look() < 0) {
        values(FLAT);
        nap(50);
        for (int k = 0; k < 6; k++) { int i = f ? 3 + k : 8 - k; R32(PG_TABLE, AT_FOCAL + 4u * (uint32_t)i) = FOCAL[f][i]; FENCE(); }
        nap(50);
    }
    values(v);
    return table_look() == v + 8 * f ? 0 : NO_WRITE;
}

/* ---- both ---- */
static int option(int i) { uint32_t o = S->cfg[i]; return o <= MAX ? (int)o : SONY; }

/* Brings the camera to what the settings and the lens ask for. */
static int settle(void)
{
    int t = table_look(), v = option(1), r = word_look();
    if (t < 0) return t;
    if (r) return r;
    uint32_t type = R32(PG_LENS, AT_TYPE);
    if (type != 3u) S->wide = type == 4u;                            /* 3: the core works out no limits, so nothing changes */
    int o = S->wide ? option(0) : SONY;
    uint32_t w = word(CAP[o], DEG[o]);
    if (R32(PG_WORD, AT_WORD) != w) r = word_put(w);
    if (!r && t != (v ? v + 8 : SONY)) r = table_put(v);
    return r;
}
/* Sony's numbers again. 0 = they stand there. */
static int back(void)
{
    int r = word_put(word(SONY_CAP, DEG[SONY]));
    if (table_look() != SONY) r |= table_put(SONY);
    S->half = r != 0;                                                /* what stands there now is our own half-done write: the next OFF may finish it */
    return r;
}

/* The numbers the core itself worked out, once they have been the same for half a second. 60 lines at most. */
static void tell(void)
{
    uint32_t v[6] = { R16(PG_LIMIT, 0xfbe) >> 4, R16(PG_LIMIT, 0xfae), R16(PG_LIMIT, 0xfba), R32(PG_LENS, AT_TYPE), R16(PG_OWN, 0x136), R16(PG_OWN, 0x138) };
    int moved = 0;
    for (int i = 0; i < 6; i++) if (S->last[i] != v[i]) { S->last[i] = v[i]; moved = 1; }
    S->same = moved ? 0u : S->same + 1u;
    if (S->same != 5u || S->lines >= 60u) return;
    S->lines++;
    say("# mm: live view and video # um, photo # um (lens type #, its own limits # and #)\n", v);
}

static void *sw_watch(void *arg)
{
    (void)arg;
    while (S->on) {
        if (S->bad != (uint32_t)-NO_WRITE) {
            uint32_t r = (uint32_t)-settle();
            if (r == (uint32_t)-NO_WRITE) (void)back();
            if (r != S->bad) {                                        /* a number of somebody else: leave it, and go on once it is gone */
                S->bad = r;
                if (S->lines < 60u) { S->lines++; say(r ? "hands off: " : "going on", 0); say(WHY[r], 0); say("\n", 0); }
            }
        }
        tell();
        nap(100);
    }
    FENCE();
    S->worker = 0u;
    return (void *)0;
}

/* The two jump table entries of libObj.so: the same bytes at every address */
static int api_known(void)
{
    static const uint8_t ENTRY[2][12] = { { 0x11, 0xc6, 0x8f, 0xe2, 0x68, 0xca, 0x8c, 0xe2, 0xb8, 0xf1, 0xbc, 0xe5 },
                                          { 0x11, 0xc6, 0x8f, 0xe2, 0x69, 0xca, 0x8c, 0xe2, 0x70, 0xfb, 0xbc, 0xe5 } };
    for (int k = 0; k < 2; k++) for (uint32_t i = 0; i < 12u; i++) if (((volatile const uint8_t *)(uintptr_t)sw_api[k])[i] != ENTRY[k][i]) return 0;
    return 1;
}

static int start(void)
{
    uint32_t p = map_page(PG_LIRO, 0), tid = 0u;
    int r = !p ? NO_MEM : *(volatile uint32_t *)(uintptr_t)(p + 4u) == 0x4c49524fu ? 0 : NO_404;              /* "ORIL" */
    unmap(p);
    for (int i = 0; i < N_PG && !r; i++) if (!(S->page[i] = map_page(PAGE[i], i <= PG_TABLE))) r = NO_MEM;
    if (!r) r = word_look();
    if (!r && table_look() < 0) r = NO_TABLE;
    if (!r && R32(PG_LENS, AT_TYPE) == 5u) r = NO_LENS;
    if (!r && !api_known()) r = NO_THREAD;
    if (r) return r;
    S->wrote = 1u;
    r = settle();
    if (!r) {
        S->on = S->worker = 1u;
        FENCE();
        if (((int (*)(uint32_t *, void *, void *(*)(void *), void *))(uintptr_t)sw_api[0])(&tid, (void *)0, sw_watch, (void *)0)) { S->on = S->worker = 0u; r = NO_THREAD; }
        else (void)((int (*)(uint32_t))(uintptr_t)sw_api[1])(tid);
    }
    if (r && !back()) S->wrote = 0u;
    return r;
}

/* 0 = nothing of ours is in the camera any more; 1 = the thread is still busy; below 0 = not known what stands there */
static int stop(void)
{
    S->on = 0u;
    FENCE();
    for (int i = 0; i < 500 && S->worker; i++) nap(10);
    if (S->worker) return 1;
    if (S->wrote) {
        int r = S->half ? 0 : word_look();
        if (!r && !S->half && table_look() < 0) r = NO_TABLE;
        if (!r) r = back();
        if (r) return r;
        S->wrote = 0u;
    }
    unmap_all();
    return 0;
}

#define HERE ((uint32_t)(uintptr_t)&sw_run)
__attribute__((used)) void sw_run(int on, uint32_t rec)
{
    uint32_t v[2];
    if (on) {
        int r = start();
        v[0] = (uint32_t)option(0), v[1] = (uint32_t)option(1);
        say(r ? "refused: " : "ON: live view and video #, photos # (0 Sony, 1 1.5x, 2 2x, 3 Max)\n", v);
        if (!r) return;
        say(WHY[-r], 0);
        say("\n", 0);
        if (!S->wrote) unmap_all();
        (void)mod_show_err(rec, SW_NAME, HERE);
        return;
    }
    mod_off_again(rec, SW_NAME, HERE);
    int r = stop();
    say(!r ? "OFF: Sony's numbers\n" : r > 0 ? "OFF: not yet\n" : "OFF refused: ", 0);
    if (r < 0) { say(WHY[-r], 0); say("\n", 0); }
    if (r) (void)mod_off_kept(rec, SW_NAME, r > 0 ? "Steady Wide: press again" : "Steady: pull the battery", HERE);
}
__attribute__((naked, visibility("default"))) void sw_life(void) { __asm__ volatile("mov r1, r4\n\tb.w sw_run"); }
