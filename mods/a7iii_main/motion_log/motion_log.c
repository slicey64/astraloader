/* motion_log.c -> MotionLog.mod ("Motion Log"). Sony A7 III (ILCE-7M3, firmware 4.04), SMOD v2 with a settings page,
 * no hooks. GPL-3.0-only, because it is built with helper files of Abet Llacer (../cinema_common, from github.com/abetllacer/a7iii-mods-private).
 *
 * While a movie is being recorded it keeps the numbers of the camera's own stabiliser, and after the recording it saves
 * them on the memory card: MOTION/C0012.MLG for the clip C0012.MP4. On a computer motion_steady.py steadies the clip with
 * that file, and motion_gyroflow.py turns it into a .gcsv for Gyroflow. "Show angles" shows live how far the camera turned.
 *
 * Where the numbers come from (all only read, /dev/mem, addresses of av-cam.bin 4.04 minus 0x60000000):
 *   pictures  The camera core keeps the last 16 pictures for its tracking autofocus, 20 bytes each at 0x6460efb2, the
 *             number of the newest at 0x6460efaa (written once per picture by 0x63877dc0). Half-words: +0 turning speed
 *             up/down, +2 left/right, +4 tilt, +6 focal length in mm, +8, +10 where Sony wants the stabilised sensor (up/down,
 *             left/right); byte +14 pictures per second.
 *   packets   The stabiliser chip answers four times per picture, evenly spread, each time with another packet of 128 bytes
 *             (0x640bd9b0, ..a30, ..ab0, ..b30; numbers high byte first; a packet stays until the same one of the next picture). All
 *             four hold at 0x30, 0x32 where the sensor really is: 240 places per second at 60 pictures. Packet 0 also has the
 *             turn of the sensor (0x3a), packet 1 a second tilt speed (0x4a) and the gravity sensor (0x5a, 0x5c, 0x5e).
 *             Packet 3 arrives together with the list's next picture and has the same speeds (0x2a, 0x2c, 0x5c); up/down and
 *             left/right are there a second time (0x0c, 0x0e), 3 ms earlier and 5.45 times finer, but flat above 17 degrees per second.
 * What the numbers mean was measured with the first real clip (26 Dec 2026, notes in README.md).
 * With "Test data" on, all four packets are also kept as they are for the first 25 s of a clip.
 * Nothing is written to the camera's memory. The numbers stay in RAM while the movie runs; the card is touched only
 * 1.5 s after it stopped, with Sony's own file functions (libInfraFsys.so).
 *
 * Log: /tmp_bt/mods/motion_log.log
 */
#include <stdint.h>
#include "../cinema_common/cinema_sys.h"
#include "../cinema_common/cinema_geom.h"
#include "../cinema_common/cinema_draw.h"
#include "../cinema_common/lab_hub.h"
#include "../mod_common/mod_shown.h"

#define ML_LOG          "/tmp_bt/mods/motion_log.log"
#define ML_MAGIC        0x32474c4du        /* "MLG2", also the first word of the file */
#define LAB_SLOT_MOTION 7u                 /* free place in the drawing hub (lab_hub.h; 6 is WiFi Sync) */

enum { CFG_SHOW, CFG_ANGLES, CFG_TEST, CFG_N };
enum { A_GE_INST, A_CANVAS, A_SCISSOR, A_BEGIN, A_END, A_FILLRECT, A_THREAD, A_DETACH, A_IS_REC, A_OPEN, A_WRITE, A_CLOSE,
       A_MKDIR, A_FIRST, A_NEXT, A_DRIVES, A_CODE, D_FSYS = A_CODE, D_PAINT_N, D_UI_PIPE, D_SCREEN, A_N };
extern const uint32_t ml_api[A_N] __attribute__((visibility("hidden")));
static const uint32_t STOCK[A_CODE] = {     /* FNV-1a of the first 12 bytes of every function above, 4.04 */
#include "motion_stock.h"
};

/* ---------------- the camera core's memory ---------------- */
#define PA_RING_PAGE    0x0460e000u        /* 7 pages: newest number, 16 pictures, scale of the numbers */
#define RING_BYTES      0x7000u
#define OFF_NEWEST      0xfaau
#define OFF_RING        0xfb2u
#define OFF_SCALE       0x6d1eu
#define PA_PACKET_PAGE  0x040bd000u
#define OFF_PACKETS     0x9b0u
#define PA_CODE_PAGE    0x03877000u        /* only looked at once, to be sure that this is the camera core of 4.04 */

