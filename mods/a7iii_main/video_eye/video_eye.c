/* SPDX-License-Identifier: GPL-3.0-only */
/* video_eye.c -> VideoEye.mod ("Video Eye AF"). Sony A7 III (ILCE-7M3), firmware 4.04, SMOD v2, 0 hooks, RAM only.
 * GPL-3.0-only: built on lab_kit.h.
 *
 * In video Sony aims at the middle between both eyes, with an area half as wide and 70 % as high as the face. This mod makes it ONE
 * eye, stays on it, and shows a box there.
 *
 *   the thread here   reads the face record that Sony's focus code itself reads, picks the eye, keeps it, and writes the wish into a word
 *                     of our own behind our code
 *   eye_core.S        reads that word in the camera core, puts the focus area onto that eye and writes a mark into a second word
 *   the box           is drawn only while those marks come in: it stands for "the focus was really sent there", not for "an eye was seen"
 *
 * WHAT IS WRITTEN (physical addresses, av-cam 4.04)
 *   0x035c6500  our code. The core's header has 0x800 bytes there for the addresses of the system's functions (0x60d8..0x68d8). Sony's
 *               driver (liro) fills, saves and restores the first 0x344 of them, up to 0x641c; nothing writes the rest, it is 0
 *   0x0384354c  one instruction of the movie focus builder -> jump to our code. One aligned word: old or new, never half
 *   0x035c65c0  our two words: the wish and the mark
 * NOTHING ELSE. Sony's tables are only read: the core saves many of them when it shuts down (0x63926424), the focus tuning table too, and a
 * change there could outlive the battery. The first build of 28 Dec 2026 kept the wish in that table (0x0461acf7).
 * ORDER. ON: code, clean the caches, read it back, wait, then the jump. OFF: the wish, wait, the jump back. Our code stays where it is
 * after OFF: nothing jumps to it, but the core may still hold the old jump for a moment, and that must not lead into nothing.
 *
 * Log: /tmp_bt/mods/video_eye.log
 */
#define KIT_NAME    "Video Eye AF"
#define KIT_TAG     "EYE"
#define KIT_LOG     "/tmp_bt/mods/video_eye.log"
#define KIT_PLACE   7u                 /* the overlay word kept for Turn Panorama, which was never built */
#define KIT_STEP_MS 20
#define KIT_OWN_PAINT 1

enum { CFG_EYE, CFG_AREA, CFG_BOX };
enum { EYE_NEAR, EYE_LEFT, EYE_RIGHT };
enum { CORE_STOCK, CORE_OURS, CORE_BAD };

struct my {
    unsigned head, code, tune, face, lock;         /* views of the core's memory; only the first two are written */
    unsigned core, checked;
    unsigned pick, since, seen;                    /* 0 none, 1 eye A, 2 eye B; since when another one would be better; when the picked one was last valid */
    int      cx, cy;                               /* the face's middle, in the record's units */
    unsigned face_ms;
    unsigned used_ms, used, eyes_ms, told, worked; /* the core's marks */
    unsigned box, bx, by, bw, bh, green;           /* on the screen, 640 x 480 */
    unsigned drawn_ms, changes, top, tall, shape_ms;
};
#include "../cinema_common/lab_kit.h"
#include "build/eye_core.h"            /* EYE_CORE[], JUMP_OLD, JUMP_NEW, written by build_video_eye.py */

#define PA_HEAD   0x035c6000u
#define CAVE      0x500u               /* must be what build_video_eye.py says */
#define PA_CODE   0x03843000u
#define HOOK      0x54cu
#define PA_TUNE   0x0461a000u
#define T_WIDTH   0xcf7u               /* table 0x6461ac26 + 0xd1, 0x40 in the camera. Only read, for the log */
#define WISH      (CAVE + 0xc0u)       /* must be what eye_core.S says */
#define MARK      (CAVE + 0xc4u)
#define PA_FACE   0x04217000u
#define FACE      0x9dcu               /* two records of 0x6c bytes from +4, the current one's number at +0xdc */
#define PA_LOCK   0x041dd000u
#define LOCK      0x304u               /* Sony's MovieAfLockState; 2 = in focus (from Sony's tables, never seen on a camera) */
#define SMALL     8u
_Static_assert(sizeof(EYE_CORE) <= 0xc0u, "our code");

/* Sony's code around the jump, and the two words of its address table that say where the two tables are */
static const uint32_t AROUND[][2] = {
    { 0x524u, 0xa003u }, { 0x54au, 0x4603u }, { 0x550u, 0xf89au }, { 0x552u, 0xa0d2u }, { 0x568u, 0xfb0bu },
    { 0x656u, 0x4638u }, { 0x658u, 0x4651u }, { 0x65eu, 0x4638u }, { 0x660u, 0x4659u }, { 0x668u, 0xa922u } };
