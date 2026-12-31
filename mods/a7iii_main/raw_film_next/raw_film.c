/* raw_film.c - RAW Film for the Sony A7 III (ILCE-7M3, firmware 4.04), SMOD v2, RAM only, no hooks.
 *
 * Films RAW along with Sony's own clip: ON, then the red button starts and stops both. Or a test film of some seconds in movie standby.
 * Sony's camera core can give a RAW picture of a movie frame next to the normal one (notes/raw4k.md). It keeps twelve frame objects; each
 * is prepared one whole frame before the hardware is set up for it. In that time this mod writes into the object what Sony's own
 * one-shot request leaves there: number, address, size, kind and "RAW wanted". Sony's code then sets up the hardware. The finished frames go from
 * their memory to both cards the way Sony saves its photos ("direct file area"): the main processor never touches them.
 *
 * What it writes in the camera's memory: these five fields of a prepared frame object, and at the end the lock object's marks, as Sony's own
 * stop does. No register, no code. The memory for the frames comes from Sony's memory manager (248 MB that Sony leaves free in movie mode) and
 * is given back after the film. While the mod only waits for the red button it holds nothing. If a frame does not come back from the hardware, the memory stays reserved: only the battery helps then.
 *
 *   0x643496bc  twelve frame objects, 0xeb8 each, in use = first word 0x646bdc10: +0xbc a photo's memory number, +0x16c RAW width once it is set up,
 *               +0x1a0 Sony's count of the frames, +0x1b0 sensor mode, +0xe28 / +0xe29 photo / RAW wanted, +0xe2a number, +0xe2c address, +0xe30 size, +0xe34 kind
 *   0x643ab4ac  lock object, 0x28 each, index in 0x6468d490: +0 +8 +9 done, +0xa 2 = a RAW is finished, +0xc its number, +0x10 its address
 *   0x639345d8  prepares a frame   0x6393ca30, 0x6393cb40  look at "RAW wanted"   0x63adfe20  "RAW finished"
 *   kinds: 2 = one byte per pixel (Sony's normal compressed RAW), 1 and 4 = half a byte
 *
 * Files: X:/RF0001/F0000000.RAW (number of its first frame) and INFO.TXT on each card, see notes/raw4k.md. A RAW file holds bare frames, up to 512 MB,
 * in the order in which they were saved; its last 4 KB are text that names them ("RAWFILM1", "frames=12-18,26-32"). Few long files, because every
 * opening of a file on the card of Sony's clip makes the clip write its own folder entry again.
 * Threads: one looks at the frames at every tick of the kernel (10 ms) and owns all memory slots, one for each card saves.
 * Log: /tmp_bt/mods/raw_film.log
 */
#include <stdint.h>
#include "../cinema_common/cinema_sys.h"
#include "../cinema_common/lab_hub.h"
#include "../cinema_common/cinema_draw.h"
#include "../mod_common/mod_off_kept.h"

#define RF_NAME      "RAW Film"
#define RF_LOG       "/tmp_bt/mods/raw_film.log"
#define RF_MAGIC     0x314d4652u     /* "RFM1" */
#define STILL_MS     3000u
#define DONE_MS      1500u
#define WORK_BYTES   0x14000u        /* the film's tables, then the text with one read of Sony's list */
#define TEXT_MAX     0xf000u
#define TEXT_END     0x2000u         /* so much of the text is kept for what comes after Sony's list */
#define LOG_JOBS     256u
#define LOG_SECONDS  200u
#define JOB_BYTES    22000000u       /* a card gets at most so much at once and writes it in one call: every call costs it about 10 ms on top (films of 28 Dec on the camera), but a clip on that card waits for the call's end */
#define LIST_MAX     0x7000u         /* Sony's list; it had 11 KB in the virtual camera */
#define MAX_PIECES   2u
#define MAX_SLOTS    168u
#define ENOUGH       80u             /* more slots than this are not asked for: HD needs a fifth of the memory */
#define MAX_GROUP    8u              /* frames in one call: Sony's direct file area takes at most 8 pieces */
#define CARD_MS      20000u          /* a card that does not finish one call in this time is given up */
#define KEEP_CLIP    1024u           /* MB that stay free on a card while Sony's clip runs; without a clip KEEP_ALONE */
#define KEEP_ALONE   64u
#define KEEP_RING    256u            /* the film ends this much earlier: the frames in memory still have to go onto the card */
#define EXISTS       0x80000022u     /* Fsys_Mkdir: the folder is there already */
#define CARD_FULL    0x80010003u     /* Fsys_Write */
#define FILE_MAX     0x20000000u     /* bytes in one RAW file, with its last block */
#define TAIL         4096u           /* that last block: text, which frames the file holds */
#define STREAM       0x26            /* Fsys_Open: write, create, as Sony's second recording does it: whole free blocks of the card, nothing of the clip's is touched */
#define CLIP_MS      15000u          /* so long is waited for the end of Sony's clip before INFO.TXT is written to the end */
#define AREAS_BUSY   0x80000005u     /* mcmn_buf_SetDirectFileArea: both areas are taken */
#define R_NO_ROOM    1               /* results of save(): this card is full enough; told to stop */
#define R_DROPPED    2
#define OBJECTS      12u
#define OBJ_LEN      0xeb8u
#define IN_USE       0x646bdc10u
#define NO           0xffffu

enum { FINE, E_CARD, E_NAME, E_OPEN, E_WRITE, E_CLOSE, E_MEM, E_BUSY, E_MODE, E_NOT_DONE, E_SIZE, E_FULL, E_THREAD, E_ROOM, E_DIAL };
enum { CFG_START, CFG_PICTURE, CFG_FORMAT, CFG_CARDS, CFG_FRAMES, CFG_LENGTH };

enum { A_NEW, A_EV_CTOR, A_EV_PUSH, A_EV_MGR, A_PTHREAD_CREATE, A_PTHREAD_DETACH, A_GE_INST, A_POSTRENDER, A_CANVAS, A_SCISSOR,
       A_BEGIN, A_END, A_FILLRECT, A_PAINT_ASK, A_PAINT_DONE, A_PAINT_N, A_OPEN, A_WRITE, A_CLOSE, A_LETTER, A_ALLOC, A_EXTENT, A_FREE, A_MKDIR,
       A_SET_AREA, A_CLEAR_AREA, A_SPACE, A_N };
extern const uint32_t rf_api[] __attribute__((visibility("hidden")));
extern const uint32_t rf_vu_api[] __attribute__((visibility("hidden")));
extern const uint32_t rf_fs_api[] __attribute__((visibility("hidden")));
enum { FS_TRY, FS_UNLOCK, FS_LOCK_ID };                               /* the lock Sony's file functions take for one card */

/* The camera core's pages (physical). Only the first one and the pool of frame objects are mapped for writing. */
enum { P_LOCK, P_WHICH, P_PATH, P_MODE, P_PREPARE, P_LOOKS, P_CODE2, P_N };
static const uint32_t PAGE[P_N] = { 0x043ab000u, 0x0468d000u, 0x04339000u, 0x040e1000u, 0x03934000u, 0x0393c000u, 0x03adf000u };
#define POOL_PAGE  0x04349000u
#define POOL_BYTES 0xc000u

struct rf_state {
    uint8_t  cfg[8];                 /* the loader writes the chosen option indices here */
    uint32_t magic, on, worker;
    uint32_t gfxeng;
    uint32_t page[P_N], pool;
    uint32_t ui_rec;                 /* isMovieRecording(), asked on the UI thread */
    uint32_t over;                   /* where Sony's view status word is (0 = not found) */
    uint32_t next_no, last_err;
    uint32_t bad_slot;               /* the card slot with the last error */
    uint32_t stuck;                  /* 1 a frame never came back, 2 a card never answered, 3 Sony refused a request: hands off until the battery was out */
    uint32_t show_until, painted, paint_left, paint_ms, text_ver;
    char     text[44];
};
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define S ((volatile struct rf_state *)(uintptr_t)__smod_bss)
_Static_assert(sizeof(struct rf_state) <= 512, "rf_state must fit --bss 512 (build_raw_film.py)");

#define NONE (~0u)
static inline uint32_t rd32(uint32_t a) { return *(const volatile uint32_t *)(uintptr_t)a; }
static inline uint32_t rd16(uint32_t a) { return *(const volatile uint16_t *)(uintptr_t)a; }
static inline uint32_t rd8(uint32_t a)  { return *(const volatile uint8_t *)(uintptr_t)a; }
static inline void wr32(uint32_t a, uint32_t v) { *(volatile uint32_t *)(uintptr_t)a = v; }
static inline void wr16(uint32_t a, uint32_t v) { *(volatile uint16_t *)(uintptr_t)a = (uint16_t)v; }
static inline void wr8(uint32_t a, uint32_t v)  { *(volatile uint8_t *)(uintptr_t)a = (uint8_t)v; }

/* The compiler calls this one for "= { 0 }". */
__attribute__((used, visibility("hidden"))) void *memset(void *d, int c, uint32_t n)
{
    volatile uint8_t *p = (volatile uint8_t *)d;
    while (n--) *p++ = (uint8_t)c;
    return d;
}

static uint32_t path_now(void) { return rd32(S->page[P_PATH] + 0xe28u); }                 /* 2 = photo live view, 8 = movie, 9 = recording */
static uint32_t mode_now(void) { return rd32(S->page[P_MODE] + 0x498u); }

/* Does something lie over the live picture? A menu 2, playback 200000f0, a warning 4000, Fn 8000000, Quick Navi 800000, card repair 100000, a page of its own,
 * a clip that plays, the photo just taken (as in button_keys.c). The camera path stays "movie" while the menu is open. */
static uint32_t over_now(void) { uint32_t w = S->over; return w && ((rd32(w) & 0x28d040f2u) || rd8(w + 0x11u) || rd8(w + 0x20u) || rd8(w + 0x23u)) ? 1u : 0u; }

/* ---------------- box and log (as in RAW Probe) ---------------- */