/* The file: struct head, then `bytes_kept` bytes of entries, then the test data. An entry is one look at the stabiliser with
 * everything that was new: time in microseconds (4 bytes), number of the newest picture 0..15 (1), what follows (1): bits
 * 0 to 3 = a packet each, with the half-words of WANTED; bit 4 = that picture, the first 14 bytes of Sony's 20 and its rate. */
#define HAS_PICTURE 16u
struct dump { uint32_t t, which; uint8_t d[128]; };         /* 136 bytes: one of the four packets, 0..3 */
struct head {                                               /* 128 bytes */
    uint32_t magic, bytes, n_pic, bytes_kept, lost, t_rec, t_first, t_stop, clock, looks, gap;
    uint8_t scale[64], unused[2];
    uint16_t version;
    char clip[12];
    uint32_t n_dump;
};
_Static_assert(sizeof(struct head) == 128, "file layout");

static const uint8_t WANTED[4][7] = { { 0x30, 0x32, 0x3a }, { 0x30, 0x32, 0x4a, 0x5a, 0x5c, 0x5e }, { 0x30, 0x32 }, { 0x30, 0x32, 0x0c, 0x0e } };

/* A picture and its four packets need 60 bytes at 60 pictures per second: 30 minutes fit. The camera's Linux has 112 MB in
 * all, 20 of them easily given up; ours are taken page by page as they fill, and given back after saving. */
#define MAX_KEPT  6600000u
#define MAX_DUMP  6000u
#define FIND_BYTES 4096u                    /* Sony's buffer for one search */
#define AT_DUMP   (FIND_BYTES + MAX_KEPT)
#define MEM_BYTES ((AT_DUMP + MAX_DUMP * 136u + 4095u) & ~4095u)

/* Live angles. A step of the gyroscope is 1/17.8 degree per second; tilt 43/108 of it (measured, README.md). Sums are kept in 1/16 steps. */
struct turn {
    int32_t rest[3], sum[3], w_sum[3];     /* what it shows when still; turned since the last rest; the second that runs */
    int16_t lo[3], hi[3];
    uint32_t n, known, still;
};

enum { P_WAIT, P_REC, P_SAVE, P_SAVED, P_EMPTY, P_FAILED };
struct ml_state {
    uint8_t cfg[16];                       /* written by the loader, one byte per setting */
    uint32_t magic, on, worker, gfxeng;
    uint32_t rec, rec_ms, rec_us;          /* UI thread: a movie is being recorded, when it was looked at, when it began */
    uint32_t phase, phase_ms, rate, rate_ms, rate_n, rate_p, rate_pn;
    uint32_t ring, packet, mem;
    uint32_t n_pic, kept, n_dump, sum[4], lost, last, seen, seen_t, looks, gap, t_last;
    uint32_t known, drawn, files, answer, bad, per_s, silent, none, shown_ms;
    struct turn turn;
    struct head h;
    char clip[12];
};
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define S ((volatile struct ml_state *)(uintptr_t)__smod_bss)
_Static_assert(sizeof(struct ml_state) <= 512, "must fit --bss 512 (build_motion_log.py)");
#define CALL(i, type) ((type)(uintptr_t)ml_api[i])

static inline uint32_t rd32(uint32_t a) { return *(const volatile uint32_t *)(uintptr_t)a; }
static uint32_t now_us(int clock)
{
    long ts[2] = { 0, 0 };
    cs_sc3(CS_NR_CLOCKGET, clock, (long)ts, 0);
    return clock ? (uint32_t)ts[0] * 1000000u + (uint32_t)ts[1] / 1000u : (uint32_t)ts[0];
}

/* Read-only view of the camera core's memory, cached like the core's own (cinema_sys.h CS_O_RDONLY_CLOEXEC). */
static uint32_t view(uint32_t pa, uint32_t bytes)
{
    int fd = (int)cs_sc3(CS_NR_OPEN, (long)"/dev/mem", CS_O_RDONLY_CLOEXEC, 0);
    if (fd < 0) return 0u;
    long m = cs_sc6(CS_NR_MMAP2, 0, (long)bytes, 1, 1, fd, (long)(pa >> 12));
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
    return cs_is_err(m) ? 0u : (uint32_t)m;
}
static void unview(volatile uint32_t *at, uint32_t bytes)
{
    if (*at) cs_sc3(CS_NR_MUNMAP, (long)*at, (long)bytes, 0);
    *at = 0u;
}