#define PA_GOT1   0x04759000u          /* +0x028: the tuning table */
#define PA_GOT2   0x04757000u          /* +0x574: the face records */

static uint32_t view_rw(uint32_t pa, uint32_t bytes)                   /* cached, like the core's own */
{
    int fd = (int)cs_sc3(CS_NR_OPEN, (long)"/dev/mem", CS_O_RDONLY_CLOEXEC | 2, 0);
    if (fd < 0) return 0u;
    long m = cs_sc6(CS_NR_MMAP2, 0, (long)bytes, 3, 1, fd, (long)(pa >> 12));
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
    return cs_is_err(m) ? 0u : (uint32_t)m;
}

/* ---------------- the camera core ---------------- */
#define CORE_WORDS (sizeof(EYE_CORE) / 4u)
static int cave_is(int ours)
{
    for (uint32_t i = 0u; i < (ours ? CORE_WORDS : 64u); i++) if (rd32(M->head + CAVE + 4u * i) != (ours ? EYE_CORE[i] : 0u)) return 0;
    return 1;
}

/* What we wrote must reach the memory that the core fetches its instructions from. Twice over: Sony's kernel cleans the range, on every
 * processor; then 4 MB are read, which pushes everything else out of the caches. */
static void push_out(uint32_t at, uint32_t bytes)
{
    uint32_t old = 0u, m;
    __sync_synchronize();
    cs_sc3(242, 0, 4, (long)&old);                                     /* sched_getaffinity */
    for (uint32_t cpu = 0u; cpu < 4u; cpu++) {
        uint32_t mask = 1u << cpu;
        if (cs_sc3(241, 0, 4, (long)&mask) == 0) pr_cacheflush(at, at + bytes);
    }
    if (old) cs_sc3(241, 0, 4, (long)&old);
    pr_cacheflush(at, at + bytes);
    m = view_mem(PA_HEAD + 0x1000u, 0x400000u);
    for (uint32_t i = 0u; m && i < 0x400000u; i += 32u) (void)rd32(m + i);
    unview(&m, 0x400000u);
}

static uint32_t core_now(void)
{
    uint32_t j = rd32(M->code + HOOK);
    if (j == JUMP_NEW) return cave_is(1) ? CORE_OURS : CORE_BAD;
    return j == JUMP_OLD && (cave_is(0) || cave_is(1)) ? CORE_STOCK : CORE_BAD;
}

static int jump(uint32_t from, uint32_t to)
{
    if (!__sync_bool_compare_and_swap((volatile uint32_t *)(uintptr_t)(M->code + HOOK), from, to)) return 0;
    push_out(M->code + HOOK, 4u);
    return rd32(M->code + HOOK) == to;
}

static void core_on(void)
{
    volatile struct my *m = M;
    if (!cave_is(1)) {
        for (uint32_t i = 0u; i < CORE_WORDS; i++) wr32(m->head + CAVE + 4u * i, EYE_CORE[i]);
        push_out(m->head + CAVE, sizeof(EYE_CORE));
    }
    wr32(m->head + WISH, 0u);
    wr32(m->head + MARK, 0u);
    cs_sleep_ms(60);
    if (!cave_is(1) || !jump(JUMP_OLD, JUMP_NEW)) { m->core = CORE_BAD; cs_log(KIT_LOG, "ve_core_refused", rd32(m->code + HOOK)); return; }
    m->core = CORE_OURS;
    m->used = m->told = m->eyes_ms = 0u;
    cs_log(KIT_LOG, "ve_core_on", rd32(m->code + HOOK));
}

/* Our words are ours only while our code stands in front of them. */
static void wish_put(uint32_t v)
{
    if (rd32(M->head + WISH) == v || !cave_is(1)) return;
    wr32(M->head + WISH, v);
    __sync_synchronize();
}

/* ---------------- which eye ---------------- */
struct face { int x0, y0, x1, y1, ax, ay, bx, by; uint32_t w, h, side, low, turned, a, b; };