static uint32_t t_add(char *t, uint32_t k, const char *a) { while (a && *a && k < 43u) t[k++] = *a++; return k; }
static uint32_t t_num(char *t, uint32_t k, uint32_t n)
{
    char d[10];
    int dn = 0;
    do { d[dn++] = (char)('0' + n % 10u); n /= 10u; } while (n && dn < 10);
    while (dn && k < 43u) t[k++] = d[--dn];
    return k;
}

/* text, number, text, number (NONE = no number); at most 43 characters. ms = how long it stays. */
static void say(uint32_t ms, const char *a, uint32_t n, const char *b, uint32_t m)
{
    volatile struct rf_state *s = S;
    char t[44];
    uint32_t k = t_add(t, 0u, a);
    if (n != NONE) k = t_num(t, k, n);
    k = t_add(t, k, b);
    if (m != NONE) k = t_num(t, k, m);
    s->text_ver++;                                                    /* odd while the text changes */
    __sync_synchronize();
    for (uint32_t i = 0u; i < 44u; i++) s->text[i] = i < k ? t[i] : 0;
    __sync_synchronize();
    s->text_ver++;
    s->show_until = (cs_now_ms() + ms) | 1u;
}

static void repaint(void)
{
    volatile uint8_t *n = (volatile uint8_t *)(uintptr_t)rf_api[A_PAINT_N];
    uint32_t mgr = rd32(rf_api[A_EV_MGR]);
    if (!mgr) return;
    if (*n < 2u) *n = 2u;
    void *ev = ((void *(*)(uint32_t))(uintptr_t)rf_api[A_NEW])(0x10u);
    if (!ev) return;
    ((void (*)(void *, uint32_t, uint32_t, uint32_t))(uintptr_t)rf_api[A_EV_CTOR])(ev, 0x150701a0u /* key notice */, 4u, 1u);
    ((void (*)(uint32_t, void *, uint32_t))(uintptr_t)rf_api[A_EV_PUSH])(mgr, ev, 1u);
}

static void nap(uint32_t ms)
{
    volatile struct rf_state *s = S;
    uint32_t now = cs_now_ms();
    if (s->show_until && !s->stuck && (int32_t)(now - s->show_until) >= 0) s->show_until = 0u;
    uint32_t want = s->show_until ? s->text_ver + 1u : 0u;
    if (want != s->painted) { s->painted = want; s->paint_left = 2u; s->paint_ms = now - 200u; }
    if (s->paint_left && now - s->paint_ms >= 200u) { s->paint_left--; s->paint_ms = now; repaint(); }
    cs_sleep_ms((long)ms);
}

/* Pages of the core's variables or code (normal cached memory, as the core has it). */
static uint32_t map_page(uint32_t pa, int write, long bytes)
{
    int fd = (int)cs_sc3(CS_NR_OPEN, (long)"/dev/mem", 0x80000 | (write ? 2 : 0), 0);
    if (fd < 0) return 0u;
    long m = cs_sc6(CS_NR_MMAP2, 0, bytes, write ? 3 : 1, 1 /* MAP_SHARED */, fd, (long)(pa >> 12));
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
    return cs_is_err(m) || !m ? 0u : (uint32_t)m;
}

/* ---------------- files ---------------- */

typedef int (*open_t)(const char *, uint32_t *, int);
typedef int (*write_t)(uint32_t, const void *, int);
typedef int (*close_t)(uint32_t);

static uint32_t letter_of(int slot)                                   /* slot 1 is mmcb, slot 2 is mmca; 0 = no card */
{
    char dev[10] = { '/', 'd', 'e', 'v', '/', 'm', 'm', 'c', (char)(slot == 1 ? 'b' : 'a'), 0 };
    uint32_t c = ((uint32_t (*)(const char *))(uintptr_t)rf_api[A_LETTER])(dev) & 0xffu;
    return c >= 'A' && c <= 'Z' ? c : 0u;
}

static int is_there(const char *name)
{
    uint32_t h = 0u;
    if (((open_t)(uintptr_t)rf_api[A_OPEN])(name, &h, 1)) return 0;
    ((close_t)(uintptr_t)rf_api[A_CLOSE])(h);
    return 1;
}

/* ---------------- the text files ---------------- */

struct txt { char *b; uint32_t n; };