static void repaint(void)                  /* see expo_lab.c */
{
    volatile uint8_t *n = (volatile uint8_t *)(uintptr_t)ml_api[D_PAINT_N];
    uint32_t fd = rd32(ml_api[D_UI_PIPE]);
    if (!*n) *n = 1u;
    __sync_synchronize();
    if (fd >= 3u && fd < 1024u) cs_sc3(CS_NR_WRITE, (long)fd, (long)"x", 1);
}

static void phase(uint32_t p)
{
    S->phase_ms = cs_now_ms();
    S->phase = p;
    repaint();
}

/* ---------------- live angles ---------------- */
static const int16_t STILL[3] = { 40, 40, 100 };                     /* 2.4 degrees per second between the smallest and the largest */

/* One picture's turning speeds. After a second without movement they are taken as what the gyroscope shows at rest. The
 * angles stay on the screen until the camera moves again, and that movement starts from zero. */
static void turn(int a, int b, int c, uint32_t rate)
{
    volatile struct turn *w = &S->turn;
    const int v[3] = { a, b, c };
    int moves = 0;
    if (!w->n) for (int k = 0; k < 3; k++) { w->lo[k] = w->hi[k] = (int16_t)v[k]; w->w_sum[k] = 0; }
    w->n++;
    for (int k = 0; k < 3; k++) {
        if (v[k] < w->lo[k]) w->lo[k] = (int16_t)v[k];
        if (v[k] > w->hi[k]) w->hi[k] = (int16_t)v[k];
        w->w_sum[k] += v[k];
        moves |= w->hi[k] - w->lo[k] > STILL[k];
        if (!w->still) w->sum[k] += v[k] * 16 - w->rest[k];
        if (w->sum[k] > 80000000 || w->sum[k] < -80000000) w->sum[k] = 0;
    }
    if (w->known && moves) {
        if (w->still) for (int k = 0; k < 3; k++) w->sum[k] = w->w_sum[k] * 16 - w->rest[k] * (int32_t)w->n;
        w->still = w->n = 0u;
        return;
    }
    if (w->n < rate) return;
    int n = (int)w->n, even = 1;                                     /* a slow, even pan is not a rest */
    for (int k = 0; k < 3; k++) { int d = w->w_sum[k] * 16 / n - w->rest[k]; if (d > 16 * STILL[k] || d < -16 * STILL[k]) even = 0; }
    w->n = 0u;
    if (w->known && !even) return;
    for (int k = 0; k < 3; k++) { w->rest[k] = w->w_sum[k] * 16 / n; if (!w->known) w->sum[k] = 0; }
    w->still = w->known && !moves;                                   /* the very first second only gives a first guess */
    w->known = 1u;
}

/* ---------------- keeping the numbers (own thread) ---------------- */
static uint8_t *entry(uint32_t t, uint32_t number, uint32_t what, uint32_t bytes)
{
    volatile struct ml_state *s = S;
    if (s->kept + bytes + 6u > MAX_KEPT) return (uint8_t *)0;
    uint8_t *p = (uint8_t *)(uintptr_t)(s->mem + FIND_BYTES + s->kept);
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(t >> 8 * i);
    p[4] = (uint8_t)number;
    p[5] = (uint8_t)what;
    s->kept += bytes + 6u;
    return p + 6;
}

static void picture(uint32_t i, uint32_t t)
{
    volatile struct ml_state *s = S;
    const volatile int16_t *e = (const volatile int16_t *)(uintptr_t)(s->ring + OFF_RING + 20u * i);
    uint32_t rate = (uint16_t)e[7] & 0xffu;
    s->per_s = rate >= 20u && rate <= 250u ? rate : 60u;
    s->silent = 0u;
    s->rate_n++;
    if (s->cfg[CFG_ANGLES]) turn(e[0], e[1], e[2], s->per_s);
    if (s->phase != P_REC) return;
    uint8_t *p = entry(t, i, HAS_PICTURE, 14u);
    if (!p) { s->lost++; return; }
    for (int k = 0; k < 7; k++) {
        uint32_t v = k < 6 ? (uint16_t)e[k] : rate;
        p[2 * k] = (uint8_t)v;
        p[2 * k + 1] = (uint8_t)(v >> 8);
    }
    s->n_pic++;
}

#define CHECK 0x0f0fu                       /* all half-words of a packet, exclusive-or, as Sony checks it */