/* The face that Sony's movie focus uses, read twice until both are the same. 0 = there is none. */
static int look_at_face(struct face *f)
{
    uint32_t w[2][27], o = M->face + FACE;
    for (int tries = 0; tries < 4; tries++) {
        uint32_t n = rd32(o + 0xdcu), same = 1u;
        if (n > 1u) return 0;
        for (int k = 0; k < 2; k++) { for (uint32_t i = 0u; i < 27u; i++) w[k][i] = rd32(o + 4u + 0x6cu * n + 4u * i); __sync_synchronize(); }
        for (uint32_t i = 0u; i < 27u; i++) same &= w[0][i] == w[1][i];
        if (!same || rd32(o + 0xdcu) != n) continue;
        const uint32_t *r = w[0];
        f->w = r[6] & 0xffffu; f->h = r[6] >> 16;
        f->x0 = (int)r[9]; f->y0 = (int)r[10]; f->x1 = (int)r[11]; f->y1 = (int)r[12];
        f->side = r[13] - 1u <= 1u;                                    /* the head lies on its side in the picture (camera held upright) */
        f->turned = r[14] >= 3u && r[14] <= 8u;                        /* 0..2 = to the camera */
        f->low = (r[14] <= 5u) == (r[13] != 1u);                       /* the eyes have moved to smaller x (on its side: y), from Sony's tables 0x63e44a34.. */
        f->a = (r[18] & 0xffu) != 0u; f->b = (r[18] >> 8 & 0xffu) != 0u;
        f->ax = (int)r[23]; f->ay = (int)r[24]; f->bx = (int)r[25]; f->by = (int)r[26];
        if (!r[7] || !r[17] || !f->w || !f->h || f->w > 4096u || f->h > 4096u) return 0;
        if (f->x1 <= f->x0 || f->y1 <= f->y0 || f->x0 < -4096 || f->y0 < -4096 || f->x1 > 8192 || f->y1 > 8192) return 0;
        if (f->a && ((uint32_t)f->ax >= f->w || (uint32_t)f->ay >= f->h)) f->a = 0u;
        if (f->b && ((uint32_t)f->bx >= f->w || (uint32_t)f->by >= f->h)) f->b = 0u;
        return 1;
    }
    return 0;
}

static int far(int v) { return v < 0 ? -v : v; }

/* The better one of two valid eyes: 1 A, 2 B, 0 no difference worth a change.
 * NEARER. When a head turns, both eyes move over the face towards the side it turns to; the one that moved less is the one nearer to the
 * camera. Sony's face finder says to which side, so this needs no guess; without a turn, the eye closer to the middle of the
 * face, if the difference is a tenth of the face. */
static uint32_t better(const struct face *f, uint32_t want)
{
    int a = f->side ? f->ay : f->ax, b = f->side ? f->by : f->bx, mid, size, d;
    if (want != EYE_NEAR && !f->side && a != b) return (a < b) == (want == EYE_LEFT) ? 1u : 2u;
    size = f->side ? f->y1 - f->y0 : f->x1 - f->x0;
    if (f->turned && a != b) return (a > b) == (f->low != 0u) ? 1u : 2u;
    mid = f->side ? (f->y0 + f->y1) / 2 : (f->x0 + f->x1) / 2;
    d = far(a - mid) - far(b - mid);
    return far(d) * 10 <= size ? 0u : d < 0 ? 1u : 2u;
}

#define CHANGE_MS 400u                 /* so long the other eye must be the better one */
#define LOST_MS   200u                 /* so long the picked eye may be hidden before the other one is taken */
#define GONE_MS   700u                 /* nobody there: forget the choice */

static void choose(const struct face *f, uint32_t now)
{
    volatile struct my *m = M;
    uint32_t want = S->cfg[CFG_EYE], old = m->pick, b;
    if (!f) { if (m->pick && now - m->seen > GONE_MS) m->pick = 0u; m->since = 0u; return; }
    int cx = (f->x0 + f->x1) / 2, cy = (f->y0 + f->y1) / 2;
    if (m->pick && (far(cx - m->cx) > f->x1 - f->x0 || far(cy - m->cy) > f->y1 - f->y0)) m->pick = 0u;        /* somebody else's face */
    m->cx = cx; m->cy = cy;
    m->face_ms = now;
    if (!f->a && !f->b) { if (now - m->seen > GONE_MS) m->pick = 0u; m->since = 0u; return; }
    if (f->a && f->b) {
        b = better(f, want);
        if (!m->pick) m->pick = b ? b : 1u;
        else if (!b || b == m->pick) m->since = 0u;
        else if (!m->since) m->since = now | 1u;
        else if (now - m->since >= CHANGE_MS || (want != EYE_NEAR && !f->side)) { m->pick = b; m->since = 0u; }
        m->seen = now;
    } else {
        b = f->a ? 1u : 2u;
        m->since = 0u;
        if (!m->pick || (b != m->pick && now - m->seen > LOST_MS)) m->pick = b;
        if (b == m->pick) m->seen = now;
    }
    if (old && m->pick != old) m->changes++;
}