static void put_s(struct txt *t, const char *a) { while (*a && t->n < TEXT_MAX) t->b[t->n++] = *a++; }
static void put_d(struct txt *t, const char *name, uint32_t v)
{
    char d[10];
    int n = 0;
    put_s(t, name);
    do { d[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n && t->n < TEXT_MAX) t->b[t->n++] = d[--n];
}
static void put_x(struct txt *t, const char *name, uint32_t v)
{
    put_s(t, name);
    for (int i = 28; i >= 0 && t->n < TEXT_MAX; i -= 4) t->b[t->n++] = "0123456789abcdef"[v >> i & 15u];
}

/* Sony's own list of all reserved memory, as it is. */
static void put_list(struct txt *t, uint32_t max)
{
    int fd = (int)cs_sc3(CS_NR_OPEN, (long)"/proc/udm/dmm_units", CS_O_RDONLY_CLOEXEC, 0), n;
    if (fd < 0) { put_x(t, "no list ", (uint32_t)fd); return; }
    while (t->n < max && (n = (int)cs_sc3(CS_NR_READ, fd, (long)(t->b + t->n), (long)(max - t->n))) > 0) t->n += (uint32_t)n;
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
}

/* ---------------- the film ---------------- */

enum { FREE, WITH, FULL, SAVING, RESTING };                           /* a slot: ours, with a frame of Sony's, picture in it, being saved, not to be trusted for a while */
enum { GONE, WAITS, RUNS };                                           /* a frame object: free, prepared, set up */
enum { EMPTY, READY, DONE };                                          /* what a card's thread has to do */

struct shape { uint16_t mode, w, h, joined, vw, vh, left, top, nw; };      /* stored size (both halves side by side), what is visible of it; nw = the width as Sony notes it in every frame (4K: of the right half) */
static const struct shape SHAPE[] = {
    { 0x05, 2016, 1136, 2016, 2000, 1124,  6, 6, 2016 }, { 0x07, 2016, 1136, 2016, 2000, 1124, 6, 6, 2016 },
    { 0x4c, 4352, 2176, 3864, 3840, 2160, 12, 8, 1928 }, { 0x4d, 4352, 2176, 3864, 3840, 2160, 12, 8, 1928 },
    { 0x13, 5472, 2828, 5024, 5012, 2820,  6, 4, 2512 }, { 0x1f, 6208, 3392, 6024, 6000, 3376, 12, 8, 3008 },
};
struct slot { uint32_t pa, n, v, since; uint16_t no; uint8_t st, seen; };      /* v = Sony's count of the frame that was asked to use it */
struct ob   { uint32_t t0, v, before, seen; uint16_t slot; uint8_t st, set, no_more, sized, bad, doubt; };      /* before / seen = time of the last look before its set-up and of the first one after it; bad = Sony has refused its request; doubt = the request may have come too late */
struct job  { volatile uint32_t st, done; uint32_t first, count, bytes, freed, at, ms, list[16]; int rc; uint16_t slots[8]; };       /* frames first ... first + count - 1; done = so many are on the card; at, ms = when it began, how long it took */
/* One card: the next job is always waiting when one ends. room = free MB, keep = MB that must stay free, drop = stop after this frame, since = when the last call began.
 * h = the open file, frames = how many are in it, t = the text for its end; bad = frames in files that could not be finished */
struct box  {
    volatile uint32_t run, alive, room, drop, busy, since;
    uint32_t letter, keep, clip, lock, most, h, frames, bad, frame_bytes;
    uint32_t put, got, files, kb, ms_all, ms_max, turns;
    int end;
    struct job j[2];
    char name[24], tail[TAIL];
    struct txt t;
};
struct film {
    struct slot s[MAX_SLOTS];
    struct ob   o[OBJECTS];
    struct box  b[2];
    uint16_t q[MAX_SLOTS];                                            /* finished frames in the order of the film */
    uint32_t qn, slots, next;
    uint32_t mode, kind, slot_len, offset, frame_bytes, limit, step, group;
    const struct shape *m;
    uint32_t last_look, asking, full;
    uint32_t trial, trials, size_ok, size_off, period;                /* trial: 0 = none is under way, 1 = the first request is with Sony, alone, 2 = Sony takes our requests */
    uint32_t refused, unseen, row, well, path;                        /* refused = by Sony's own mark; unseen = requests of which this thread saw neither the set-up nor the mark; row = so many of them close together, well = set-ups since the last one */
    uint32_t v_step, v0, v_last, started, passed, t_watch, v_watch, t_up;   /* Sony's own count of the frames: numbers are taken from it, so that a stall of this thread cannot shift the film */
    uint32_t good, wanted, late, wiped, odd, gap_max, free_min, t_first, t_last;
    uint32_t piece[MAX_PIECES], pieces;
    uint16_t took[2][LOG_JOBS], when[2][LOG_JOBS];                    /* for INFO.TXT: how long each job of a card took (ms), and when it began (in 10 ms) */
    uint8_t  low[LOG_SECONDS];                                        /* the fewest free slots in each second */
};
_Static_assert(sizeof(struct film) + 0x100u <= WORK_BYTES - TEXT_MAX, "struct film must fit in front of the text");

static uint32_t lock_at(void) { return S->page[P_LOCK] + 0x4acu + 0x28u * (rd8(S->page[P_WHICH] + 0x490u) & 1u); }
static uint32_t ob_at(uint32_t i)
{
    uint32_t a = 0x6bcu + i * OBJ_LEN;                                /* the pool starts at 0x643496bc; its pages are mapped in one piece */
    return S->pool + a;
}

/* Sony counts the frames itself (24 bits, + v_step from one to the next); the preparation writes the count into the object. */
static uint32_t count_of(uint32_t o) { return rd32(o + 0x1a0u) & 0xffffffu; }
static uint32_t after(uint32_t v, uint32_t v0) { return (v - v0) & 0xffffffu; }

static uint32_t lost(const struct film *f)
{
    uint32_t with = 0u;
    for (uint32_t i = 0u; i < f->slots; i++) with += f->s[i].st == WITH && f->s[i].n < f->wanted;
    return f->wanted - f->good - with;
}

static void rest(struct film *f, struct ob *b, uint32_t now)
{
    f->s[b->slot].st = RESTING;
    f->s[b->slot].since = now;
    b->slot = NO;
}

/* Into the queue, which is sorted by the number in the film. */
static void queue(struct film *f, uint32_t slot)
{
    uint32_t i;
    f->s[slot].st = FULL;
    for (i = f->qn++; i && f->s[f->q[i - 1u]].n > f->s[slot].n; i--) f->q[i] = f->q[i - 1u];
    f->q[i] = (uint16_t)slot;
}

/* The object no longer has our slot: given back by Sony, or already with the next frame. */
static void end_of(struct film *f, struct ob *b, uint32_t now)
{
    const struct slot *x = &f->s[b->slot];
    if (!b->set || !x->seen || x->n == NONE) { rest(f, b, now); return; }
    queue(f, b->slot);
    f->good++;
    f->t_last = now;
    if (!f->t_first) f->t_first = now;
    b->slot = NO;
}

static int is_ours(uint32_t o, const struct film *f, const struct slot *x)
{
    return rd32(o + 0xe2cu) == x->pa && rd32(o + 0xe30u) == f->slot_len && rd16(o + 0xe2au) == x->no && rd8(o + 0xe34u) == f->kind;
}

/* Sony has set the hardware up for this frame. If the object has another count than at the request, this thread was left out for so long that the
 * object is back with a later frame: nobody can tell any more which picture lies in the slot, so it is not saved. The same if the request is gone: Sony wiped it after our last look. */
static void set_up(struct film *f, struct ob *b, uint32_t o, uint32_t now)
{
    struct slot *x = b->slot != NO ? &f->s[b->slot] : (struct slot *)0;
    uint32_t n = NONE, d, ours;
    b->v = count_of(o);
    ours = x && !b->doubt && x->v == b->v && rd8(o + 0xe29u) == 1u && is_ours(o, f, x);
    if (!f->passed++) { f->t_watch = now; f->v_watch = b->v; }
    else if ((d = after(b->v, f->v_last)) != 0u && d < 0x800000u && !f->asking && !f->started && (!f->v_step || d < f->v_step)) f->v_step = d;       /* a missed frame gives a multiple */
    f->v_last = b->v;
    f->t_up = now;
    b->sized = 0u;
    if (ours && ++f->well >= 30u) f->row = 0u;
    if (x && f->trial == 1u) { f->trial = ours ? 2u : 0u; b->set = 1u; x->n = NONE; if (!ours) f->wiped++; return; }     /* the trial's picture is not kept: the film begins with the next frame */
    if (ours && !f->started) { f->started = 1u; f->v0 = b->v; }
    if (f->started && (d = after(b->v, f->v0)) < 0x800000u && !(d % (f->v_step * f->step))) n = d / (f->v_step * f->step);
    if (x) { b->set = 1u; x->n = ours ? n : NONE; if (!ours) f->wiped++; }
    if (n != NONE && n >= f->wanted && (ours || (f->asking && !f->full))) f->wanted = n + 1u;
}

/* Waits a moment, measured: this thread cannot sleep for less than 10 ms, the clock of Sony's kernel. */
static void moment(uint32_t us)
{
    long a[2] = { 0, 0 }, b[2] = { 0, 0 };
    cs_sc3(CS_NR_CLOCKGET, 1, (long)a, 0);
    for (uint32_t i = 0u; i < 4000u; i++) {
        cs_sc3(CS_NR_CLOCKGET, 1, (long)b, 0);
        if ((b[0] - a[0]) * 1000000000L + (b[1] - a[1]) >= (long)us * 1000L || b[0] - a[0] > 1) return;
    }
}

/* Writes the request into a prepared frame: what Sony's own one-shot request leaves there, but the normal picture stays on. Sony's preparation writes
 * its count, then clears +0x16c, and a few microseconds later the request fields (its own code, t/raw4k/order.py): so first wait a moment, and look
 * once more afterwards. A request with a wrong address must never reach the hardware. */
static void hand(struct film *f, struct ob *b, uint32_t o)
{
    uint32_t k, i, left = 0u, v;
    if (f->trial == 1u) return;
    if (cs_now_ms() - b->t0 > f->limit) { f->late++; b->no_more = 1u; return; }
    if (count_of(o) == b->v) return;                                  /* still the count of its last use */
    moment(200u);
    v = count_of(o);
    if (rd32(o) != IN_USE || rd32(o + 0x16cu) || rd8(o + 0xe29u) || rd8(o + 0xe70u)) return;      /* set up already, or still the marks of its last use */
    if (rd32(o + 0x1b0u) != f->mode || rd8(o + 0xe28u) || rd16(o + 0xbcu) != 0xffffu) { f->odd++; b->no_more = 1u; return; }
    if (f->started && after(v, f->v0) % (f->v_step * f->step)) return;
    for (i = 0u; i < f->slots; i++) left += f->s[i].st == FREE;
    if (left < f->free_min) f->free_min = left;
    i = f->t_first ? (cs_now_ms() - f->t_first) / 1000u : 0u;
    if (i < LOG_SECONDS && (!f->low[i] || left < f->low[i])) f->low[i] = (uint8_t)(left < 255u ? left : 255u);
    if (!left) { f->full = 1u; return; }
    for (k = f->next; f->s[k].st != FREE; k = (k + 1u) % f->slots) { }
    struct slot *x = &f->s[k];
    wr16(o + 0xe2au, x->no);
    wr32(o + 0xe2cu, x->pa);
    wr32(o + 0xe30u, f->slot_len);
    wr8(o + 0xe34u, f->kind);
    __sync_synchronize();
    if (!is_ours(o, f, x) || cs_now_ms() - b->t0 > f->limit) { f->late++; b->no_more = 1u; return; }      /* without the mark the other fields mean nothing */
    x->st = WITH;
    x->seen = 0u;
    x->n = NONE;
    x->v = v;
    b->bad = 0u;
    b->slot = (uint16_t)k;
    f->next = (k + 1u) % f->slots;
    wr8(o + 0xe29u, 1u);
    __sync_synchronize();
    b->doubt = cs_now_ms() - b->t0 > f->limit;                        /* held up just before the mark: Sony may have set this frame up without it, and then an old picture lies in the slot */
    if (is_ours(o, f, x)) { if (!f->trial) { f->trial = 1u; f->trials++; } return; }
    wr8(o + 0xe29u, 0u);                                              /* Sony was still clearing: take it back at once */
    __sync_synchronize();
    f->wiped++;
    b->no_more = 1u;
    rest(f, b, cs_now_ms());
}

/* Sony notes the size of every picture in its frame, RAW wanted or not. With a mod like Open Gate the picture is taller, and Sony refuses a request with the
 * usual size. That is not harmless: half of this picture is then missing in the clip as well (found by the raw10 session). So no request before the size is known. */
static int size_fits(uint32_t o, const struct shape *m) { return rd32(o + 0x5e0u) == m->nw && rd32(o + 0x5e4u) == m->h; }

/* A request is gone, and this thread saw neither Sony's set-up nor its mark for a refusal: it was held up. That says nothing about the request, only the slot
 * has to rest. A trial is done again.
 * A refusal has a mark of its own: Sony writes 1 to +0xe70, and clears it when the frame object is prepared again. It costs about 5 frames of the clip (Sony starts
 * the sensor again), the hardware has got address 0 for the RAW picture by then, and after 12 of them close together Sony stops the camera (found by the raw10
 * session; t/raw4k/refusal_mark.py). So the first mark ends the film. */
static void not_seen(struct film *f)
{
    f->unseen++;
    f->row++;                                                         /* counts like Sony's own counter, which 21 good frames in a row clear: 6 end the film, should those marks have been missed */
    f->well = 0u;
    if (f->trial == 1u) f->trial = 0u;
}

/* One look at Sony's twelve frame objects, at every tick of Sony's kernel (10 ms). Only this thread changes slots. */
static void look(struct film *f)
{
    uint32_t now = cs_now_ms(), since = f->last_look, l = lock_at(), i, k;
    if (now - since > f->gap_max) f->gap_max = now - since;
    f->last_look = now;
    if (rd8(l + 0xau) == 2u) {                                        /* RAW pictures get finished. Sony names the last one that was SET UP, also if this thread has not noticed it yet */
        uint32_t pa = rd32(l + 0x10u), named = NONE;
        int steady = path_now() == f->path && mode_now() == f->mode;
        for (i = 0u; i < f->slots; i++) if (f->s[i].st == WITH && f->s[i].pa == pa) named = f->s[i].v;
        for (k = 0u; k < OBJECTS && named != NONE; k++) if (f->o[k].slot != NO && f->o[k].set) {
            const struct ob *b = &f->o[k];
            uint32_t d = after(named, f->s[b->slot].v);               /* a picture is finished 1.0 to 1.2 frames after its set-up (RAW Test on the camera) */
            if (d < 0x800000u && (d >= 2u * f->v_step || (now - b->seen) * 1000u >= f->period * 3u / 2u || (steady && (now - b->before) * 1000u >= f->period * 6u / 5u))) f->s[b->slot].seen = 1u;
        }
    }
    for (i = 0u; i < f->slots; i++) if (f->s[i].st == RESTING && now - f->s[i].since > 500u) f->s[i].st = FREE;
    for (i = 0u; i < OBJECTS; i++) {
        struct ob *b = &f->o[i];
        uint32_t o = ob_at(i), use = rd32(o) == IN_USE, w = use ? rd32(o + 0x16cu) : 0u;
        if (b->slot != NO && !b->set && !b->bad && rd8(o + 0xe70u) && count_of(o) == f->s[b->slot].v) { b->bad = 1u; f->refused++; }
        if (b->slot != NO && (!use || (b->set && (!w || count_of(o) != b->v)))) {
            if (!b->set && !b->bad) not_seen(f);
            end_of(f, b, now);
        }
        if (!use) { b->st = GONE; b->sized = 0u; continue; }
        if (w) {
            if (b->st == WAITS) { set_up(f, b, o, now); b->before = since; b->seen = now; }
            else if (b->st == RUNS && !b->sized && rd32(o + 0x1b0u) == f->mode) {      /* one look later: Sony writes the size a moment after +0x16c, and until then the old one stands there */
                b->sized = 1u;
                if (size_fits(o, f->m)) f->size_ok++; else f->size_off++;
            }
            b->st = RUNS;
            continue;
        }
        if (b->st == WAITS && b->slot != NO && (rd8(o + 0xe29u) != 1u || rd32(o + 0xe2cu) != f->s[b->slot].pa)) {
            if (b->bad) { }
            else if (count_of(o) != f->s[b->slot].v) not_seen(f);     /* it is the next frame already */
            else if (f->trial == 1u) f->trial = 0u;                   /* Sony was still preparing it, and wiped our request */
            rest(f, b, now);
            f->wiped++;
            if (now - b->t0 > 2u * f->limit) b->st = GONE;
        }
        if (b->st != WAITS) {                                         /* new since the last look */
            b->st = WAITS;
            b->set = 0u;
            b->no_more = 0u;
            b->t0 = since;
        }
        if (b->slot == NO && !b->no_more && f->asking && !f->full && !f->refused && !f->size_off) hand(f, b, o);
    }
}

/* The length of a frame in microseconds: the time between the first and the last set-up seen, by Sony's own count. */
static uint32_t frame_us(const struct film *f)
{
    uint32_t n = f->v_step ? after(f->v_last, f->v_watch) / f->v_step : 0u, ms = f->t_up - f->t_watch;
    return !n ? 0u : ms < 4000000u ? ms * 1000u / n : ms / n * 1000u;
}

static int with_sony(const struct film *f) { for (uint32_t i = 0u; i < OBJECTS; i++) if (f->o[i].slot != NO) return 1; return 0; }
static int rests(const struct film *f) { for (uint32_t i = 0u; i < f->slots; i++) if (f->s[i].st == RESTING) return 1; return 0; }

/* ---------------- the cards ---------------- */

static uint32_t room_on(uint32_t letter)                              /* free MB on a card; Sony answers from memory */
{
    uint32_t w[10] = { 0 };
    if (((int (*)(uint32_t, uint32_t *))(uintptr_t)rf_api[A_SPACE])(letter, w)) return 0u;
    return (uint32_t)(((uint64_t)w[2] * w[4] * w[3]) >> 20);          /* free clusters in blocks of the card that are free as a whole (the clip and our files take only those) x sectors in one x bytes in one */
}

/* Is Sony at work on this card? (Its lock is plain: whoever is running gets it.) */
static int at_work(uint32_t lock)
{
    if (((int (*)(uint32_t))(uintptr_t)rf_fs_api[FS_TRY])(lock)) return 1;
    ((void (*)(uint32_t))(uintptr_t)rf_fs_api[FS_UNLOCK])(lock);
    return 0;
}

/* After every call, along with a clip: Sony goes first. Its thread waits for the same lock and is woken by our last call, but on another processor:
 * without the pause we would often be back before it. If it was there, the card must then be left alone for 6 ms: opening and closing a clip are
 * dozens of small calls, one after the other, and each of them would wait for one of our long ones. */
static void turn(struct box *b)
{
    moment(300u);
    if (!at_work(b->lock)) return;
    b->turns++;
    for (uint32_t i = 0u, alone = 0u; i < 200u && alone < 20u; i++) {
        cs_sleep_ms(1);
        for (alone = 0u; alone < 20u && !at_work(b->lock); alone++) moment(300u);
    }
}

/* The end of a file: the text with its frames, then closed. */
static int file_end(struct box *b)
{
    int x, y;
    if (!b->h) return FINE;
    put_d(&b->t, "\nframe_bytes=", b->frame_bytes);
    put_s(&b->t, "\n");
    while (b->t.n < TAIL) b->t.b[b->t.n++] = ' ';
    b->since = cs_now_ms();
    x = ((write_t)(uintptr_t)rf_api[A_WRITE])(b->h, b->t.b, (int)TAIL);
    if (b->clip) turn(b);
    b->since = cs_now_ms();
    y = ((close_t)(uintptr_t)rf_api[A_CLOSE])(b->h);
    if (b->clip) turn(b);
    b->h = 0u;
    if (x == (int)TAIL && !y) { b->files++; return FINE; }
    b->bad += b->frames;
    return y ? y : x < 0 ? x : E_WRITE;
}

static int file_begin(struct box *b, uint32_t first)
{
    uint32_t h = 0u;
    int rc;
    for (uint32_t i = 17u; i >= 11u; i--, first /= 10u) b->name[i] = (char)('0' + first % 10u);
    b->since = cs_now_ms();
    rc = ((open_t)(uintptr_t)rf_api[A_OPEN])(b->name, &h, STREAM);
    if (b->clip) turn(b);
    if (rc) return rc;
    b->h = h;
    b->frames = 0u;
    b->t.b = b->tail;
    b->t.n = 0u;
    put_s(&b->t, "RAWFILM1\nframes=");
    return FINE;
}

/* Some frames in a row onto the card in one call, the way of Sony's Fsys_WriteDirectFile. */
static int save(struct box *b, struct job *j)
{
    uint32_t at = 0u, all = 0u;
    int rc, x;
    if (b->drop) return R_DROPPED;
    if (b->h && (b->frames + j->count > b->most || b->t.n > TAIL - 200u) && (rc = file_end(b)) != FINE) return rc;
    b->room = room_on(b->letter);
    if (b->room < b->keep + (j->bytes >> 20) + 1u) return R_NO_ROOM;
    if (!b->h && (rc = file_begin(b, j->first)) != FINE) return rc;
    for (uint32_t i = 0u; i < 200u; i++) {                            /* Sony has two such areas; a photo that is being saved may still have one */
        rc = ((int (*)(uint32_t, uint32_t, const uint32_t *, uint32_t, uint32_t *, uint32_t *))(uintptr_t)rf_api[A_SET_AREA])(j->bytes, 512u, j->list, j->count, &at, &all);
        if ((uint32_t)rc != AREAS_BUSY) break;
        cs_sleep_ms(10);
    }
    if (rc) return rc;
    if (all != j->bytes) rc = E_SIZE;
    if (!rc && b->drop) rc = R_DROPPED;
    if (!rc) {
        b->since = cs_now_ms();
        __sync_synchronize();
        x = ((write_t)(uintptr_t)rf_api[A_WRITE])(b->h, (const void *)(uintptr_t)at, (int)j->bytes);
        if (b->clip) turn(b);
        __sync_synchronize();
        if (x == (int)j->bytes) j->done = j->count;
        else {                                                        /* only a part = no more room; the whole frames in it count */
            b->room = 0u;
            rc = x < 0 && (uint32_t)x != CARD_FULL ? x : R_NO_ROOM;
            if (x > 0) j->done = (uint32_t)x / b->frame_bytes;
        }
    }
    ((void (*)(uint32_t))(uintptr_t)rf_api[A_CLEAR_AREA])(at);
    if (j->done) {
        put_d(&b->t, b->frames ? "," : "", j->first);
        if (j->done > 1u) put_d(&b->t, "-", j->first + j->done - 1u);
        b->frames += j->done;
    }
    return rc;
}

static void *rf_writer(void *arg)
{
    struct box *b = (struct box *)arg;
    for (uint32_t k = 0u; b->run; k ^= 1u) {
        struct job *j = &b->j[k];
        while (b->run && j->st != READY) cs_sleep_ms(1);
        if (j->st != READY) break;
        uint32_t t0 = cs_now_ms();
        b->since = j->at = t0;
        __sync_synchronize();
        b->busy = 1u;
        j->rc = save(b, j);
        j->ms = cs_now_ms() - t0;
        b->busy = 0u;
        if (j->rc) b->run = 0u;                                       /* this card is done; its other job goes back into the queue */
        __sync_synchronize();
        j->st = DONE;
        __sync_synchronize();
    }
    b->since = cs_now_ms();
    __sync_synchronize();
    b->busy = 1u;
    b->end = file_end(b);
    b->busy = 0u;
    __sync_synchronize();
    b->alive = 0u;
    return (void *)0;
}

/* Is there a card with room for more than what is in memory now? */
static int takes(const struct film *f)
{
    for (uint32_t i = 0u; i < 2u; i++) if (f->b[i].run && f->b[i].room >= f->b[i].keep + KEEP_RING) return 1;
    return 0;
}

/* Does a card hang? Then nobody may touch it, its memory or this film's tables any more. */
static int hangs(const struct film *f)
{
    for (uint32_t i = 0u; i < 2u; i++) if (f->b[i].busy) {
        uint32_t t = f->b[i].since;
        __sync_synchronize();
        if ((int32_t)(cs_now_ms() - t) > (int32_t)CARD_MS && f->b[i].busy) return 1;
    }
    return 0;
}

/* Collects what the cards have saved and gives them the next frames; last = no more will come, small groups too. 0 = all is done. */
static int cards(struct film *f, int last, int *err)
{
    int busy = 0;
    uint32_t quiet = f->b[1].turns < f->b[0].turns;                   /* the card where nobody else was met: it is asked first, so that the clip's card gets no more than it has to */
    for (uint32_t c = 0u; c < 2u; c++) {
        uint32_t w = c ^ quiet;
        struct box *b = &f->b[w];
        struct job *j;
        uint32_t i;
        for (i = 0u; i < 2u; i++) if ((j = &b->j[i])->st != EMPTY) while (j->freed < j->done) { f->s[j->slots[j->freed++]].st = FREE; b->kb += f->frame_bytes >> 10; }       /* on the card: the slot is free at once */
        while ((j = &b->j[b->got & 1u])->st == DONE) {
            if (j->freed < j->done) break;                            /* finished just now: the next look */
            b->ms_all += j->ms;
            if (b->got < LOG_JOBS) { f->took[w][b->got] = (uint16_t)(j->ms < 65535u ? j->ms : 65535u); f->when[w][b->got] = (uint16_t)((j->at - f->t_first) / 10u); }
            if (j->ms > b->ms_max) b->ms_max = j->ms;
            if (j->rc) {                                              /* what this card did not take is still in memory: for the other one */
                struct job *o = &b->j[~b->got & 1u];
                for (i = j->done; i < j->count; i++) queue(f, j->slots[i]);
                if (o->st == READY) { for (i = 0u; i < o->count; i++) queue(f, o->slots[i]); o->st = EMPTY; }
                if (j->rc != R_NO_ROOM && j->rc != R_DROPPED) { S->last_err = (uint32_t)j->rc; S->bad_slot = w + 1u; *err = E_WRITE; }
                cs_log(RF_LOG, "rf_card_stops", (uint32_t)j->rc);
            }
            j->st = EMPTY;
            b->got++;
        }
        while (b->run && (j = &b->j[b->put & 1u])->st == EMPTY && f->qn && (last || f->qn >= f->group)) {
            uint32_t n = 0u;
            while (n < f->group && n < f->qn && (!n || f->s[f->q[n]].n == f->s[f->q[n - 1u]].n + 1u)) {
                struct slot *x = &f->s[f->q[n]];
                x->st = SAVING;
                j->slots[n] = f->q[n];
                j->list[2u * n] = x->pa + f->offset;
                j->list[2u * n + 1u] = f->frame_bytes;
                n++;
            }
            for (i = 2u * n; i < 16u; i++) j->list[i] = 0u;
            j->first = f->s[f->q[0]].n;
            j->done = j->freed = 0u;
            for (i = n; i < f->qn; i++) f->q[i - n] = f->q[i];
            f->qn -= n;
            j->count = n;
            j->bytes = n * f->frame_bytes;
            __sync_synchronize();
            j->st = READY;
            __sync_synchronize();
            b->put++;
        }
        busy |= b->j[0].st != EMPTY || b->j[1].st != EMPTY;
    }
    return busy || (f->qn && (f->b[0].run || f->b[1].run));          /* frames that one card gave back wait for the other one */
}

/* ---------------- memory ---------------- */

/* Where the frames can lie. In movie mode Sony divides the RAW area for itself, in standby as well as while a clip records (its own lists, real
 * camera and virtual camera, notes/raw4k.md, 28 Dec). Two pieces of that division are free: 0x36e, 200 MB, and one photo slot of 48 MB. The second
 * places of 0x36f and 0x371 are free too, but nobody knows yet when Sony needs them: hands off. */
struct place { uint32_t unit, len, at; };
static const struct place PLACE[2] = { { 0x36eu, 0xc800000u, 0x99c00000u }, { 0x5056eu, 0x3000000u, 0x84000000u } };
#define DIVIDED_AT 0x96000000u       /* Sony's 0x36d lies here once the area is divided for movies; before that nothing must be asked for */

/* Sony's list: does anything lie between from and to? Line: handle type status alloc open rdv serial relation ADDRESS SIZE extent */
static uint32_t used_by_sony(const char *t, uint32_t n, uint32_t from, uint32_t to)
{
    uint32_t i = 0u, busy = 0u;
    while (i < n) {
        uint32_t w = 0u, v = 0u, in = 0u, adr = 0u;
        for (; i < n && t[i] != '\n'; i++) {
            char c = t[i];
            uint32_t d = c >= '0' && c <= '9' ? (uint32_t)(c - '0') : c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a' + 10) : 16u;
            if (d < 16u) { v = in ? v << 4 | d : d; in = 1u; }
            else if (in) { if (w == 8u) adr = v; if (w == 9u && adr < to && adr + v > from) busy = adr; w++; in = 0u; }
        }
        i++;
    }
    return busy;
}

static void give_back(struct film *f)
{
    for (uint32_t i = f->pieces; i--;) cs_log(RF_LOG, "rf_mem_back", (uint32_t)((int (*)(uint32_t))(uintptr_t)rf_api[A_FREE])(f->piece[i]));
    f->pieces = 0u;
}

/* Along with a clip the film runs as long as Sony says "a movie is being recorded": the path word stays 9 until the clip is finished on the card. */
static int goes_on(uint32_t path, uint32_t mode) { return S->on && path_now() == path && mode_now() == mode && (path != 9u || S->ui_rec); }
static int is_movie(void) { uint32_t p = path_now(); return p == 8u || p == 9u; }

/* Pieces from Sony's memory manager, cut into film slots. First a look into Sony's list: a place in use is not asked for, because the
 * manager would wait 10 s for it. */
static int reserve(struct film *f, uint32_t path, struct txt list)
{
    volatile struct rf_state *s = S;
    put_list(&list, LIST_MAX);
    int divided = used_by_sony(list.b, list.n, DIVIDED_AT, DIVIDED_AT + 0x1000u) != 0u;
    for (uint32_t k = 0u; k < 2u && divided && f->slots < ENOUGH && goes_on(path, f->mode); k++) {
        const struct place *p = &PLACE[k];
        uint32_t each = p->len / f->slot_len, h = 0u, ext[2] = { 0u, 0u };
        if (used_by_sony(list.b, list.n, p->at, p->at + p->len)) { cs_log(RF_LOG, "rf_mem_used", p->unit); continue; }
        int rc = ((int (*)(uint32_t, uint32_t, uint32_t *))(uintptr_t)rf_api[A_ALLOC])(p->unit, 0u, &h);
        if (rc || !h) { s->last_err = (uint32_t)rc; cs_log(RF_LOG, "rf_not_free", (uint32_t)rc); break; }
        rc = ((int (*)(uint32_t, uint32_t, uint32_t *))(uintptr_t)rf_api[A_EXTENT])(h, 0u, ext);
        if (rc || rd32(h + 0xcu) != p->unit || rd32(h + 0x14u) != 1u || ext[1] != p->len || ext[0] != p->at) {
            s->last_err = rc ? (uint32_t)rc : ext[0];
            cs_log(RF_LOG, "rf_mem_odd", ext[0]);
            ((int (*)(uint32_t))(uintptr_t)rf_api[A_FREE])(h);
            continue;
        }
        f->piece[f->pieces++] = h;
        for (uint32_t i = 0u; i < each && f->slots < MAX_SLOTS; i++) { struct slot *x = &f->s[f->slots++]; x->pa = ext[0] + i * f->slot_len; x->no = (uint16_t)rd16(h + 0x10u); x->st = FREE; }
    }
    cs_log(RF_LOG, "rf_mem", f->pieces << 16 | f->slots);
    f->group = JOB_BYTES / f->frame_bytes;
    if (f->group > f->slots / 7u) f->group = f->slots / 7u;
    f->group = f->group < 1u ? 1u : f->group > MAX_GROUP ? MAX_GROUP : f->group;
    return f->slots >= 8u;
}

/* ---------------- one film ---------------- */

/* INFO.TXT on each card, closed at once. At the end of the film it is written again from its start: the first text is the beginning of the last one. */
static int info(const struct film *f, const uint32_t card[2], const struct txt *t, int again)
{
    static const char I[] = "INFO.TXT";
    int e = FINE;
    for (uint32_t i = 0u; i < 2u; i++) if (card[i]) {
        char d[24];
        uint32_t h = 0u, k;
        int x = FINE, rc;
        for (k = 0u; k < 10u; k++) d[k] = f->b[i].name[k];
        for (k = 0u; k < sizeof I; k++) d[10u + k] = I[k];
        if (!again && is_there(d)) x = E_NAME;
        else if ((rc = ((open_t)(uintptr_t)rf_api[A_OPEN])(d, &h, 7 /* read, write, create; an old file is opened at its start */)) != 0) { x = E_OPEN; S->last_err = (uint32_t)rc; }
        else {
            rc = ((write_t)(uintptr_t)rf_api[A_WRITE])(h, t->b, (int)t->n);
            if (rc != (int)t->n) { x = E_WRITE; S->last_err = (uint32_t)rc; }
            rc = ((close_t)(uintptr_t)rf_api[A_CLOSE])(h);
            if (rc && !x) { x = E_CLOSE; S->last_err = (uint32_t)rc; }
        }
        if (x && !e) { e = x; S->bad_slot = i + 1u; }
    }
    return e;
}

/* Does the RAW film work in this video mode, as the camera is set now? 0 = yes, else the box says why not. Looks at the frames that are set up at the moment. */
static int not_here(uint32_t mode)
{
    const struct shape *m = (const struct shape *)0;
    uint32_t i, k, ok = 0u;
    for (i = 0u; i < sizeof SHAPE / sizeof SHAPE[0]; i++) if (SHAPE[i].mode == mode) m = &SHAPE[i];
    if (!m) { say(8000u, "RAW FILM: NOT IN THIS VIDEO MODE ", mode, 0, NONE); return 1; }
    for (k = 0u; k < 30u && !ok; k++) {
        for (i = 0u; i < OBJECTS; i++) {
            uint32_t o = ob_at(i), v = count_of(o), w, h;
            if (rd32(o) != IN_USE || !rd32(o + 0x16cu) || rd32(o + 0x1b0u) != mode) continue;
            moment(200u);                                             /* Sony writes the size a moment after +0x16c */
            w = rd32(o + 0x5e0u);
            h = rd32(o + 0x5e4u);
            __sync_synchronize();
            if (rd32(o) != IN_USE || !rd32(o + 0x16cu) || rd32(o + 0x1b0u) != mode || count_of(o) != v) continue;      /* the next frame already */
            if (w != m->nw || h != m->h) { cs_log(RF_LOG, "rf_size", w << 16 | (h & 0xffffu)); say(10000u, "RAW FILM: TURN OPEN GATE OFF ", w & 0xffffu, " X ", h & 0xffffu); return 1; }
            ok++;
        }
        if (!ok) cs_sleep_ms(1);
    }
    if (!ok) say(8000u, "RAW FILM: CAMERA BUSY", NONE, 0, NONE);
    return !ok;
}

/* path 9 = along with Sony's clip, until that ends; 8 = a test of ms in standby */
static void film(uint32_t mode, uint32_t path, uint32_t ms)
{
    volatile struct rf_state *s = S;
    static const uint8_t KIND[3] = { 1, 2, 4 }, QUARTERS[5] = { 8, 2, 4, 3, 2 };
    const struct shape *m = (const struct shape *)0;
    uint32_t card[2] = { letter_of(1), letter_of(2) }, no, i, t0, tid = 0u, lines, from, lb, sec = NONE, was;
    int e = FINE, x;
    cs_log(RF_LOG, "rf_film", mode << 16 | path);
    s->last_err = s->bad_slot = 0u;
    if (not_here(mode)) { cs_log(RF_LOG, "rf_not_here", mode); return; }
    for (i = 0u; i < sizeof SHAPE / sizeof SHAPE[0]; i++) if (SHAPE[i].mode == mode) m = &SHAPE[i];
    if (s->cfg[CFG_CARDS] == 1u) card[1] = 0u;
    if (s->cfg[CFG_CARDS] == 2u) card[0] = 0u;
    if (!card[0] && !card[1]) { say(10000u, "RAW FILM: NO MEMORY CARD", NONE, 0, NONE); return; }
    uint32_t keep = path == 9u ? KEEP_CLIP : KEEP_ALONE, room[2] = { 0u, 0u };
    uint32_t left_out = 0u;
    for (i = 0u; i < 2u; i++) if (card[i] && (room[i] = room_on(card[i])) < keep + KEEP_RING) { card[i] = 0u; left_out = i + 1u; }
    if (!card[0] && !card[1]) { cs_log(RF_LOG, "rf_no_room", room[0] << 16 | (room[1] & 0xffffu)); say(10000u, "RAW FILM: THE CARDS ARE FULL", NONE, 0, NONE); return; }
    was = rd8(lock_at());
    if (rd8(lock_at() + 8u) || rd8(lock_at() + 9u) || rd8(lock_at() + 0xau)) { cs_log(RF_LOG, "rf_busy", rd32(lock_at() + 8u)); say(8000u, "RAW FILM: CAMERA BUSY", NONE, 0, NONE); return; }
    long a = cs_sc6(CS_NR_MMAP2, 0, WORK_BYTES, 3, 0x22 /* private, anonymous */, -1, 0);
    if (!a || cs_is_err(a)) { say(10000u, "RAW FILM: TOO LITTLE MEMORY", NONE, 0, NONE); return; }
    struct film *f = (struct film *)(uintptr_t)a;
    char *text = (char *)(uintptr_t)a + (WORK_BYTES - TEXT_MAX);
    struct txt t = { text, 0u };
    f->mode = mode;
    f->m = m;
    f->path = path;
    f->kind = KIND[s->cfg[CFG_FORMAT] % 3u];
    f->step = s->cfg[CFG_FRAMES] == 1u ? 2u : 1u;
    f->free_min = NONE;
    lb = m->w / 4u * QUARTERS[f->kind];
    lines = s->cfg[CFG_PICTURE] == 0u ? m->h : (s->cfg[CFG_PICTURE] == 1u ? m->vw / 2u : m->vw * 5u / 12u) & ~1u;
    from = lines == m->h ? 0u : (m->top + (m->vh - lines) / 2u) & ~1u;
    f->slot_len = (lb * m->h + 0xfffu) & ~0xfffu;
    f->offset = f->kind == 2u ? from * lb & ~0xfffu : 0u;            /* the half-size formats are one chain from the picture's first line down: without the lines above, nothing below can be read */
    f->frame_bytes = (((from + lines) * lb + 0xfffu) & ~0xfffu) - f->offset;
    for (i = 0u; i < OBJECTS; i++) f->o[i].slot = NO;
    /* what is reserved now: if the camera stops, INFO.TXT still says it */
    put_list(&t, LIST_MAX);
    /* a folder with a number that is new on every card */
    for (no = s->next_no; !e && no < 10000u; no++) {
        for (i = 0u, x = 0; i < 2u && !x; i++) if (card[i]) {
            char *d = f->b[i].name;
            static const char P[] = "A:/RF0000/F0000000.RAW";
            for (uint32_t k = 0u; k < sizeof P; k++) d[k] = P[k];
            d[0] = (char)card[i];
            for (uint32_t k = 8u, v = no; k >= 5u; k--, v /= 10u) d[k] = (char)('0' + v % 10u);
            d[9] = 0;
            x = ((int (*)(const char *))(uintptr_t)rf_api[A_MKDIR])(d);
            d[9] = '/';
            if (x && (uint32_t)x != EXISTS) { s->bad_slot = i + 1u; s->last_err = (uint32_t)x; e = E_NAME; }       /* the card takes no folder: do not try the next number, that would fill the other card with empty ones */
        }
        if (!x) break;
    }
    if (!e && no >= 10000u) e = E_NAME;
    const int folders = !e;
    s->next_no = no + 1u;
    put_d(&t, "\nRAW Film 1\nfilm=", no);
    put_x(&t, " mode=", mode);
    put_d(&t, " path=", path);
    put_d(&t, "\nkind=", f->kind);
    put_d(&t, " width=", m->w);
    put_d(&t, " height=", m->h);
    put_d(&t, " line_bytes=", lb);
    put_d(&t, " offset=", f->offset);
    put_d(&t, " frame_bytes=", f->frame_bytes);
    put_d(&t, " joined=", m->joined);
    put_d(&t, " visible_width=", m->vw);
    put_d(&t, " visible_height=", m->vh);
    put_d(&t, " left=", m->left);
    put_d(&t, " top=", m->top);
    put_d(&t, "\nwanted from_line=", from);
    put_d(&t, " lines=", lines);
    put_d(&t, " every=", f->step);
    put_s(&t, " long_files=1");                                        /* a RAW file without its last block cannot be numbered from its name */
    put_s(&t, "\nsettings");
    for (i = 0u; i < 160u; i++) put_x(&t, " ", rd32(s->page[P_MODE] + 0x3c4u + 4u * i));
    put_s(&t, "\n");
    if (!e) e = info(f, card, &t, 0);
    uint32_t head = t.n;
    if (!e && !reserve(f, path, (struct txt){ text + (TEXT_MAX - LIST_MAX), 0u })) e = E_MEM;
    uint32_t old_prio = 0u, prio = 60u;
    long policy = cs_sc3(157 /* sched_getscheduler */, 0, 0, 0);
    cs_sc3(155 /* sched_getparam */, 0, (long)&old_prio, 0);
    if (policy != 2 || !old_prio || cs_sc3(156 /* sched_setscheduler */, 0, 2, (long)&prio)) { cs_log(RF_LOG, "rf_priority", (uint32_t)policy << 16 | old_prio); old_prio = 0u; }
    for (i = 0u; i < 2u && !e; i++) if (card[i]) {
        struct box *b = &f->b[i];
        char dev[10] = { '/', 'd', 'e', 'v', '/', 'm', 'm', 'c', (char)(i ? 'a' : 'b'), 0 };
        b->lock = ((uint32_t (*)(const char *))(uintptr_t)rf_fs_api[FS_LOCK_ID])(dev);
        b->clip = path == 9u && b->lock < 8u;                         /* an error code instead of a number: no turns */
        b->letter = card[i];
        b->keep = keep;
        b->room = room[i];
        b->frame_bytes = f->frame_bytes;
        b->most = (FILE_MAX - TAIL) / f->frame_bytes;
        b->run = b->alive = 1u;
        __sync_synchronize();
        if (((int (*)(uint32_t *, void *, void *(*)(void *), void *))(uintptr_t)rf_api[A_PTHREAD_CREATE])(&tid, (void *)0, rf_writer, b)) { b->run = b->alive = 0u; e = E_THREAD; }
        else ((int (*)(uint32_t))(uintptr_t)rf_api[A_PTHREAD_DETACH])(tid);
    }
    /* watch nine frames in a row without asking for anything: how long is one, and how does Sony count them? */
    f->last_look = t0 = cs_now_ms();
    while (!e && !f->size_off && (f->passed < 9u || f->size_ok < 3u || cs_now_ms() - t0 < 300u) && cs_now_ms() - t0 < 3000u && goes_on(path, mode)) { look(f); cs_sleep_ms(1); }
    f->period = frame_us(f);
    if (!e && f->size_off) e = E_SIZE;
    if (!e && (f->passed < 9u || f->size_ok < 3u || f->v_step > 8u || f->period < 7000u || f->period > 120000u)) e = E_BUSY;
    f->gap_max = 0u;
    f->asking = !e;
    t0 = cs_now_ms();
    while (!e && goes_on(path, mode) && !f->full && (path == 9u || cs_now_ms() - t0 < ms)) {
        i = frame_us(f) / 1000u;
        f->limit = i * 7u / 10u < i - 5u ? i * 7u / 10u : i - 5u;     /* the set-up comes one frame after the preparation: stay well away from it */
        look(f);
        if (f->refused) e = E_MODE;                                   /* not one request more, what is filmed until now is saved */
        else if (f->size_off) e = E_SIZE;
        else if (f->trials > 5u || f->row > 5u) e = E_BUSY;
        cards(f, 0, &e);
        i = (cs_now_ms() - t0) / 1000u;
        if (i != sec) { sec = i; say(3000u, "RAW FILM: ", i, " S, LOST ", lost(f)); }
        if (i > 1u && (!f->good || lost(f) > f->good)) e = E_BUSY;    /* this does not work here: stop */
        if (!e && !takes(f)) e = E_ROOM;
        if (hangs(f)) s->stuck = 2u;
        if (s->stuck) break;
        nap(1u);
    }
    /* no more requests; the frames that have a slot need three more */
    f->asking = 0u;
    t.n = head;
    put_s(&t, "\nat the end\n");
    put_list(&t, TEXT_MAX - TEXT_END);
    put_s(&t, "\n");
    for (t0 = cs_now_ms(); with_sony(f) && cs_now_ms() - t0 < DONE_MS;) { look(f); if (!s->stuck) cards(f, 0, &e); cs_sleep_ms(1); }
    if (f->refused) e = E_MODE;
    if (with_sony(f)) { if (!s->stuck) s->stuck = 1u; if (!e) e = E_NOT_DONE; }
    else if (f->trials) {                                             /* as Sony's own stop does */
        uint32_t l = lock_at();
        wr8(l + 8u, 0u);
        wr8(l + 9u, 0u);
        wr8(l, was);
        __sync_synchronize();
        wr8(l + 0xau, 0u);
    }
    if (f->good) say(60000u, "RAW FILM: SAVING", NONE, 0, NONE);
    uint32_t away = 0u;
    while (s->stuck != 2u && cards(f, 1, &e)) {
        away = is_movie() ? 0u : away + 1u;
        if (away > 4u && !f->b[0].drop) {                             /* the dial was turned: Sony's photo mode waits for this memory. What is not on a card yet is lost. */
            f->b[0].drop = f->b[1].drop = 1u;
            if (!e) e = E_DIAL;
        }
        if (f->b[0].drop) { f->good -= f->qn; for (i = 0u; i < f->qn; i++) f->s[f->q[i]].st = FREE; f->qn = 0u; }
        if (hangs(f)) s->stuck = 2u;
        nap(2u);
    }
    for (i = 0u; i < 2u; i++) f->b[i].run = 0u;                       /* now each card's thread finishes its file */
    while (s->stuck != 2u && (f->b[0].alive || f->b[1].alive)) { if (hangs(f)) s->stuck = 2u; nap(2u); }
    if (s->stuck == 2u) {                                             /* a thread sits in a call of Sony's for this card and still uses the frames and these tables: leave everything */
        cs_log(RF_LOG, "rf_card_hangs", f->b[0].busy << 1 | f->b[1].busy);
        if (old_prio) cs_sc3(156, 0, 2, (long)&old_prio);
        say(1000u, "RAW FILM: CARD STOPPED - BATTERY OUT", NONE, 0, NONE);
        return;
    }
    f->good -= f->qn;                                                 /* no card is left that could take them */
    f->qn = 0u;
    for (t0 = cs_now_ms(); !s->stuck && rests(f) && cs_now_ms() - t0 < 1000u;) { look(f); cs_sleep_ms(1); }       /* a request that was taken back: the hardware may still have got it */
    if (s->stuck) { cs_log(RF_LOG, "rf_kept_reserved", f->pieces); say(1000u, "RAW FILM: STOP - TAKE THE BATTERY OUT", NONE, 0, NONE); }
    else give_back(f);
    for (i = 0u; i < 2u; i++) if (f->b[i].bad) {                      /* a file without its end: nobody knows which frames are in it */
        f->good -= f->b[i].bad;
        s->last_err = (uint32_t)f->b[i].end;
        s->bad_slot = i + 1u;
        if (!e) e = E_CLOSE;
    }
    if (!e && f->full) e = E_FULL;
    for (t0 = cs_now_ms(); path == 9u && path_now() == 9u && !s->ui_rec && cs_now_ms() - t0 < CLIP_MS;) nap(5u);      /* Sony still finishes its clip: no other file now */
    put_d(&t, "result=", (uint32_t)e);
    put_x(&t, " error=", s->last_err);
    put_d(&t, " frames=", f->good);
    put_d(&t, " lost=", lost(f));
    put_d(&t, " period_us=", frame_us(f));
    put_d(&t, " film_ms=", f->t_last - f->t_first);
    put_d(&t, "\nsony first_count=", f->v0);
    put_d(&t, " count_step=", f->v_step);
    put_d(&t, "\nring slots=", f->slots);
    put_d(&t, " free_min=", f->free_min == NONE ? f->slots : f->free_min);
    put_d(&t, " full=", f->full);
    put_d(&t, " look_ms_max=", f->gap_max);
    put_d(&t, " late=", f->late);
    put_d(&t, " wiped=", f->wiped);
    put_d(&t, " odd=", f->odd);
    put_d(&t, " trials=", f->trials);
    put_d(&t, " refused=", f->refused);
    put_d(&t, " unseen=", f->unseen);
    put_d(&t, " size_ok=", f->size_ok);
    put_d(&t, " size_off=", f->size_off);
    for (i = 0u; i < 2u; i++) if (card[i]) {
        put_d(&t, "\ncard slot=", i + 1u);
        put_d(&t, " files=", f->b[i].files);
        put_d(&t, " kbytes=", f->b[i].kb);
        put_d(&t, " ms=", f->b[i].ms_all);
        put_d(&t, " ms_max=", f->b[i].ms_max);
        put_d(&t, " clip_first=", f->b[i].turns);
        put_d(&t, " free_mb=", f->b[i].room);
        put_s(&t, "\njobs ms@10ms=");
        for (uint32_t k = 0u; k < f->b[i].got && k < LOG_JOBS; k++) { put_d(&t, k ? "," : "", f->took[i][k]); put_d(&t, "@", f->when[i][k]); }
    }
    put_s(&t, "\nfree slots, fewest in each second=");
    for (i = 0u; i < LOG_SECONDS && f->low[i]; i++) put_d(&t, i ? "," : "", f->low[i]);
    put_s(&t, "\nend\n");
    if (old_prio) cs_sc3(156, 0, 2, (long)&old_prio);
    x = folders ? info(f, card, &t, 1) : FINE;
    if (!e) e = x;
    cs_log(RF_LOG, "rf_end", (uint32_t)e << 24 | (lost(f) > 255u ? 255u : lost(f)) << 16 | f->good);
    if (s->last_err) cs_log(RF_LOG, "rf_error", s->last_err);
    if (e == E_MODE && !s->stuck) { s->stuck = 3u; say(1000u, "RAW FILM: STOPPED, ", f->good, " SAVED - BATTERY OUT", NONE); }
    else if (s->stuck) { }                                            /* the box says so already, and for good */
    else if (e == E_FULL && left_out) say(15000u, left_out == 1u ? "RAW FILM: SLOT 1 FULL, " : "RAW FILM: SLOT 2 FULL, ", f->good, " FRAMES SAVED", NONE);      /* one card alone was too slow */
    else if (e == E_FULL) say(15000u, "RAW FILM: CARDS TOO SLOW, ", f->good, " FRAMES SAVED", NONE);
    else if (e == E_ROOM) say(15000u, "RAW FILM: CARD FULL, ", f->good, " FRAMES SAVED", NONE);
    else if (e == E_DIAL) say(15000u, "RAW FILM: DIAL TURNED, ", f->good, " FRAMES SAVED", NONE);
    else if (e == E_SIZE) say(15000u, "RAW FILM: TURN OPEN GATE OFF, ", f->good, " SAVED", NONE);
    else if (e == E_NAME || e == E_OPEN || e == E_WRITE || e == E_CLOSE) say(15000u, "RAW FILM: ", f->good, " FRAMES, CARD ERROR SLOT ", s->bad_slot);
    else if (e == E_MEM) say(15000u, "RAW FILM: NO FREE MEMORY", NONE, 0, NONE);
    else if (e) say(15000u, "RAW FILM: ", f->good, " FRAMES - ERROR ", (uint32_t)e);
    else say(10000u, "RAW FILM: ", f->good, " FRAMES SAVED, LOST ", lost(f));
    cs_sc3(CS_NR_MUNMAP, a, WORK_BYTES, 0);
}

/* ---------------- the thread ---------------- */

static void *rf_worker(void *arg)
{
    volatile struct rf_state *s = S;
    static const uint8_t SECONDS[5] = { 2, 5, 10, 20, 60 };
    uint32_t since = cs_now_ms(), last = 0u, done = 0u, told = 0u, start, ready = 0u, ready_since = 0u;
    (void)arg;
    cs_log(RF_LOG, "rf_thread", path_now());
    while (s->on) {
        start = s->cfg[CFG_START];
        uint32_t path = path_now(), rec = path == 9u && s->ui_rec, now = cs_now_ms(), over = start == 1u && over_now(), key = over << 17 | rec << 16 | path << 8 | (mode_now() & 0xffu);
        if (key != last) { last = key; since = now; }                 /* the video mode has to stand still for a moment; a test film also waits for the end of the menu */
        if (path == 8u) { if (!ready_since) ready_since = now | 1u; ready = (int32_t)(now - ready_since) >= 300; }
        else { ready_since = 0u; if (path != 9u) ready = 0u; }        /* ready = the camera stood in movie mode before the red button; in a photo mode the button works too, but Sony divides the memory differently there */
        if (!rec && start == 0u) done = 0u;
        if (!s->stuck && !done && start == 0u && rec && !ready) { done = 1u; say(8000u, "RAW FILM: TURN THE DIAL TO MOVIE", NONE, 0, NONE); }
        if (!s->stuck && !done && start == 0u && rec && now - since >= 300u) { done = 1u; film(mode_now(), 9u, 0u); }
        else if (!s->stuck && !done && start == 1u && path == 8u && !over && now - since >= STILL_MS) { done = 1u; film(mode_now(), 8u, SECONDS[s->cfg[CFG_LENGTH] % 5u] * 1000u); }
        else if (!s->stuck && !done && told != start + 1u && path == 8u && now - since >= 500u) {
            told = start + 1u;
            if (!not_here(mode_now())) say(6000u, start == 0u ? "RAW FILM: READY FOR THE RED BUTTON" : "RAW FILM: STARTS 3 S AFTER THE MENU", NONE, 0, NONE);
        }
        nap(20u);
    }
    if (!s->stuck) s->show_until = 0u;                                /* "battery out" stays on the screen after an OFF, too */
    cs_log(RF_LOG, "rf_thread_end", s->next_no);
    __sync_synchronize();
    s->worker = 0u;
    return (void *)0;
}

/* ---------------- the box (Sony's UI thread, inside GraphicsEngine::postRender) ---------------- */

typedef struct { uint8_t r, g, b, a; } gpu_color_t;
typedef struct { int16_t x, y, w, h; } gpu_rect_t;
#define CANVAS_IN_SCENE 0x404u

static void gpu_rect(void *canvas, int x, int y, int w, int h, const gpu_color_t *c)
{
    gpu_rect_t r = { (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
    ((void (*)(void *, const gpu_color_t *, const gpu_rect_t *))(uintptr_t)rf_api[A_FILLRECT])(canvas, c, &r);
}

__attribute__((used, visibility("hidden"))) void rf_draw(void)
{
    volatile struct rf_state *s = S;
    if (s->magic != RF_MAGIC || (!s->on && !s->worker && !s->stuck)) return;
    s->ui_rec = ((uint32_t (*)(uint32_t, uint32_t))(uintptr_t)rf_vu_api[0])(0u, 0u) ? 1u : 0u;
    if (!s->show_until || (s->text_ver & 1u) || !s->text[0]) return;
    void *canvas = ((void *(*)(void))(uintptr_t)rf_api[A_CANVAS])();
    if (!canvas) return;
    int in_scene = *((const volatile uint8_t *)canvas + CANVAS_IN_SCENE) & 1;
    ((void (*)(int, int, int, int))(uintptr_t)rf_api[A_SCISSOR])(0, 0, 640, 480);
    if (!in_scene) ((void (*)(const void *))(uintptr_t)rf_api[A_BEGIN])((const void *)0);
    static const gpu_color_t bg = { 0x10, 0x10, 0x14, 0xff }, fg = { 0xff, 0xff, 0xff, 0xff }, edge = { 0xff, 0x8c, 0x1a, 0xff };
    int n = 0;
    while (n < 43 && s->text[n]) n++;
    int w = n * 12 + 16, x = (640 - w) / 2, y = 80;
    gpu_rect(canvas, x, y, w, 26, &bg);
    gpu_rect(canvas, x, y, 4, 26, &edge);
    for (int i = 0; i < n; i++) {
        const uint8_t *g = cd_glyph(s->text[i]);
        for (int cx = 0; cx < 5; cx++)
            for (int ry = 0; ry < 7;) {
                if (!((g[cx] >> ry) & 1u)) { ry++; continue; }
                int a = ry;
                while (ry < 7 && ((g[cx] >> ry) & 1u)) ry++;
                gpu_rect(canvas, x + 10 + i * 12 + cx * 2, y + 6 + a * 2, 2, (ry - a) * 2, &fg);
            }
    }
    if (!in_scene) ((void (*)(void))(uintptr_t)rf_api[A_END])();
}

/* ---------------- ON / OFF (called by the loader on Sony's UI thread) ---------------- */

static const uint8_t FP_POSTRENDER[16] = { 0x90, 0xf8, 0x31, 0x32, 0xb0, 0xb5, 0x05, 0x46, 0x00, 0xaf, 0x9b, 0xb1, 0xd0, 0xf8, 0x2c, 0x32 };
static const uint8_t FP_PAINT_ASK[18]  = { 0x04, 0x4b, 0x80, 0xb5, 0x7b, 0x44, 0x00, 0xaf, 0x18, 0x78, 0x00, 0x38, 0x18, 0xbf, 0x01, 0x20, 0x80, 0xbd };
static const uint8_t FP_PAINT_DONE[18] = { 0x04, 0x4b, 0x80, 0xb5, 0x7b, 0x44, 0x00, 0xaf, 0x1a, 0x78, 0x0a, 0xb1, 0x01, 0x3a, 0x1a, 0x70, 0x80, 0xbd };
static const uint8_t FP_ISREC[16]      = { 0x80, 0xb5, 0x16, 0x22, 0x00, 0xaf, 0x03, 0x23, 0xbd, 0xe8, 0x80, 0x40, 0x71, 0xf6, 0x0d, 0xbb };
#include "raw_film_stubs.h"            /* made by the build script: FP_STUB the jump table entries of the twelve library functions, FP_FS the card's lock, the core's FP_* */

static int same(uint32_t fn, const uint8_t *want, int n)
{
    const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)(fn & ~1u);
    for (int i = 0; i < n; i++) if (p[i] != want[i]) return 0;
    return 1;
}

static int known(void)
{
    if (!same(rf_api[A_POSTRENDER], FP_POSTRENDER, 16) || !same(rf_api[A_PAINT_ASK], FP_PAINT_ASK, 18) ||
        !same(rf_api[A_PAINT_DONE], FP_PAINT_DONE, 18) || !same(rf_vu_api[0], FP_ISREC, 16)) return 0;
    for (int i = 0; i < A_N - A_OPEN; i++) if (!same(rf_api[A_OPEN + i], FP_STUB[i], 12)) return 0;
    return same(rf_fs_api[FS_TRY], FP_FS[0], 16) && same(rf_fs_api[FS_UNLOCK], FP_FS[1], 16) && same(rf_fs_api[FS_LOCK_ID], FP_FS[2], 14);
}

static void unmap_all(void)
{
    volatile struct rf_state *s = S;
    for (int i = 0; i < P_N; i++) { uint32_t a = s->page[i]; s->page[i] = 0u; if (a) cs_sc3(CS_NR_MUNMAP, (long)a, 0x1000, 0); }
    if (s->pool) cs_sc3(CS_NR_MUNMAP, (long)s->pool, POOL_BYTES, 0);
    s->pool = 0u;
}

static void refuse(uint32_t rec, const char *tag, uint32_t v)
{
    volatile struct rf_state *s = S;
    s->on = 0u;
    s->magic = 0u;
    if (s->gfxeng) lab_hub_unregister((uint8_t *)(uintptr_t)s->gfxeng, LAB_SLOT_RAW);
    s->gfxeng = 0u;
    unmap_all();
    cs_log(RF_LOG, tag, v);
    mod_show_err(rec, RF_NAME, (uint32_t)(uintptr_t)&refuse & ~1u);
}

/* The loader clears this mod's data before every ON, so nothing of an earlier ON is known here: rf_off() must not let go while the thread runs. */
__attribute__((used)) void rf_on(int on, uint32_t rec)
{
    volatile struct rf_state *s = S;
    uint32_t tid = 0u;
    (void)on;
    if (!known()) { refuse(rec, "rf_refused", rf_api[A_POSTRENDER]); return; }
    for (int i = 0; i < P_N; i++) {
        s->page[i] = map_page(PAGE[i], i == P_LOCK, 0x1000);
        if (!s->page[i]) { refuse(rec, "rf_nomap", PAGE[i]); return; }
    }
    if (!same(s->page[P_PREPARE] + 0x5d8u, FP_PREPARE, 32) || !same(s->page[P_LOOKS] + 0xa30u, FP_LOOK1, 32) || !same(s->page[P_LOOKS] + 0xb40u, FP_LOOK2, 32) ||
        !same(s->page[P_CODE2] + 0xe20u, FP_DONE, 32)) { refuse(rec, "rf_other_core", rd32(s->page[P_PREPARE] + 0x5d8u)); return; }
    s->pool = map_page(POOL_PAGE, 1, POOL_BYTES);
    if (!s->pool) { refuse(rec, "rf_nomap", POOL_PAGE); return; }
    s->ui_rec = 0u;
    s->over = rd32(rf_vu_api[1]);
    if (s->over < 0x10000u || (s->over & 3u) || msh_msync(s->over & ~0xfffu, (s->over & 0xfffu) + 0x24u)) { cs_log(RF_LOG, "rf_no_view_word", s->over); s->over = 0u; }
    s->show_until = 0u;
    if (!s->next_no) s->next_no = 1u;
    s->on = 1u;
    s->worker = 1u;
    __sync_synchronize();
    s->magic = RF_MAGIC;
    __sync_synchronize();
    uint8_t *ge = ((uint8_t *(*)(void))(uintptr_t)rf_api[A_GE_INST])();
    if (!ge || !lab_hub_register(ge, LAB_SLOT_RAW, (uint32_t)(uintptr_t)&rf_draw)) { s->worker = 0u; refuse(rec, "rf_nohub", (uint32_t)(uintptr_t)ge); return; }
    s->gfxeng = (uint32_t)(uintptr_t)ge;
    int rc = ((int (*)(uint32_t *, void *, void *(*)(void *), void *))(uintptr_t)rf_api[A_PTHREAD_CREATE])(&tid, (void *)0, rf_worker, (void *)0);
    if (rc) { s->worker = 0u; refuse(rec, "rf_nothread", (uint32_t)rc); return; }
    ((int (*)(uint32_t))(uintptr_t)rf_api[A_PTHREAD_DETACH])(tid);
    cs_log(RF_LOG, "rf_on", s->cfg[CFG_START] | (uint32_t)s->cfg[CFG_PICTURE] << 4 | (uint32_t)s->cfg[CFG_FORMAT] << 8 | (uint32_t)s->cfg[CFG_CARDS] << 12 | (uint32_t)s->cfg[CFG_FRAMES] << 16);
}

/* The thread must be gone before the loader may take the mod for switched off: a second ON would clear the data under it. While a film is being saved
 * the page says so instead, everything stays as it is, and the next press is an OFF again. */
__attribute__((used)) void rf_off(int on, uint32_t rec)
{
    volatile struct rf_state *s = S;
    const uint32_t here = (uint32_t)(uintptr_t)&rf_off & ~1u;
    int i;
    (void)on;
    mod_off_again(rec, RF_NAME, here);
    if (s->magic != RF_MAGIC) return;
    if (s->stuck) { cs_log(RF_LOG, "rf_off_battery", s->stuck); mod_off_kept(rec, RF_NAME, "RAW Film: BATTERY OUT FIRST", here); return; }
    s->on = 0u;
    __sync_synchronize();
    for (i = 0; i < 300 && s->worker && !s->stuck; i++) cs_sleep_ms(10);
    if (s->worker || s->stuck) {
        cs_log(RF_LOG, "rf_off_busy", s->next_no);
        if (mod_off_kept(rec, RF_NAME, s->stuck ? "RAW Film: BATTERY OUT FIRST" : "RAW Film: SAVING, OFF AGAIN", here)) return;
        for (i = 0; i < 2200 && s->worker && !s->stuck; i++) cs_sleep_ms(10);      /* another loader, which cannot be told: wait for the end here */
        if (s->worker || s->stuck) return;
    }
    if (s->gfxeng) lab_hub_unregister((uint8_t *)(uintptr_t)s->gfxeng, LAB_SLOT_RAW);
    s->gfxeng = 0u;
    volatile uint8_t *n = (volatile uint8_t *)(uintptr_t)rf_api[A_PAINT_N];
    if (*n < 2u) *n = 2u;                                             /* wipe the box off the screen */
    s->magic = 0u;
    unmap_all();
    cs_log(RF_LOG, "rf_off", s->next_no);
    cs_sleep_ms(20);
}