/* Copies the packets and says which ones are new. One that is just being written has a wrong check sum: the next look gets it. */
static uint32_t fetch(uint32_t w[4][32])
{
    volatile struct ml_state *s = S;
    uint32_t what = 0u;
    for (uint32_t k = 0; k < 4u; k++) {
        const volatile uint32_t *p = (const volatile uint32_t *)(uintptr_t)(s->packet + OFF_PACKETS + 128u * k);
        uint32_t sum = 1u, x = 0u;
        for (int i = 0; i < 32; i++) {
            x ^= w[k][i] = p[i];
            sum = (sum ^ w[k][i]) * 0x01000193u;
        }
        if (sum == s->sum[k]) continue;
        if (((x ^ x >> 16) & 0xffffu) != CHECK) { s->bad++; continue; }
        s->sum[k] = sum;
        what |= 1u << k;
        s->rate_pn++;
    }
    return what;
}

static void packets(uint32_t t, uint32_t w[4][32], uint32_t what)
{
    volatile struct ml_state *s = S;
    uint32_t bytes = 0u;
    for (uint32_t k = 0; k < 4u; k++) for (int i = 0; what >> k & 1u && i < 7 && WANTED[k][i]; i++) bytes += 2u;
    if (what & 8u && ++s->silent > 8u && s->cfg[CFG_ANGLES]) {       /* no list in this mode: packet 3 has the same speeds */
        const uint8_t *q = (const uint8_t *)w[3];
        turn((int16_t)(q[0x2a] << 8 | q[0x2b]), (int16_t)(q[0x2c] << 8 | q[0x2d]), (int16_t)(q[0x5c] << 8 | q[0x5d]), s->per_s ? s->per_s : 60u);
    }
    if (!what || s->phase != P_REC) return;
    uint8_t *to = entry(t, s->seen, what, bytes);
    for (uint32_t k = 0; to && k < 4u; k++) {
        if (!(what >> k & 1u)) continue;
        const uint8_t *q = (const uint8_t *)w[k];
        for (int i = 0; i < 7 && WANTED[k][i]; i++) {                 /* theirs: high byte first; the file: low byte first */
            *to++ = q[WANTED[k][i] + 1];
            *to++ = q[WANTED[k][i]];
        }
        if (s->cfg[CFG_TEST] && s->n_dump < MAX_DUMP) {
            struct dump *d = (struct dump *)(uintptr_t)(s->mem + ((AT_DUMP + 3u) & ~3u)) + s->n_dump++;
            d->t = t;
            d->which = k;
            for (int i = 0; i < 32; i++) ((uint32_t *)d->d)[i] = w[k][i];
        }
    }
}

/* One look. The camera core raises the number first and then fills in the picture, so the newest one is taken a look (and at least 1 ms) later. */
static void look(uint32_t t)
{
    volatile struct ml_state *s = S;
    uint32_t w[4][32], what = fetch(w);                              /* first: packet 3 comes a moment before its picture is in the list */
    uint32_t i = *(const volatile uint16_t *)(uintptr_t)(s->ring + OFF_NEWEST);
    if (s->looks++ && t - s->t_last > s->gap) s->gap = t - s->t_last;
    s->t_last = t;
    if (i < 16u) {
        if (i != s->seen) {
            while (s->last != ((i - 1u) & 15u)) {
                s->last = (s->last + 1u) & 15u;
                picture(s->last, s->last == s->seen ? s->seen_t : t);
            }
            s->seen = i;
            s->seen_t = t;
        } else if (s->last != i && t - s->seen_t >= 1000u) {
            s->last = i;
            picture(i, s->seen_t);
        }
    }
    packets(t, w, what);
    uint32_t ms = cs_now_ms();
    if (ms - s->rate_ms >= 1000u) {
        s->rate = s->rate_n;
        s->rate_p = s->rate_pn;
        s->none = s->rate || s->rate_p ? 0u : s->none + 1u;          /* seconds without any number */
        s->rate_n = s->rate_pn = 0u;
        s->rate_ms = ms;
    }
}

/* From now on; what is there already is old. */
static void catch_up(void)
{
    volatile struct ml_state *s = S;
    s->last = s->seen = *(const volatile uint16_t *)(uintptr_t)(s->ring + OFF_NEWEST) & 15u;
    s->rate = s->rate_n = s->rate_p = s->rate_pn = s->silent = s->none = s->looks = s->gap = 0u;
    s->rate_ms = cs_now_ms();
    for (uint32_t i = 0; i < sizeof(struct turn) / 4u; i++) ((volatile uint32_t *)&s->turn)[i] = 0u;
}

static void begin(void)
{
    volatile struct ml_state *s = S;
    const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)(s->ring + OFF_SCALE);
    volatile struct head *h = &s->h;
    s->n_pic = s->kept = s->n_dump = s->sum[0] = s->sum[1] = s->sum[2] = s->sum[3] = s->lost = s->bad = 0u;
    catch_up();
    for (int i = 0; i < 64; i++) h->scale[i] = p[i];
    h->clock = now_us(0);
    h->t_first = now_us(1);
    h->t_rec = s->rec_us;
    phase(P_REC);
}