/* ---------------- the box ---------------- */
/* Where the video stands on the 640 x 480 screen: 640 x 360 from row 60, on the monitor and in the finder (cinema_geom.h: from a photo of
 * a real camera and from Sony's code). Sony's own rectangle at 0x041de990 is no help: it stays at the photo's 640 x 428. The Open Gate mod
 * can show its 3:2 video in Sony's window for photos; its marks are the ones that Frame Lab looks for. */
static int core_has(uint32_t pa, uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t v = view_mem(pa & ~0xfffu, 0x1000u), o = v + (pa & 0xfffu);
    uint32_t w[3] = { a, b, c }, ok = v != 0u;
    for (uint32_t i = 0u; ok && i < 3u; i++) if (w[i] && (rd16(o + 4u * i) | rd16(o + 4u * i + 2u) << 16) != w[i]) ok = 0u;
    unview(&v, 0x1000u);
    return (int)ok;
}
static void where_is_the_picture(uint32_t now)
{
    volatile struct my *m = M;
    if (m->tall && now - m->shape_ms < 1000u) return;
    m->shape_ms = now;
    m->top = 60u; m->tall = 360u;
    if (core_has(0x03e0d798u, 0x0fd20c60u, 0u, 0x0fb00c60u) && core_has(0x03d7b22au, 0x2b016843u, 0xd306d005u, 0xd10e2b02u)) {
        m->tall = 428u;
        m->top = core_has(0x03a6e928u, 0xd0122b01u, 0x2112e03au, 0xf306f771u) ? 0u : 26u;
    }
}

static void place_box(const struct face *f, uint32_t now)
{
    volatile struct my *m = M;
    uint32_t show = 0u, x = 0u, y = 0u, w = 0u, h = 0u, g = 0u;
    const uint32_t rx = 0u, rw = 640u;
    if (f && S->cfg[CFG_BOX] && front() && m->used && now - m->used_ms < 300u && (m->pick == 1u ? f->a : m->pick == 2u && f->b)) {
        where_is_the_picture(now);
        const uint32_t ry = m->top, rh = m->tall;
        w = (uint32_t)(f->side ? f->y1 - f->y0 : f->x1 - f->x0) * (f->side ? rh : rw) / (f->side ? f->h : f->w) / 5u;
        w = w < 18u ? 18u : w > 72u ? 72u : w;
        h = w;
        x = rx + (uint32_t)(m->pick == 1u ? f->ax : f->bx) * rw / f->w;
        y = ry + (uint32_t)(m->pick == 1u ? f->ay : f->by) * rh / f->h;
        x = x < rx + w / 2u ? rx : x + w / 2u > rx + rw ? rx + rw - w : x - w / 2u;
        y = y < ry + h / 2u ? ry : y + h / 2u > ry + rh ? ry + rh - h : y - h / 2u;
        g = rd8(m->lock + LOCK) == 2u;
        show = 1u;
    }
    if (show == m->box && (!show || (far((int)(x - m->bx)) < 3 && far((int)(y - m->by)) < 3 && far((int)(w - m->bw)) < 5 && g == m->green))) return;
    if (show && now - m->drawn_ms < 120u) return;                      /* at most eight times a second: every change makes Sony repaint its whole screen */
    if (!show && m->box && f && now - m->drawn_ms < 250u) return;      /* no flicker when an eye is missing for one picture */
    m->bx = x; m->by = y; m->bw = w; m->bh = h; m->green = g;
    __sync_synchronize();
    m->box = show;
    m->drawn_ms = now;
    repaint();
}
static int kit_wants_paint(void) { return M->box != 0u && in_movie(); }
static void kit_paint(void *canvas)
{
    volatile struct my *m = M;
    const gpu_color_t *c = m->green ? &C_GREEN : &C_WHITE;
    int x = (int)m->bx, y = (int)m->by, w = (int)m->bw, h = (int)m->bh;
    gpu_rect(canvas, x, y, w, 2, c);
    gpu_rect(canvas, x, y + h - 2, w, 2, c);
    gpu_rect(canvas, x, y + 2, 2, h - 4, c);
    gpu_rect(canvas, x + w - 2, y + 2, 2, h - 4, c);
}

/* ---------------- the kit's calls ---------------- */
static void unmap_mine(void)
{
    volatile struct my *m = M;
    unview(&m->head, 0x1000u); unview(&m->code, 0x1000u); unview(&m->tune, 0x1000u);
    unview(&m->face, 0x1000u); unview(&m->lock, 0x1000u);
}