/* ---------------- the memory card, with Sony's file functions ---------------- */
/* Drive letters of the memory cards: slot 1 in [0], slot 2 in [1], 0 = none (the drive table names each drive's device). */
static void cards(char letter[2])
{
    uint32_t mask = CALL(A_DRIVES, uint32_t (*)(void))();
    letter[0] = letter[1] = 0;
    for (uint32_t i = 0; i < 26u; i++) {
        uint32_t rec = mask >> i & 1u ? rd32(ml_api[D_FSYS] + 4u * i) : 0u;
        if (!rec) continue;
        const volatile char *d = (const volatile char *)(uintptr_t)(rec + 0x954u);
        int slot = d[0] == '/' && d[1] == 'd' && d[5] == 'm' && d[6] == 'm' && d[7] == 'c' ? (d[8] == 'b') :
                   d[0] == '/' && d[1] == 'd' && d[5] == 'm' && d[6] == 's' ? 1 : -1;
        if (slot >= 0 && !letter[slot]) letter[slot] = (char)('A' + i);
    }
}

static char *add(char *to, const char *from) { while (*from) *to++ = *from++; *to = 0; return to; }

/* The newest clip of all cards: its name without ".MP4"; returns its date and time, 0 = there is none. */
static uint32_t newest(char name[12], char *card, const char letter[2])
{
    uint32_t best = 0u, at = S->mem;       /* Sony's buffer for one search, 2,112 bytes */
    name[0] = 0;
    for (int c = 0; c < 2; c++) {
        char path[40];
        if (!letter[c]) continue;
        path[0] = letter[c];
        add(path + 1, ":/PRIVATE/M4ROOT/CLIP/*.MP4");
        for (uint32_t i = 0; i < 2112u; i += 4u) *(volatile uint32_t *)(uintptr_t)(at + i) = 0u;
        int rc = CALL(A_FIRST, int (*)(const char *, int, uint32_t))(path, 0x80, at);
        for (int n = 0; !rc && n < 20000; n++) {
            const volatile char *f = (const volatile char *)(uintptr_t)rd32(at);
            uint32_t when = (uint32_t)*(const volatile uint16_t *)(uintptr_t)(at + 0x14u) << 16 | *(const volatile uint16_t *)(uintptr_t)(at + 0x16u);
            if (f && when >= best) {
                int k = 0;
                while (k < 8 && f[k] && f[k] != '.') { name[k] = f[k]; k++; }
                name[k] = 0;
                best = when;
                *card = letter[c];
            }
            rc = CALL(A_NEXT, int (*)(uint32_t))(at);
        }
    }
    return best;
}

static int put(int h, const void *from, uint32_t bytes)
{
    const uint8_t *p = from;
    while (bytes) {
        uint32_t n = bytes > 65536u ? 65536u : bytes;
        int r = CALL(A_WRITE, int (*)(int, const void *, uint32_t))(h, p, n);
        S->answer = (uint32_t)r;
        if (r != (int)n) return 0;
        p += n;
        bytes -= n;
    }
    return 1;
}

static int save(void)
{
    volatile struct ml_state *s = S;
    struct head h;
    char letter[2], name[12], path[40], card = 0, *p;
    int fd = -1, ok;
    cards(letter);
    uint32_t when = newest(name, &card, letter);
    if (!when || when == s->known) {       /* no new MP4: the time of day instead of a clip's name */
        uint32_t t = s->h.clock % 86400u, v[3] = { t / 3600u, t / 60u % 60u, t % 60u };
        name[0] = 'T';
        for (int i = 0; i < 3; i++) { name[1 + 2 * i] = (char)('0' + v[i] / 10u); name[2 + 2 * i] = (char)('0' + v[i] % 10u); }
        name[7] = 0;
        if (!card) card = letter[0] ? letter[0] : letter[1];
    } else s->known = when;
    if (!card) return 0;
    for (uint32_t i = 0; i < sizeof(h) / 4u; i++) ((uint32_t *)&h)[i] = ((const volatile uint32_t *)&s->h)[i];
    h.magic = ML_MAGIC;
    h.bytes = sizeof(h);
    h.n_pic = s->n_pic;
    h.bytes_kept = s->kept;
    h.lost = s->lost;
    h.t_stop = s->t_last;
    h.looks = s->looks;
    h.gap = s->gap;
    h.version = 24u;                       /* the size of a picture in the first version of the file; kept as it was */
    h.n_dump = s->n_dump;
    for (int i = 0; i < 12; i++) h.clip[i] = i < 9 ? name[i] : 0;
    for (int i = 0; i < 12; i++) s->clip[i] = h.clip[i];
    path[0] = card;
    p = add(path + 1, ":/MOTION");
    CALL(A_MKDIR, int (*)(const char *))(path);          /* an error when it is there already */
    *p++ = '/';
    add(add(p, name), ".MLG");
    if (CALL(A_OPEN, int (*)(const char *, int *, int))(path, &fd, 6)) return 0;
    ok = put(fd, &h, sizeof(h)) && put(fd, (const void *)(uintptr_t)(s->mem + FIND_BYTES), h.bytes_kept) &&
         put(fd, (const void *)(uintptr_t)(s->mem + ((AT_DUMP + 3u) & ~3u)), h.n_dump * 136u);
    if (CALL(A_CLOSE, int (*)(int))(fd)) ok = 0;
    s->files++;
    return ok;
}

/* Sony's status word (CmnForUseMultipleViewStatus): a menu, playback or the focus magnifier is on the screen; bytes 0x20 and
 * 0x23: a video plays, the photo just taken is shown. */
static int covered(void)
{
    const volatile uint8_t *at = (const volatile uint8_t *)(uintptr_t)ml_api[D_SCREEN];
    return (rd32(ml_api[D_SCREEN]) & (1u << 1 | 0xf0u | 1u << 29 | 1u << 28)) || at[0x20] || at[0x23];
}

__attribute__((used, visibility("hidden"))) void *ml_worker(void *arg)
{
    volatile struct ml_state *s = S;
    char letter[2], name[12], card = 0;
    int watching = 0;
    (void)arg;
    cs_sleep_ms(300);
    cards(letter);
    s->known = newest(name, &card, letter);
    while (s->on) {
        if (!s->rec) {
            if (!s->cfg[CFG_ANGLES]) { watching = 0; cs_sleep_ms(40); continue; }
            if (!watching) catch_up();
            watching = 1;
            look(now_us(1));
            uint32_t ms = cs_now_ms();
            if (ms - s->shown_ms >= 200u) { s->shown_ms = ms; if (!covered()) repaint(); }
            cs_sleep_ms(1);
            continue;
        }
        begin();
        int policy = (int)cs_sc3(157 /* sched_getscheduler */, 0, 0, 0), prio = 0, zero = 0, fast = 0;
        cs_sc3(155 /* sched_getparam */, 0, (long)&prio, 0);
        if (s->cfg[CFG_TEST] && policy >= 0) fast = cs_sc3(156 /* sched_setscheduler */, 0, 5 /* SCHED_IDLE */, (long)&zero) == 0;
        while (s->on && s->rec) {
            uint32_t t = now_us(1);
            look(t);
            uint32_t ms = cs_now_ms();
            if (s->cfg[CFG_ANGLES] && ms - s->shown_ms >= 200u) { s->shown_ms = ms; repaint(); }
            /* Test data, first 4 seconds: look as often as the processor has nothing else to do. This shows how often the
             * stabiliser's packets really come; a sleeping thread sees one every 10 ms (HZ = 100). */
            if (fast && t - s->rec_us < 4000000u) { for (int i = 0; i < 1500; i++) __asm__ volatile("nop"); continue; }
            if (fast) { cs_sc3(156, 0, policy, (long)&prio); fast = 0; }
            cs_sleep_ms(1);
        }
        if (fast) cs_sc3(156, 0, policy, (long)&prio);
        watching = 0;
        if (!s->on) break;
        phase(P_SAVE);
        for (uint32_t from = cs_now_ms(); s->on && !s->rec && cs_now_ms() - from < 1500u;) cs_sleep_ms(20);     /* Sony finishes the clip first */
        if (!s->on) break;
        cs_log(ML_LOG, "ml_pictures", s->n_pic);
        cs_log(ML_LOG, "ml_bytes", s->kept);
        cs_log(ML_LOG, "ml_torn", s->bad);
        int ok = save();
        cs_log(ML_LOG, ok ? "ml_saved" : "ml_not_saved", s->answer);
        phase(!ok ? P_FAILED : s->n_pic ? P_SAVED : P_EMPTY);
        cs_sc3(220 /* madvise */, (long)(s->mem + FIND_BYTES), (long)(MEM_BYTES - FIND_BYTES), 4 /* give the memory back */);
    }
    __sync_synchronize();
    s->worker = 0u;
    return (void *)0;
}