static uint32_t check(void)            /* nothing is written before all of this is as in 4.04 */
{
    volatile struct my *m = M;
    uint32_t a, b, ok;
    if (!m->head || !m->code || !m->tune || !m->face || !m->lock) return 0x90u;
    for (uint32_t i = 0u; i < sizeof(AROUND) / sizeof(AROUND[0]); i++) if (rd16(m->code + AROUND[i][0]) != AROUND[i][1]) return 0x60u;
    a = view_mem(PA_GOT1, 0x1000u);
    b = view_mem(PA_GOT2, 0x1000u);
    ok = a && b && rd32(a + 0x028u) == 0x6461ac26u && rd32(b + 0x574u) == 0x642179dcu;
    unview(&a, 0x1000u);
    unview(&b, 0x1000u);
    if (!ok) return 0x61u;
    m->core = core_now();
    if (m->core == CORE_BAD) return 0x91u;                             /* another mod is there, or that place is not empty in this camera */
    return 0u;
}

static uint32_t kit_begin(void)
{
    volatile struct my *m = M;
    m->head = view_rw(PA_HEAD, 0x1000u);
    m->code = view_rw(PA_CODE, 0x1000u);
    m->tune = view_mem(PA_TUNE, 0x1000u);
    m->face = view_mem(PA_FACE, 0x1000u);
    m->lock = view_mem(PA_LOCK, 0x1000u);
    uint32_t why = check();
    cs_log(KIT_LOG, "ve_tuning_byte", m->tune ? rd8(m->tune + T_WIDTH) : NONE);      /* anything but 40: left behind by the first build */
    if (why) unmap_mine();
    return why;
}
static uint32_t kit_ui(uint32_t w, uint32_t a) { (void)w; (void)a; return 1u; }
static int kit_hello(void)
{
    uint32_t e = S->cfg[CFG_EYE];
    say(NOTE_MS, e == EYE_LEFT ? "LEFT EYE IN THE PICTURE" : e == EYE_RIGHT ? "RIGHT EYE IN THE PICTURE" : "NEARER EYE", " - IN VIDEO");
    return 1;
}

static void kit_step(uint32_t now)
{
    volatile struct my *m = M;
    struct face f;
    uint32_t v, want = 0u;
    int is;
    if (m->core == CORE_BAD) return;
    if (now - m->checked >= 500u) {
        m->checked = now;
        v = core_now();
        if (v == CORE_BAD) {
            m->core = v;
            wish_put(0u);
            cs_log(KIT_LOG, "ve_core_changed", rd32(m->code + HOOK));
            say(NOTE_MS, "STOPPED - THE CAMERA CORE HAS CHANGED", 0);
            m->box = 0u;
            return;
        }
        if (v == CORE_STOCK && !recording()) core_on();                /* the first time, or the core has been started anew */
        if (m->core == CORE_BAD) return;
    }
    if (!in_movie()) {
        wish_put(0u);
        m->pick = 0u;
        if (m->box) { m->box = 0u; repaint(); }
        return;
    }
    is = look_at_face(&f);
    choose(is ? &f : 0, now);
    if (!cave_is(1)) return;                                           /* the core has just started anew: core_on() comes first */
    v = rd32(m->head + MARK);
    if (m->pick) want = m->pick | (S->cfg[CFG_AREA] == 1u ? SMALL : 0u);
    if (v) { wr32(m->head + MARK, 0u); if (!m->used) note_down("ve_first_aimed_at_eye", v); m->used++; m->used_ms = now; }
    wish_put(want);
    if (m->used && !m->worked && front()) { m->worked = 1u; say(SHOW_MS, "FOCUS IS ON ONE EYE", 0); }
    if (!is || !m->pick || m->used) m->eyes_ms = now;
    else if (!m->told && now - m->eyes_ms > 4000u && front()) {
        m->told = 1u;
        note_down("ve_eye_seen_not_used", rd32(m->code + HOOK));
        say(NOTE_MS, "EYE SEEN BUT NOT USED - SEE README", 0);
    }
    place_box(is ? &f : 0, now);
}

static void kit_end(void)
{
    volatile struct my *m = M;
    wish_put(0u);
    cs_sleep_ms(60);
    if (rd32(m->code + HOOK) == JUMP_NEW) cs_log(KIT_LOG, jump(JUMP_NEW, JUMP_OLD) ? "ve_core_off" : "ve_core_off_failed", rd32(m->code + HOOK));
    cs_log(KIT_LOG, "ve_aimed_at_eye", m->used);
    cs_log(KIT_LOG, "ve_changes_of_eye", m->changes);
    unmap_mine();
}