/* ---------------- one line on the screen (Sony's UI thread) ---------------- */
typedef struct { uint8_t r, g, b, a; } col_t;
typedef struct { int16_t x, y, w, h; } rect_t;
static const col_t PAPER = { 0x10, 0x10, 0x14, 0xff }, WHITE = { 0xff, 0xff, 0xff, 0xff };

static void box(void *cv, const col_t *c, int x, int y, int w, int h)
{
    rect_t r = { (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
    CALL(A_FILLRECT, void (*)(void *, const col_t *, const rect_t *))(cv, c, &r);
}
static void text(void *cv, int x, int y, const char *t)
{
    for (; *t; t++, x += 12) {
        const uint8_t *g = cd_glyph(*t);
        for (int c = 0; c < 5; c++) for (int r = 0; r < 7; r++) {
            int n = 0;
            while (r + n < 7 && g[c] >> (r + n) & 1) n++;
            if (n) box(cv, &WHITE, x + 2 * c, y + 2 * r, 2, 2 * n);
            r += n;
        }
    }
}
static char *num(char *to, uint32_t v)
{
    char b[10];
    int n = 0;
    do { b[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 10);
    while (n) *to++ = b[--n];
    *to = 0;
    return to;
}

/* "RIGHT 12.3": the sum in words and tenths of a degree. sum / 16 / 17.8 / pictures per second, times 10. */
static char *angle(char *to, const char *plus, const char *minus, int32_t sum, uint32_t per_s)
{
    int32_t v = sum * 25 / (int32_t)(712u * per_s);
    uint32_t u = v < 0 ? (uint32_t)-v : (uint32_t)v;
    to = num(add(add(to, v < 0 ? minus : plus), " "), u / 10u);
    *to++ = '.';
    return num(to, u % 10u);
}

static char *angles(char *p)
{
    volatile struct ml_state *s = S;
    uint32_t per_s = s->per_s ? s->per_s : 60u;
    if (s->none || !s->turn.known) return add(p, s->none ? "NO NUMBERS IN THIS MODE" : "ONE MOMENT");
    p = add(angle(p, "RIGHT", "LEFT", s->turn.sum[1], per_s), "  ");
    p = add(angle(p, "UP", "DOWN", s->turn.sum[0], per_s), "  ");
    p = add(angle(p, "TILT", "TILT -", s->turn.sum[2] / 108 * 43, per_s), s->rate ? "  " : "  P");
    return add(num(p, s->rate ? s->rate : s->rate_p / 4u), "/S");
}

__attribute__((used, visibility("hidden"))) void ml_draw(void)
{
    volatile struct ml_state *s = S;
    if (s->magic != ML_MAGIC || !s->on) return;
    uint32_t now = cs_now_ms(), ph = s->phase;
    if (now - s->rec_ms >= 100u) {
        uint32_t r = CALL(A_IS_REC, uint32_t (*)(void *))((void *)0) & 0xffu ? 1u : 0u;
        if (r && !s->rec) s->rec_us = now_us(1);
        __sync_synchronize();
        s->rec = r;
        s->rec_ms = now;
    }
    if (covered()) return;
    int say = s->cfg[CFG_SHOW] && ph && !(ph >= P_SAVED && now - s->phase_ms > 6000u), live = s->cfg[CFG_ANGLES] && (!say || ph == P_REC);
    if (!say && !live) return;
    char line[64], *p = live ? line : add(line, "MOTION ");
    if (live) angles(p);
    else if (ph == P_REC) add(num(add(num(p, s->rate), "/S  "), s->rate_p), "/S");
    else if (ph == P_SAVE) add(p, "SAVING");
    else if (ph == P_EMPTY) add(p, "- NO NUMBERS CAME");
    else if (ph == P_FAILED) add(p, "- NOT SAVED");
    else {
        char c[12];
        for (int i = 0; i < 12; i++) c[i] = s->clip[i];
        p = add(add(p, c), ": ");
        num(p, s->n_pic);
    }
    int n = 0;
    while (line[n]) n++;
    void *cv = CALL(A_CANVAS, void *(*)(void))();
    if (!cv) return;
    int in_scene = *((const volatile uint8_t *)cv + 0x404u) & 1;
    CALL(A_SCISSOR, void (*)(int, int, int, int))(0, 0, 640, 480);
    if (!in_scene) CALL(A_BEGIN, void (*)(const void *))((const void *)0);
    /* Below Sony's remaining minutes; one row lower when a mod is ON that may have its own box there. */
    const volatile struct pr_hub *h = lab_hub_find((uint8_t *)(uintptr_t)s->gfxeng);
    int y = h && (h->slots[LAB_SLOT_FOCUS] || h->slots[LAB_SLOT_EXPO] || h->slots[LAB_SLOT_WIFI]) ? 114 : 84;
    box(cv, &PAPER, 100, y, 12 * n + 10, 22);
    text(cv, 106, y + 4, line);
    if (!in_scene) CALL(A_END, void (*)(void))();
    s->drawn++;
}

/* ---------------- ON / OFF (called by the loader on Sony's UI thread) ---------------- */
static uint32_t start(void)
{
    static const uint8_t WRITER[16] = { 0x25, 0x4b, 0x00, 0x22, 0xf0, 0xb5, 0x7b, 0x44, 0x85, 0xb0, 0x24, 0x4d, 0x19, 0x88, 0x01, 0xa8 };
    volatile struct ml_state *s = S;
    uint32_t th = 0u, code;
    for (uint32_t i = 0; i < A_CODE; i++) {
        const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)(ml_api[i] & ~1u);
        uint32_t h = 0x811c9dc5u;
        for (int k = 0; k < 12; k++) h = (h ^ p[k]) * 0x01000193u;
        if (h != STOCK[i]) return 0x100u | i;
    }
    if (!(code = view(PA_CODE_PAGE, 4096u))) return 0x200u;
    for (uint32_t i = 0; i < 16u; i++) if (((const volatile uint8_t *)(uintptr_t)code)[0xdc0u + i] != WRITER[i]) th = 1u;
    unview(&code, 4096u);
    if (th) return 0x201u;                 /* another camera core than 4.04 */
    s->ring = view(PA_RING_PAGE, RING_BYTES);
    s->packet = view(PA_PACKET_PAGE, 4096u);
    long m = cs_sc6(CS_NR_MMAP2, 0, (long)MEM_BYTES, 3, 0x4022 /* private, anonymous, no reserve */, -1, 0);
    s->mem = cs_is_err(m) ? 0u : (uint32_t)m;
    if (!s->ring || !s->packet || !s->mem) return 0x300u;
    s->gfxeng = CALL(A_GE_INST, uint32_t (*)(void))();
    s->magic = ML_MAGIC;
    s->on = s->worker = 1u;
    __sync_synchronize();
    if (!lab_hub_register((uint8_t *)(uintptr_t)s->gfxeng, LAB_SLOT_MOTION, (uint32_t)(uintptr_t)&ml_draw | 1u)) return 0x400u;
    if (CALL(A_THREAD, int (*)(void *, const void *, void *, void *))(&th, (const void *)0, (void *)((uintptr_t)&ml_worker | 1u), (void *)0)) {
        lab_hub_unregister((uint8_t *)(uintptr_t)s->gfxeng, LAB_SLOT_MOTION);
        return 0x500u;
    }
    CALL(A_DETACH, int (*)(uint32_t))(th);
    return 0u;
}

static void tidy(void)
{
    volatile struct ml_state *s = S;
    s->on = s->worker = s->magic = 0u;
    unview(&s->ring, RING_BYTES);
    unview(&s->packet, 4096u);
    unview(&s->mem, MEM_BYTES);
}

__attribute__((used, visibility("hidden"))) void ml_start(int on, uint32_t rec)
{
    (void)on;
    uint32_t r = start();
    cs_log(ML_LOG, r ? "ml_refused" : "ml_on", r);
    if (r) { tidy(); mod_show_err(rec, "Motion Log", (uint32_t)(uintptr_t)&ml_start); }
}

__attribute__((naked, visibility("default"))) void ml_on(void)
{
    __asm__ volatile("mov r1, r4\n\tb.w ml_start");                  /* r4 = the loader's record */
}

__attribute__((used, visibility("default"))) void ml_off(void)
{
    volatile struct ml_state *s = S;
    if (s->magic != ML_MAGIC) return;
    s->on = 0u;
    __sync_synchronize();
    lab_hub_unregister((uint8_t *)(uintptr_t)s->gfxeng, LAB_SLOT_MOTION);
    for (int i = 0; i < 400 && s->worker; i++) cs_sleep_ms(20);      /* a file that is being written is finished first */
    cs_log(ML_LOG, "ml_off", s->worker);
    if (!s->worker) tidy();                                           /* never take the memory from under a running thread */
    repaint();
}

/* An option was changed while ON: a line that is no longer wanted disappears. */
__attribute__((used, visibility("default"))) void ml_cfg(int reason)
{
    (void)reason;
    if (S->magic == ML_MAGIC && S->on) repaint();
}
