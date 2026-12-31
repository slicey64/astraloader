/* pre_capture.c - Pre-Capture for the Sony A7 III (ILCE-7M3, firmware 4.04), SMOD v2, RAM only.
 *
 * Hold the shutter button half-way and the camera already shoots, but nothing is written: it only keeps the last photos in
 * its memory. Press all the way and those photos from BEFORE the press are saved, and shooting goes on. Let go without
 * pressing and nothing is saved at all. This is what Olympus calls Pro Capture. It needs the drive mode on continuous
 * shooting and, unless you allow the mechanical shutter, Silent Shooting on.
 *
 * How it works
 *   At the half press the mod sends Sony's own command "start" (STILL_CAPTURE_START) with the trigger number of a computer
 *   that controls the camera: the core takes that one whatever the finger does, and also the "stop" that goes with it.
 *   The shutter button stays wired to the core as always, so a full press works like without the mod.
 *   For every photo of a burst Sony's camera object tells the recorder three things: exposed (the recorder reserves the
 *   file number), developed, finished (here is the memory with the picture, write it). pc_on_send sits at these three places
 *   and at the message "end of the burst".
 *     Half press: it keeps copies of the messages to itself. The recorder knows nothing, so it writes nothing and gives away
 *                 no number. When there are more photos than you want, the oldest goes: its memory is freed the way Sony frees
 *                 it, and Sony's list of unfinished photos gets "this one is over".
 *     Full press: the copies go to the recorder in the old order; from then on everything passes.
 *     Let go:     every photo of the burst is thrown away as above, also those that are still being developed.
 *   Sony counts the recorder's answers to "exposed" (+0x64 of the sequence object) and ends the burst when there is one for
 *   every photo, so the mod adds the answer for a photo it keeps, and takes it back when it passes the photo on.
 *   pc_on_event sees the buttons and the camera's reports in EventManager::push. pc_worker is one thread while the mod is
 *   ON: it starts and stops the burst. When the camera's memory is full and no photo comes any more, it throws the oldest one
 *   away, so that the camera can go on: the mod finds out by itself how many photos fit.
 *   pc_draw is a one-line status box; it also asks Sony's UI model for the drive mode and so on (UI thread only).
 *
 * Log: /tmp_bt/mods/pre_capture.log
 */
#include <stdint.h>
#include "../cinema_common/cinema_sys.h"
#include "../cinema_common/lab_hub.h"
#include "../cinema_common/cinema_draw.h"
#include "../mod_common/mod_shown.h"

#define PC_LOG   "/tmp_bt/mods/pre_capture.log"
#define PC_MAGIC 0x31504350u   /* "PCP1" */

/* ---------------- settings (MODS menu, written by the loader to __smod_bss + 0) ---------------- */
enum { CFG_BEFORE, CFG_AFTER, CFG_WAIT, CFG_SHUTTER, CFG_SCREEN, CFG_CUE, CFG_N };
#define ENDLESS 0xffffu
static const uint8_t  T_BEFORE[5] = { 5, 10, 15, 20, 30 };
static const uint16_t T_AFTER[4]  = { ENDLESS, 1, 5, 10 };           /* 1 = the photo that is under way at the press */
static const uint16_t T_WAIT[5]   = { 10, 30, 60, 120, 300 };        /* seconds */

/* ---------------- UI events (Event +4) ---------------- */
#define EV_KEY_NOTICE   0x150701a0u   /* Sony posts this right before every key event; it wakes the UI loop */
#define EV_S1_PRESS     0x15010022u   /* the shutter button, half and full press */
#define EV_S1_RELEASE   0x15010021u
#define EV_S2_PRESS     0x15010032u
#define EV_S2_RELEASE   0x15010031u
#define EV_POWER        0x15010010u   /* power switch: +2 = off, +1 = on */
#define EV_MODE_DIAL    0x15070050u
#define EV_LIVE         0x31008500u   /* the camera: EE_START, live view runs (again) */
#define EV_LOCKED       0x31008501u   /* STILL_LOCK, exposure and focus measured */
#define EV_STARTED      0x31008503u   /* STILL_CAPTURE_START */
#define EV_FAILED       0x310085e4u   /* NOTIFY_CAPTURE_FAIL */
static const uint32_t OPENS[] = {                                    /* keys that can open something: the box goes away */
    0x15010062u, 0x15010072u, 0x15010082u, 0x15010092u, 0x150100a2u,      /* centre, up, down, right, left */
    0x150100f2u, 0x15010102u, 0x15010112u, 0x15010122u,                   /* Play, trash, MENU, Fn */
    0x150102e2u, 0x150103a2u, 0x150103b2u, 0x150103e2u, 0x15010462u,      /* C1, C1, C2, C3, multi-selector */
};

/* ---------------- firmware functions (pre_capture_trampoline.S; moved to the live library bases by the loader) ---- */
enum { A_EV_CTOR, A_EV_PUSH, A_EV_MGR, A_NEW, A_OBJ_HANDLE, A_MSG_CTOR, A_MSG_DTOR, A_MSG_ADD, A_PINT_CTOR, A_PINT_DTOR,
       A_SEND_ASYNC, A_PTHREAD_CREATE, A_PTHREAD_DETACH, A_GE_INST, A_POSTRENDER, A_CANVAS, A_SCISSOR, A_BEGIN, A_END,
       A_FILLRECT, A_PAINT_ASK, A_PAINT_DONE, A_PAINT_N, A_AWAKE, A_CAMERA, A_PHOTO_OVER, A_PIN_SEND, A_MSG_COPY, A_MSG_PART,
       A_PART_DATA, A_MEM_FREE, A_STORE, A_STORE_GET, A_N };
extern const uint32_t pc_api[] __attribute__((visibility("hidden")));
enum { V_DRIVE, V_LIST_CTOR, V_LIST_DTOR, V_MODEL, V_TREE, V_STILL_ID, V_FIND, V_CARD, V_N };
extern const uint32_t pc_vu_api[] __attribute__((visibility("hidden")));

#define OBJ_CAMERA    8u
#define MSG_CAT       0x3100u
#define MSG_START     0x750au         /* Sony's sender: libObj 0x723708 */
#define P_START       0x9836u
#define V_START       0x3fa           /* START_TRIGGER of a computer: never refused because of the finger (av-cam 0x63d25176) */
#define MSG_STOP      0x750cu         /* Sony's sender: libObj 0x720a64 */
#define P_STOP        0x9837u
#define V_STOP        0x3fb           /* its STOP: never thrown away because of the finger (av-cam 0x63d24ffc) */

/* what the four places send (the numbers are those of pre_capture_trampoline.S) */
enum { K_EXPOSED, K_DEVELOPED, K_FINISHED, K_END, K_N = K_END };
#define CMD_NOTE      0x1003u
#define CMD_WRITE     0x1002u
#define T_STRUCT      0x28u           /* parameter type: a block of bytes */
#define P_KIND        0x100eu         /* of "finished": word 1 = 0 JPEG, 1 RAW, 2 both, 3 several pictures in one */
#define P_JPEG        0x100bu         /* 11 pieces of memory, 16 bytes each, the handle is the first half-word */
#define P_SEVERAL     0x100cu         /* word 0 = how many, then 0xb0 bytes each: 11 pieces from +8 */
#define P_RAW         0x100du         /* 17 pieces */
#define SEQ_ANSWERS   0x64u           /* sequence object: how many "exposed" the recorder has answered */
#define CAM_CAPWAI    0x99cu          /* camera object: Sony's list of unfinished photos (0xb0b3fe) */

/* av-cam variables, read only (PA = VA - 0x60000000) */
#define PG_PATH       0x04339000u     /* +0xe28 current camera path: 2 = photo live view, 8 and 9 = movie */

/* Sony's UI model: information number, value number */
#define I_EXP_MODE    0x0fu, 0x12cu   /* "@M00B": 1 P, 2 A, 3 S, 4 M */
#define I_SHUT_NUM    0x35u, 0x1b8u   /* "@M00B": 0xffff = BULB */
#define I_SILENT      0x6cu, 0x293u   /* still model: 1 off, 2 on */
#define DRIVE_CONT    1u
#define SILENT_ON     2u
#define BULB_NUM      0xffffu

/* One photo that is kept back, or thrown away but not finished yet. */
#define NP 96u                        /* the camera itself never has more than 84 unfinished photos */
enum { FREE, HELD, DOOMED };
struct photo {
    uint32_t id;
    uint32_t t;                       /* when it was exposed, ms */
    uint8_t  used, has, pad[2];       /* FREE, HELD, DOOMED / bit k = there is a copy of message k */
    uint32_t ord[K_N];                /* the order in which the copies came, over all photos */
    uint32_t msg[K_N][2];
};

enum { PH_OFF, PH_HOLD, PH_AFTER, PH_DROP };                         /* everything passes / half press / full press / let go */

struct pc_state {
    uint8_t  cfg[8];           /* the loader writes the chosen option indices here */
    uint32_t magic;
    uint32_t on;
    uint32_t worker;           /* 1 while the thread lives */
    /* written by the event hook */
    uint32_t half, full;       /* half / full press held right now */
    uint32_t presses, fulls;   /* how many so far */
    uint32_t firsts, firsts_at; /* bursts of yours whose first photo has come / their number at the last full press */
    uint32_t dealt;            /* full presses whose photos are over (worker only) */
    uint32_t locks, locks_at;  /* "exposure measured" reports / their number at the last half press */
    uint32_t starts, fails, busy;   /* bursts and photos begun, refused / 1 = the camera is exposing, no live view */
    uint32_t show, hide;       /* 1 = the status box is wanted / a menu or playback may be open */
    uint32_t off;              /* 1 = the power switch stands on OFF */
    uint32_t fire, fire_ms;    /* 1 = pressed all the way while photos are kept back / when */
    /* the stream of photos: only with the lock held */
    uint32_t lock;
    uint32_t phase;
    uint32_t limit;            /* so many photos are kept */
    uint32_t left, counted;    /* photos still wanted after the press / the press they are counted from */
    uint32_t open, burst;      /* 1 = a burst has begun and not ended / its number */
    uint32_t ours, told;       /* 1 = the mod started it / how many of its photos the recorder knows */
    uint32_t seq, owed;        /* its sequence object / answers to take back there (camera thread only) */
    uint32_t pin;
    uint32_t order;
    uint32_t held, got, ends;  /* photos kept now / photos and ends of our bursts */
    uint32_t saved, late;      /* photos from before / after the press that the recorder got */
    uint32_t lost, failed;     /* photos thrown away / photos the recorder did not take completely */
    uint32_t stray, stray_end, stray_at;    /* 1 = this burst comes from a START that nobody wants any more / it can come until then (ms) / full presses at that time */
    uint32_t beat, last, gap;  /* last message / last photo / longest time between two photos, ms */
    /* worker and UI */
    uint32_t gfxeng, pg_path;
    uint32_t ui_ask, ui_mode, ui_num, ui_drive, ui_silent, ui_card;
    uint32_t awake_ms;
    uint32_t paint_ok, painted, paint_left, paint_ms;
    uint32_t text_ver;         /* odd while the text is being changed */
    uint32_t run;              /* 1 = the burst is ours: the box gets its orange edge */
    char     text[44];
    uint32_t cue;              /* worker publishes the shot mark to the UI */
    struct photo ph[NP];
};
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define S ((volatile struct pc_state *)(uintptr_t)__smod_bss)
_Static_assert(sizeof(struct pc_state) <= 8192, "pc_state must fit --bss 8192 (build_pre_capture.py)");

static inline uint32_t rd32(uint32_t a) { return *(const volatile uint32_t *)(uintptr_t)a; }

/* ---------------- photos ---------------- */

static void pc_lock(void)
{
    while (!__sync_bool_compare_and_swap(&S->lock, 0u, 1u)) cs_sleep_ms(1);
    __sync_synchronize();
}

static void pc_unlock(void)
{
    __sync_synchronize();
    S->lock = 0u;
}

static int pin_send(uint32_t cmd, volatile void *msg)
{
    return ((int (*)(uint32_t, uint32_t, volatile void *))(uintptr_t)pc_api[A_PIN_SEND])(S->pin, cmd, msg);
}

static void msg_dtor(volatile void *msg) { ((void (*)(volatile void *))(uintptr_t)pc_api[A_MSG_DTOR])(msg); }

/* A block of bytes in a message, 0 if it has none with this number. */
static uint32_t part(volatile void *msg, uint32_t id)
{
    uint32_t p = ((uint32_t (*)(volatile void *, uint32_t, uint32_t))(uintptr_t)pc_api[A_MSG_PART])(msg, id, T_STRUCT);
    return p ? ((uint32_t (*)(uint32_t))(uintptr_t)pc_api[A_PART_DATA])(p) : 0u;
}

/* n pieces of memory, 16 bytes apart. Several can lie in one block with one handle: each block is freed once. */
static uint32_t free_pieces(uint32_t at, uint32_t n, uint16_t *seen, uint32_t k)
{
    for (uint32_t i = 0u; at && i < n; i++) {
        uint16_t h = *(const volatile uint16_t *)(uintptr_t)(at + 16u * i);
        uint32_t j = 0u;
        while (j < k && seen[j] != h) j++;
        if (!h || j < k) continue;
        seen[k++] = h;
        ((void (*)(uint32_t))(uintptr_t)pc_api[A_MEM_FREE])(h);
    }
    return k;
}

/* What Sony's FreeWriteStillParam does (libObj +0x9d8f98) with the message "finished". */
static void free_memory(volatile void *msg)
{
    uint16_t seen[11 + 15 * 11];
    uint32_t kind = part(msg, P_KIND), k = 0u;
    if (!kind) return;
    kind = rd32(kind + 4u);
    if (kind == 0u || kind == 2u || kind == 3u) k = free_pieces(part(msg, P_JPEG), 11u, seen, k);
    if (kind == 1u || kind == 2u) k = free_pieces(part(msg, P_RAW), 17u, seen, k);
    if (kind == 3u) {
        uint32_t p = part(msg, P_SEVERAL), n = p ? rd32(p) : 0u;
        for (uint32_t i = 0u; n <= 15u && i < n; i++) k = free_pieces(p + 8u + i * 0xb0u, 11u, seen, k);
    }
}

/* Sony's list of unfinished photos: this one is over. */
static void photo_over(uint32_t id)
{
    uint32_t list = rd32(((uint32_t (*)(void))(uintptr_t)pc_api[A_CAMERA])() + CAM_CAPWAI);
    if (list) ((void (*)(uint32_t, uint32_t))(uintptr_t)pc_api[A_PHOTO_OVER])(list, id);
}

static volatile struct photo *find(uint32_t id)
{
    for (uint32_t i = 0u; i < NP; i++) if (S->ph[i].used != FREE && S->ph[i].id == id) return &S->ph[i];
    return (volatile struct photo *)0;
}

/* A place for a new photo; one that was thrown away and never came is forgotten after a minute. */
static volatile struct photo *place(uint32_t id, uint32_t now, uint32_t used)
{
    volatile struct photo *p = find(id);
    for (uint32_t i = 0u; i < NP && !p; i++) if (S->ph[i].used == FREE) p = &S->ph[i];
    for (uint32_t i = 0u; i < NP && !p; i++) if (S->ph[i].used == DOOMED && now - S->ph[i].t > 60000u) p = &S->ph[i];
    if (!p) return p;
    p->id = id;
    p->t = now;
    p->has = 0u;
    p->used = (uint8_t)used;
    return p;
}

static void keep(volatile struct photo *p, uint32_t kind, volatile void *msg)
{
    if ((p->has >> kind) & 1u) return;
    ((void (*)(volatile void *, volatile void *))(uintptr_t)pc_api[A_MSG_COPY])(p->msg[kind], msg);
    p->ord[kind] = S->order++;
    p->has |= (uint8_t)(1u << kind);
}

/* A photo that is kept goes. If it is not finished yet, that happens when it comes. */
static void throw_away(volatile struct photo *p)
{
    uint32_t done = p->has & (1u << K_FINISHED);
    if (done) { free_memory(p->msg[K_FINISHED]); photo_over(p->id); }
    for (uint32_t k = 0u; k < K_N; k++) if ((p->has >> k) & 1u) msg_dtor(p->msg[k]);
    p->has = 0u;
    p->used = done ? FREE : DOOMED;
    S->held--;
    S->lost++;
}

/* A new photo with a number that is still in the list (the camera has begun to count anew): the old record must go, or it
 * would swallow this photo. */
static void forget(uint32_t id)
{
    volatile struct photo *p = find(id);
    if (!p) return;
    if (p->used == HELD) throw_away(p);
    p->used = FREE;
}

static volatile struct photo *oldest(void)
{
    volatile struct photo *p = (volatile struct photo *)0;
    for (uint32_t i = 0u; i < NP; i++)
        if (S->ph[i].used == HELD && (!p || S->ph[i].ord[K_EXPOSED] < p->ord[K_EXPOSED])) p = &S->ph[i];
    return p;
}

static void keep_only(uint32_t n)
{
    for (volatile struct photo *p; S->held > n && (p = oldest()); ) throw_away(p);
}

/* Everything that is kept goes to the recorder, in the order in which it came. */
static void pass_on(void)
{
    volatile struct pc_state *s = S;
    for (;;) {
        volatile struct photo *p = (volatile struct photo *)0;
        uint32_t k = 0u, best = ~0u;
        for (uint32_t i = 0u; i < NP; i++)
            for (uint32_t j = 0u; s->ph[i].used == HELD && j < K_N; j++)
                if (((s->ph[i].has >> j) & 1u) && s->ph[i].ord[j] < best) { p = &s->ph[i]; k = j; best = p->ord[j]; }
        if (!p) break;
        int rc = pin_send(k == K_FINISHED ? CMD_WRITE : CMD_NOTE, p->msg[k]);
        if (k == K_EXPOSED) {
            s->saved++;
            s->told++;
            if (!rc) s->owed++;                                      /* now the recorder answers itself */
        }
        if (rc && !(p->has & 0x80u)) { p->has |= 0x80u; s->failed++; }          /* a photo has three messages: count it once */
        if (rc && k == K_FINISHED) { free_memory(p->msg[k]); photo_over(p->id); }
        msg_dtor(p->msg[k]);
        p->has &= (uint8_t)~(1u << k);
    }
    for (uint32_t i = 0u; i < NP; i++) if (s->ph[i].used == HELD) s->ph[i].used = FREE;   /* what is still to come just passes */
    s->held = 0u;
}

/* From this full press on, so many photos are wanted. */
static void count_anew(void)
{
    S->counted = S->fulls;
    S->left = T_AFTER[S->cfg[CFG_AFTER] % 4u];
}

/* The full press. */
static void go_on(void)
{
    if (S->phase == PH_HOLD) pass_on();
    S->phase = PH_AFTER;
    count_anew();
}

/* Every message about a photo on its way to the recorder (camera thread, in the middle of Sony's handler). what = command and,
 * in the upper half, which of the four places it is. The answer is Send's own: 0 = the recorder has it. */
__attribute__((used, visibility("hidden")))
int pc_on_send(uint32_t pin, uint32_t what, volatile void *msg, uint32_t seq, const volatile uint32_t *ev, uint32_t cam)
{
    volatile struct pc_state *s = S;
    uint32_t kind = what >> 16, cmd = what & 0xffffu, pass = 1u, now;
    volatile uint32_t *answers = (volatile uint32_t *)(uintptr_t)(seq + SEQ_ANSWERS);
    (void)cam;
    if (s->magic != PC_MAGIC)
        return ((int (*)(uint32_t, uint32_t, volatile void *))(uintptr_t)pc_api[A_PIN_SEND])(pin, cmd, msg);
    pc_lock();
    s->pin = pin;
    s->beat = now = cs_now_ms();
    if (s->fire && s->phase != PH_AFTER && s->phase != PH_OFF) go_on();
    if (kind == K_EXPOSED) {
        uint32_t id = ev[2];
        forget(id);
        if (!s->open || ev[1] != s->burst || seq != s->seq) {        /* the first photo of a burst */
            s->open = 1u;
            s->burst = ev[1];
            s->told = 0u;
            s->owed = 0u;
            s->seq = seq;
            s->stray = s->phase == PH_OFF && (int32_t)(s->stray_end - now) > 0 && s->fulls == s->stray_at;
            s->stray_end = now;
            s->ours = s->stray || (s->phase != PH_OFF && (s->phase != PH_DROP || !s->got));
            if (!s->ours) s->firsts++;
            s->last = 0u;
            if (s->phase == PH_AFTER) count_anew();
        }
        if (s->phase == PH_AFTER && s->counted != s->fulls) count_anew();             /* let go and pressed again */
        uint32_t phase = s->phase == PH_OFF && s->stray && s->fulls == s->stray_at ? PH_DROP : s->phase;
        if (s->ours && phase != PH_OFF) {
            s->got++;
            if (s->last && now - s->last > s->gap) s->gap = now - s->last;
            s->last = now;
            volatile struct photo *p = (volatile struct photo *)0;
            if (phase == PH_HOLD) {
                p = place(id, now, HELD);
                if (p) { keep(p, kind, msg); s->held++; keep_only(s->limit); }
            } else if (phase == PH_DROP || !s->left) {
                p = place(id, now, DOOMED);
                if (p) s->lost++;
            } else {
                if (s->left != ENDLESS) s->left--;
                s->late++;
            }
            if (p) { pass = 0u; ++*answers; }
        }
        if (pass) s->told++;
    } else if (kind == K_END) {
        if (s->open && ev[1] == s->burst) {
            if (s->ours) {
                if (s->held) keep_only(0u);                          /* the burst ended by itself: nothing may be kept beyond it */
                if (!s->told) pass = 0u;                             /* the recorder never heard of this burst */
                s->ends++;
            }
            s->open = 0u;
        }
    } else {
        volatile struct photo *p = find(ev[3]);
        if (p) {
            pass = 0u;
            if (p->used == HELD) keep(p, kind, msg);
            else if (kind == K_FINISHED) { free_memory(msg); photo_over(p->id); p->used = FREE; }
        }
    }
    if (s->owed && seq == s->seq) { *answers -= s->owed; s->owed = 0u; }
    int rc = pass ? pin_send(cmd, msg) : 0;
    pc_unlock();
    return rc;
}

/* ---------------- buttons and reports ---------------- */

/* Every UI event on its way into the queue (Sony's lock is held: flags only). ev+4 = id. */
__attribute__((used, visibility("hidden"))) void pc_on_event(const volatile uint32_t *ev)
{
    volatile struct pc_state *s = S;
    if (s->magic != PC_MAGIC || !s->on || !ev) return;
    uint32_t id = ev[1];
    switch (id) {
    case EV_STARTED:
        s->busy = 1u;
        s->starts++;
        return;
    case EV_LIVE:
        s->busy = 0u;
        return;
    case EV_LOCKED:
        s->locks++;
        return;
    case EV_FAILED:
        s->fails++;
        return;
    case EV_S1_PRESS:
        s->locks_at = s->locks;
        s->half = 1u;
        s->hide = 0u;
        __sync_synchronize();
        s->presses++;
        return;
    case EV_S1_RELEASE:
        s->half = 0u;
        return;
    case EV_S2_PRESS:
        s->firsts_at = s->firsts;
        s->full = 1u;
        s->fulls++;
        __sync_synchronize();
        if (s->phase != PH_OFF) s->fire = 1u;
        return;
    case EV_S2_RELEASE:
        s->full = 0u;
        return;
    case EV_MODE_DIAL:
    case EV_POWER + 1u:
    case EV_POWER + 2u:
        if (id != EV_MODE_DIAL) s->off = id == EV_POWER + 2u;
        s->hide = 1u;
        s->half = s->full = 0u;
        return;
    default:
        break;
    }
    if ((id & 0xffff0000u) != 0x15010000u) return;
    for (uint32_t i = 0u; i < sizeof(OPENS) / sizeof(OPENS[0]); i++) if (OPENS[i] == id && !s->half) s->hide = 1u;
}

/* ---------------- worker helpers ---------------- */

#define NONE (~0u)

/* text, number, text, number, text; at most 43 characters */
static void say(const char *a, uint32_t n, const char *b, uint32_t m, const char *c)
{
    volatile struct pc_state *s = S;
    char t[44];
    int k = 0;
    const char *part_[3] = { a, b, c };
    uint32_t num[2] = { n, m };
    for (int p = 0; p < 3; p++) {
        for (const char *q = part_[p]; q && *q && k < 42; q++) t[k++] = *q;
        if (p < 2 && num[p] != NONE) {
            char d[10];
            int dn = 0;
            uint32_t v = num[p];
            do { d[dn++] = (char)('0' + v % 10u); v /= 10u; } while (v && dn < 10);
            while (dn && k < 42) t[k++] = d[--dn];
        }
    }
    int same_ = 1;
    for (int i = 0; i < 44; i++) if (s->text[i] != (i < k ? t[i] : 0)) same_ = 0;
    if (same_) return;
    s->text_ver++;
    __sync_synchronize();
    for (int i = 0; i < 44; i++) s->text[i] = i < k ? t[i] : 0;
    __sync_synchronize();
    s->text_ver++;
}

static void say1(const char *a) { say(a, NONE, 0, NONE, 0); }

/* The box changed or went away: have Sony repaint the whole screen, both buffers (as in Shot Lab: Sony's own counter, and a
 * notice that wakes the UI loop). Asked twice per change, in case two threads touch the counter at the same moment. */
static void repaint(void)
{
    volatile uint8_t *n = (volatile uint8_t *)(uintptr_t)pc_api[A_PAINT_N];
    uint32_t mgr = rd32(pc_api[A_EV_MGR]);
    if (!S->paint_ok || !mgr) return;
    if (*n < 2u) *n = 2u;
    void *ev = ((void *(*)(uint32_t))(uintptr_t)pc_api[A_NEW])(0x10u);
    if (!ev) return;
    ((void (*)(void *, uint32_t, uint32_t, uint32_t))(uintptr_t)pc_api[A_EV_CTOR])(ev, EV_KEY_NOTICE, 4u, 1u);
    ((void (*)(uint32_t, void *, uint32_t))(uintptr_t)pc_api[A_EV_PUSH])(mgr, ev, 1u);
}

/* While the thread waits: keep the screen right, and no power save while photos are kept back. */
static void tick(void)
{
    volatile struct pc_state *s = S;
    uint32_t want = (s->show || s->run) && !s->hide ? s->text_ver + 1u : 0u, now = cs_now_ms();
    /* The exposure report timestamps the pulse. Never paint, allocate or wake
     * the UI from inside Sony's photo handler. Hide on release or menu entry. */
    uint32_t last = s->last, phase = s->phase, style = s->cfg[CFG_CUE];
    uint32_t cue = want && s->on && s->run && s->half && (phase == PH_HOLD || phase == PH_AFTER) &&
                   s->got && now - last < 60u && style <= 4u ? style : 0u;
    if (cue != s->cue || want != s->painted) {
        s->cue = cue;
        s->painted = want;
        s->paint_left = 2u;
        s->paint_ms = now - 200u;
    }
    if (s->paint_left && now - s->paint_ms >= 200u) { s->paint_left--; s->paint_ms = now; repaint(); }
    if (!s->run || now - s->awake_ms < 5000u) return;
    s->awake_ms = now;
    ((void (*)(void))(uintptr_t)pc_api[A_AWAKE])();
}

static void nap(uint32_t ms) { tick(); cs_sleep_ms((long)ms); }

/* START and STOP for the camera object, in Sony's form: one number, no running number. 0 = taken. */
static int cam1(uint32_t msg, uint32_t id, int32_t v)
{
    uint32_t cmd[4], par[4];
    void *obj = ((void *(*)(uint32_t))(uintptr_t)pc_api[A_OBJ_HANDLE])(OBJ_CAMERA);
    if (!obj) return -1;
    ((void (*)(void *, uint32_t, uint32_t))(uintptr_t)pc_api[A_MSG_CTOR])(cmd, MSG_CAT, msg);
    ((void (*)(void *, int32_t))(uintptr_t)pc_api[A_PINT_CTOR])(par, v);
    ((void (*)(void *, uint32_t, const void *))(uintptr_t)pc_api[A_MSG_ADD])(cmd, id, par);
    ((void (*)(void *))(uintptr_t)pc_api[A_PINT_DTOR])(par);
    int rc = ((int (*)(void *, void *))(uintptr_t)pc_api[A_SEND_ASYNC])(obj, cmd);
    msg_dtor(cmd);
    if (rc) cs_log(PC_LOG, msg == MSG_START ? "pc_start_err" : "pc_stop_err", (uint32_t)rc);
    return rc;
}

static uint32_t path_now(void) { return S->pg_path ? rd32(S->pg_path + 0xe28u) : 2u; }
static int in_movie(void) { return path_now() == 8u || path_now() == 9u; }

/* Have the UI thread read the camera's settings. 0 = no answer. */
static int ask_ui(void)
{
    volatile struct pc_state *s = S;
    s->ui_ask = 1u;
    for (int i = 0; i < 60 && s->on; i++) {
        if (i % 15 == 0) repaint();
        cs_sleep_ms(10);
        if (!s->ui_ask) return 1;
    }
    s->ui_ask = 0u;
    return 0;
}

/* Two mods that take pictures at the shutter button do not go together. */
static int rival(void)
{
    uint8_t *ge = (uint8_t *)(uintptr_t)S->gfxeng;
    volatile struct pr_hub *h = pr_hub_find(ge), *x = lab_hub_find(ge);
    uint32_t who;
    if (h && h->slots[4]) say1("PRE-CAPTURE: SWITCH SHOT LAB OFF FIRST");
    else if (x && x->slots[LAB_SLOT_MULTI]) say1("PRE-CAPTURE: SWITCH MULTI SHOT OFF FIRST");
    else if ((who = lab_claim(ge, LAB_WHO_PRE))) say1(lab_busy(who));
    else return 0;
    return 1;
}

/* One value out of Sony's store of camera settings, NONE if it is not there. Sony's lock is inside, so any thread may ask. */
static uint32_t stored(uint32_t id)
{
    uint32_t out[2] = { 0u, 0u };                                    /* a parameter: value, type */
    uint32_t store = ((uint32_t (*)(void))(uintptr_t)pc_api[A_STORE])();
    return store && !((int (*)(uint32_t, uint32_t, uint32_t *))(uintptr_t)pc_api[A_STORE_GET])(store, id, out) ? out[0] : NONE;
}

/* Sony's own four words for "it will flash" (with the silent shutter it never does). */
static int flash_fires(void)
{
    if (stored(0x9571u) == 0xabu) return 0;
    return stored(0x956cu) == 0xa7u || stored(0x956du) == 0xa7u || stored(0x972bu) == 0x22cu || stored(0x9730u) == 0x23du;
}

/* Can it work with the camera as it is set? If not, the box says why. */
static int ready(void)
{
    volatile struct pc_state *s = S;
    if (in_movie()) { s->show = 0u; return 0; }
    s->show = 1u;
    if (!ask_ui()) say1("PRE-CAPTURE: NO ANSWER, PRESS AGAIN");
    else if (s->ui_mode < 1u || s->ui_mode > 4u) say1("PRE-CAPTURE NEEDS THE DIAL ON P/A/S/M");
    else if (s->ui_mode == 4u && s->ui_num == BULB_NUM) say1("PRE-CAPTURE DOES NOT WORK WITH BULB");
    else if (s->ui_drive != DRIVE_CONT) say1("PRE-CAPTURE: DRIVE MODE TO CONT. SHOOTING");
    else if (s->cfg[CFG_SHUTTER] == 0u && s->ui_silent != SILENT_ON) say1("PRE-CAPTURE: TURN SILENT SHOOTING ON");
    else if (stored(0x9a90u) == 0x533u) say1("PRE-CAPTURE: INTERVAL SHOOTING IS ON");
    else if (s->ui_silent != SILENT_ON && flash_fires()) say1("PRE-CAPTURE: SWITCH THE FLASH OFF");
    else if (!s->ui_card) say1("PRE-CAPTURE: NO CARD");               /* the recorder takes the photos all the same and they are gone */
    else return !rival();
    return 0;
}

/* ---------------- one half press, from beginning to end ---------------- */

static void hold_text(void)
{
    volatile struct pc_state *s = S;
    volatile struct photo *p;
    if (s->held < s->limit) { say("PRE-CAPTURE ", s->held, "/", s->limit, 0); return; }
    pc_lock();
    p = oldest();
    uint32_t t = p ? (s->last - p->t + 50u) / 100u : 0u, n = s->held;
    pc_unlock();
    char tenths[5] = { '.', (char)('0' + t % 10u), ' ', 'S', 0 };
    say("READY: ", n, " PHOTOS - ", t / 10u, tenths);
}

/* The camera's memory is full and it waits: throw the oldest photo away, and from now on keep one less. */
static void make_room(void)
{
    volatile struct pc_state *s = S;
    pc_lock();
    if (s->phase == PH_HOLD && !s->fire && s->held > 2u && cs_now_ms() - s->beat > 2u * s->gap + 400u) {
        s->limit = s->held - 1u;
        keep_only(s->limit);
        s->beat = cs_now_ms();
        cs_log(PC_LOG, "pc_room", s->limit);
    }
    pc_unlock();
}

static uint32_t screen_map(void);
static int screen_begin(uint32_t page);
static void screen_end(uint32_t page);

/* 1 = the button is still half pressed after a full press: keep photos again. */
static int hold(uint32_t screen)
{
    volatile struct pc_state *s = S;
    uint32_t t0 = cs_now_ms(), wait = T_WAIT[s->cfg[CFG_WAIT] % 5u] * 1000u, ends, got, fails, t, n = 0u, shown = 0u, tries = 1u;
    const char *end = 0;
    /* First the focus; and first the photos that you asked for yourself, or they would count as ours and be thrown away: pressed
     * straight through (perhaps let go again already), or a long exposure from before this half press. */
    for (t = t0; s->on && s->half; nap(10u)) {
        uint32_t now = cs_now_ms(), due;
        n = s->fulls;
        due = n != s->dealt && s->firsts == s->firsts_at;            /* its first photo comes 0.25 s after the press, "started" after 0.15 s */
        if (s->full) t = now;
        else if (!s->busy && !due && (s->locks != s->locks_at || now - t0 >= 1000u)) break;
        if (now - t > (!s->busy ? 1500u : due ? 40000u : 5000u)) { s->dealt = n; s->busy = 0u; }   /* refused, or a report got lost */
    }
    if (!s->on || !s->half) return 0;
    pc_lock();
    s->limit = T_BEFORE[s->cfg[CFG_BEFORE] % 5u];
    s->held = s->saved = s->late = s->lost = s->failed = s->got = 0u;
    s->gap = s->last = 0u;
    s->fire = 0u;
    s->phase = PH_HOLD;
    pc_unlock();
    s->run = 1u;
    if (s->fulls != n) s->fire = 1u;                                 /* in the very moment */
    ends = s->ends;
    fails = s->fails;
    got = 0u;
    t0 = t = cs_now_ms();
    s->fire_ms = t0;
    int keep = screen && screen_begin(screen);
    if (cam1(MSG_START, P_START, V_START)) fails--;                  /* refused at once: the same as the report "failed" */
    while (s->on) {
        uint32_t now = cs_now_ms(), phase = s->phase;
        if (!s->fire) s->fire_ms = now;
        if (phase == PH_AFTER) {
            if (!s->full || !s->left || s->ends != ends) break;
        } else if (s->fire) {
            if (now - s->fire_ms > 150u) { pc_lock(); go_on(); pc_unlock(); }      /* no photo came that would have done it */
        } else if (!s->half) {
            break;
        } else if (now - t0 >= wait) {
            end = "TIME IS UP: PRESS HALF-WAY AGAIN";
            break;
        } else if (now - t > 500u && (s->ends != ends || (s->got == got && (s->fails != fails || now - t > 5000u)))) {
            if (++tries > 5u) { end = "PRE-CAPTURE DID NOT START"; break; }        /* the burst ended by itself, or never began */
            ends = s->ends;
            fails = s->fails;
            got = s->got;
            t = now;
            if (cam1(MSG_START, P_START, V_START)) fails--;
        } else {
            make_room();
        }
        if (now - shown >= 500u) {
            shown = now;
            if (phase == PH_HOLD) hold_text();
            else say("SAVING ", s->saved, " FROM BEFORE - ", s->late, " AFTER");
        }
        nap(10u);
    }
    pc_lock();
    if (s->fire && s->phase == PH_HOLD) go_on();                     /* pressed at the last moment */
    if (s->phase == PH_HOLD) {
        s->phase = PH_DROP;
        keep_only(0u);
    }
    pc_unlock();
    /* The end of the burst. A full press now is a new burst by hand, or this one goes on by hand: do not stop that. */
    t = cs_now_ms();
    uint32_t joined = s->fulls;                                      /* these presses went on with our burst: no other begins for them */
    uint32_t pressed = s->presses;
    for (uint32_t n = 0u, asked = 0u, over = 0u; ; nap(10u)) {
        uint32_t now = cs_now_ms();
        /* Nothing has come yet: perhaps the focus takes long, and a photo that nobody wants is still on its way. */
        uint32_t still = !end && s->on && !s->got && s->fulls == joined && s->presses == pressed ? 5000u : 1000u;
        over = s->ends != ends || (s->got == got && !s->busy && now - t > still) ? over + 1u : 0u;
        if (over >= 3u || now - t > (!s->on ? 2500u : s->busy ? 40000u : 10000u)) break;
        if (s->on && s->full) { if (n) t = now; }
        if (!n || (now - asked > 700u && !s->full)) { cam1(MSG_STOP, P_STOP, V_STOP); asked = now; n++; }
    }
    if (keep) screen_end(screen);
    pc_lock();
    s->phase = PH_OFF;
    s->fire = 0u;
    s->stray_at = joined;                                            /* our START can still bring a photo: nobody has asked for it */
    s->stray_end = cs_now_ms() + (!end && !s->got && s->fulls == n && s->ends == ends && s->fails == fails ? 5000u : 0u);
    if (s->late) s->dealt = joined;
    pc_unlock();
    s->run = 0u;
    if (end) say1(end);
    else if (s->failed) say("NOT SAVED: ", s->failed, " - CHECK THE CARD", NONE, 0);
    else if (s->saved || s->late) say("SAVED ", s->saved, " FROM BEFORE - ", s->late, " AFTER");
    else say1("NOTHING SAVED");
    cs_log(PC_LOG, "pc_done", (s->saved << 16) | s->late);
    cs_log(PC_LOG, "pc_lost", (s->failed << 24) | (s->limit << 16) | s->lost);
    return !end && s->on && s->half && (s->saved || s->late);
}

static void *pc_worker(void *arg)
{
    volatile struct pc_state *s = S;
    uint32_t presses = s->presses, quiet = 0u;
    (void)arg;
    cs_log(PC_LOG, "pc_thread", path_now());
    while (s->on) {
        if (s->presses != presses) {
            presses = s->presses;
            int again = 1;
            while (again && s->half && ready()) {
                /* Check the firmware before arming. Only the worker owns this mapping. */
                uint32_t screen = s->cfg[CFG_SCREEN] == 1u ? screen_map() : 0u;
                again = hold(screen);
                if (screen) cs_sc3(CS_NR_MUNMAP, (long)screen, 0x1000, 0);
                lab_release((uint8_t *)(uintptr_t)s->gfxeng, LAB_WHO_PRE);
            }
            quiet = 0u;
        }
        quiet = s->half ? 0u : quiet + 1u;                           /* hide the box 4 s after the button was let go */
        if (quiet == 75u) s->dealt = s->fulls;
        if (quiet == 200u) s->show = 0u;
        nap(20u);
    }
    for (uint32_t i = 0u, n = 1u; i < 300u && n; i++) {              /* photos that were thrown away and are still to come */
        n = 0u;
        for (uint32_t k = 0u; k < NP; k++) n += s->ph[k].used == DOOMED && cs_now_ms() - s->ph[k].t < 10000u;
        if (n) cs_sleep_ms(10);
    }
    cs_log(PC_LOG, "pc_thread_end", s->ends);
    __sync_synchronize();
    s->worker = 0u;
    return (void *)0;
}

/* ---------------- status box (Sony's UI thread, inside GraphicsEngine::postRender) ---------------- */

/* One value out of one of Sony's models, NONE if it is not there. The same calls as in Sony's getters (viewUnified2 +0x3d0428). */
static uint32_t model_int(const char *model, uint32_t info, uint32_t value)
{
    uint32_t list[8], v = NONE;
    if (!model) return v;
    ((void (*)(void *, uint32_t))(uintptr_t)pc_vu_api[V_LIST_CTOR])(list, 0u);
    if (((int (*)(const char *, uint32_t, void *, uint32_t))(uintptr_t)pc_vu_api[V_MODEL])(model, info, list, 0u)) {
        const uint32_t *p = ((const uint32_t *(*)(void *, uint32_t))(uintptr_t)pc_vu_api[V_FIND])(list, value);
        if (p) v = p[4];
    }
    ((void (*)(void *))(uintptr_t)pc_vu_api[V_LIST_DTOR])(list);
    return v;
}

static void ui_serve(void)
{
    volatile struct pc_state *s = S;
    if (!s->ui_ask) return;
    void *tree = ((void *(*)(void))(uintptr_t)pc_vu_api[V_TREE])();
    s->ui_mode = model_int("@M00B", I_EXP_MODE);
    s->ui_num = model_int("@M00B", I_SHUT_NUM);
    s->ui_drive = ((uint32_t (*)(void))(uintptr_t)pc_vu_api[V_DRIVE])();
    s->ui_silent = model_int(((const char *(*)(void *))(uintptr_t)pc_vu_api[V_STILL_ID])(tree), I_SILENT);
    s->ui_card = ((uint32_t (*)(uint32_t))(uintptr_t)pc_vu_api[V_CARD])(0u);
    __sync_synchronize();
    s->ui_ask = 0u;
}

typedef struct { uint8_t r, g, b, a; } gpu_color_t;
typedef struct { int16_t x, y, w, h; } gpu_rect_t;
#define CANVAS_IN_SCENE 0x404u

static void gpu_rect(void *canvas, int x, int y, int w, int h, const gpu_color_t *c)
{
    gpu_rect_t r = { (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
    ((void (*)(void *, const gpu_color_t *, const gpu_rect_t *))(uintptr_t)pc_api[A_FILLRECT])(canvas, c, &r);
}

/* Fixed display coordinates, independent of AF mode and focus position. */
static void shot_mark(void *canvas, uint32_t style)
{
    static const gpu_color_t light = { 255, 255, 255, 255 }, dark = { 0, 0, 0, 255 };
    const gpu_color_t *ink = style <= 2u ? &light : &dark;
    if (style == 1u || style == 3u) {
        gpu_rect(canvas, 3, 3, 634, 3, ink);
        gpu_rect(canvas, 3, 474, 634, 3, ink);
        gpu_rect(canvas, 3, 6, 3, 468, ink);
        gpu_rect(canvas, 634, 6, 3, 468, ink);
    } else {
        gpu_rect(canvas, 6, 6, 12, 12, ink);
        gpu_rect(canvas, 622, 6, 12, 12, ink);
        gpu_rect(canvas, 6, 462, 12, 12, ink);
        gpu_rect(canvas, 622, 462, 12, 12, ink);
    }
}

__attribute__((used, visibility("hidden"))) void pc_draw(void)
{
    volatile struct pc_state *s = S;
    if (s->magic != PC_MAGIC || !s->on) return;
    ui_serve();
    if (s->hide || !(s->show || s->run) || (s->text_ver & 1u) || !s->text[0]) return;
    void *canvas = ((void *(*)(void))(uintptr_t)pc_api[A_CANVAS])();
    if (!canvas) return;
    int in_scene = *((const volatile uint8_t *)canvas + CANVAS_IN_SCENE) & 1;
    ((void (*)(int, int, int, int))(uintptr_t)pc_api[A_SCISSOR])(0, 0, 640, 480);
    if (!in_scene) ((void (*)(const void *))(uintptr_t)pc_api[A_BEGIN])((const void *)0);
    static const gpu_color_t bg = { 0x10, 0x10, 0x14, 0xff }, fg = { 0xff, 0xff, 0xff, 0xff }, on = { 0xff, 0x8c, 0x1a, 0xff };
    uint32_t cue = s->cue;
    if (cue && s->run && s->half) shot_mark(canvas, cue);
    int n = 0;
    while (n < 43 && s->text[n]) n++;
    int w = n * 12 + 16, x = (640 - w) / 2, y = 340;                 /* one line above Shot Lab's box */
    gpu_rect(canvas, x, y, w, 26, &bg);
    gpu_rect(canvas, x, y, 4, 26, s->run ? &on : &fg);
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
    if (!in_scene) ((void (*)(void))(uintptr_t)pc_api[A_END])();
}

/* ---------------- ON / OFF (called by the loader on Sony's UI thread) ---------------- */

static const uint8_t FP_POSTRENDER[16] = { 0x90, 0xf8, 0x31, 0x32, 0xb0, 0xb5, 0x05, 0x46, 0x00, 0xaf, 0x9b, 0xb1, 0xd0, 0xf8, 0x2c, 0x32 };
static const uint8_t FP_PAINT_ASK[18]  = { 0x04, 0x4b, 0x80, 0xb5, 0x7b, 0x44, 0x00, 0xaf, 0x18, 0x78, 0x00, 0x38, 0x18, 0xbf, 0x01, 0x20, 0x80, 0xbd };
static const uint8_t FP_PAINT_DONE[18] = { 0x04, 0x4b, 0x80, 0xb5, 0x7b, 0x44, 0x00, 0xaf, 0x1a, 0x78, 0x0a, 0xb1, 0x01, 0x3a, 0x1a, 0x70, 0x80, 0xbd };
static const uint8_t FP_CAMERA[16]     = { 0xf8, 0xb5, 0x00, 0xaf, 0x10, 0x4c, 0x11, 0x4b, 0x7c, 0x44, 0xe6, 0x58, 0x33, 0x68, 0x13, 0xf0 };
static const uint8_t FP_AWAKE[16]      = { 0xb0, 0xb5, 0x82, 0xb0, 0x28, 0x4c, 0x29, 0x4b, 0x02, 0xaf, 0x7c, 0x44, 0xe3, 0x58, 0x1b, 0x78 };
static const uint8_t FP_OBJ_HANDLE[8]  = { 0x80, 0xb5, 0x00, 0xaf, 0xbd, 0xe8, 0x80, 0x40 };
static const uint8_t FP_PHOTO_OVER[16] = { 0x80, 0xb5, 0x82, 0xb0, 0x00, 0xaf, 0x04, 0x23, 0x3a, 0x46, 0x3b, 0x60, 0xdb, 0x18, 0x79, 0x60 };
static const uint8_t FP_STORE[2][12] = {                             /* the settings store, read one of them */
    { 0xf8, 0xb5, 0x00, 0xaf, 0x10, 0x4c, 0x11, 0x4b, 0x7c, 0x44, 0xe6, 0x58 },
    { 0x2d, 0xe9, 0xf0, 0x41, 0x00, 0xf5, 0x56, 0x54, 0x48, 0x34, 0x05, 0x46 },
};
static const uint8_t FP_STUB[5][12] = {                              /* jump table entries: send, copy, part, data, free */
    { 0x11, 0xc6, 0x8f, 0xe2, 0x68, 0xca, 0x8c, 0xe2, 0x48, 0xfa, 0xbc, 0xe5 },
    { 0x11, 0xc6, 0x8f, 0xe2, 0x67, 0xca, 0x8c, 0xe2, 0xdc, 0xf8, 0xbc, 0xe5 },
    { 0x11, 0xc6, 0x8f, 0xe2, 0x68, 0xca, 0x8c, 0xe2, 0xa8, 0xfd, 0xbc, 0xe5 },
    { 0x11, 0xc6, 0x8f, 0xe2, 0x6a, 0xca, 0x8c, 0xe2, 0x04, 0xfe, 0xbc, 0xe5 },
    { 0x11, 0xc6, 0x8f, 0xe2, 0x67, 0xca, 0x8c, 0xe2, 0x6c, 0xf6, 0xbc, 0xe5 },
};
static const uint8_t FP_VU[V_N][12] = {
    { 0x90, 0xb5, 0x87, 0xb0, 0x00, 0xaf, 0x38, 0x1d, 0x00, 0x21, 0x8c, 0xf5 },
    { 0x07, 0xc6, 0x8f, 0xe2, 0x88, 0xca, 0x8c, 0xe2, 0x7c, 0xf0, 0xbc, 0xe5 },
    { 0x07, 0xc6, 0x8f, 0xe2, 0x88, 0xca, 0x8c, 0xe2, 0x6c, 0xf5, 0xbc, 0xe5 },
    { 0x07, 0xc6, 0x8f, 0xe2, 0x87, 0xca, 0x8c, 0xe2, 0xd8, 0xf6, 0xbc, 0xe5 },
    { 0x07, 0xc6, 0x8f, 0xe2, 0x8a, 0xca, 0x8c, 0xe2, 0xb8, 0xfd, 0xbc, 0xe5 },
    { 0x07, 0xc6, 0x8f, 0xe2, 0x86, 0xca, 0x8c, 0xe2, 0xd4, 0xf9, 0xbc, 0xe5 },
    { 0x80, 0xb5, 0x01, 0x22, 0x00, 0xaf, 0xbd, 0xe8, 0x80, 0x40, 0xfd, 0xf7 },
    { 0xb0, 0xb5, 0x00, 0xaf, 0x04, 0x46, 0x6c, 0xf6, 0x76, 0xef, 0x01, 0x28 },
};

static int same(uint32_t fn, const uint8_t *want, int n)
{
    const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)(fn & ~1u);
    for (int i = 0; i < n; i++) if (p[i] != want[i]) return 0;
    return 1;
}

static int known(void)
{
    if (!same(pc_api[A_OBJ_HANDLE], FP_OBJ_HANDLE, 8) || !same(pc_api[A_AWAKE], FP_AWAKE, 16) ||
        !same(pc_api[A_CAMERA], FP_CAMERA, 16) || !same(pc_api[A_PHOTO_OVER], FP_PHOTO_OVER, 16) ||
        !same(pc_api[A_POSTRENDER], FP_POSTRENDER, 16) || !same(pc_api[A_PAINT_ASK], FP_PAINT_ASK, 18) ||
        !same(pc_api[A_PAINT_DONE], FP_PAINT_DONE, 18)) return 0;
    for (int i = 0; i < 5; i++) if (!same(pc_api[A_PIN_SEND + i], FP_STUB[i], 12)) return 0;
    for (int i = 0; i < 2; i++) if (!same(pc_api[A_STORE + i], FP_STORE[i], 12)) return 0;
    for (int i = 0; i < V_N; i++) if (!same(pc_vu_api[i], FP_VU[i], 12)) return 0;
    return 1;
}

/* Cached page of /dev/mem: av-cam's variables are Normal write-back memory (no O_SYNC). */
static uint32_t map_page(uint32_t pa, int writable)
{
    int fd = (int)cs_sc3(CS_NR_OPEN, (long)"/dev/mem", CS_O_RDONLY_CLOEXEC | (writable ? 2 : 0), 0);
    if (fd < 0) return 0u;
    long m = cs_sc6(CS_NR_MMAP2, 0, 0x1000, writable ? 3 : 1, 1 /* MAP_SHARED */, fd, (long)(pa >> 12));
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
    return cs_is_err(m) || !m ? 0u : (uint32_t)m;
}

/* FW 4.04 Stage_CaptureInit tests the same bit when deciding whether to mute
 * the display and whether to wait for the last live picture. This cannot
 * produce live frames during an exposure. Never change code or the guard. */
#define SCREEN_PAGE 0x0433c000u
#define KEEP_BIT 0x10u
static uint32_t screen_map(void)
{
    static const uint8_t mute[] = {
        0x00,0x23,0x5b,0x4a,0xb2,0x58,0x92,0xf8,0xb1,0x20,0x02,0xf0,0x10,0x02,0x00,0x2a,
        0x18,0xbf,0x00,0x23,0x00,0xe0,0x01,0x23,0x04,0xf5,0xc6,0x42,0x82,0xf8,0xa8,0x30,
        0x7b,0xb1,0x24,0xf0,0x8d,0xf8,0x3a,0xf6,0x83,0xff,0x03,0x68,0x5b,0x69,0x98,0x47
    };
    static const uint8_t wait[] = {
        0x02,0x46,0x07,0x46,0x3e,0x4b,0x40,0x46,0xf3,0x58,0x93,0xf8,0xb1,0x10,0x01,0xf0,
        0x10,0x01,0xd1,0xf1,0x01,0x01,0x38,0xbf,0x00,0x21,0x2c,0xf0,0x59,0xf2,0x40,0x46
    };
    uint32_t code = map_page(0x03911000u, 0), ptr = map_page(0x04758000u, 0);
    int ok = code && ptr && same(code + 0x900u, mute, sizeof mute) &&
             same(code + 0x970u, wait, sizeof wait) && rd32(ptr + 0x2acu) == 0x6433cc70u;
    if (code) cs_sc3(CS_NR_MUNMAP, (long)code, 0x1000, 0);
    if (ptr) cs_sc3(CS_NR_MUNMAP, (long)ptr, 0x1000, 0);
    uint32_t page = ok ? map_page(SCREEN_PAGE, 1) : 0u;
    if (!page) cs_log(PC_LOG, "pc_screen_skip", 1u);
    return page;
}

static void screen_end(uint32_t page)
{
    volatile uint8_t *flag = (volatile uint8_t *)(uintptr_t)(page + 0xd21u);
    uint8_t v = *flag;
    if (v & KEEP_BIT) {
        *flag = (uint8_t)(v & ~KEEP_BIT);
        __sync_synchronize();
        if (*flag & KEEP_BIT) cs_log(PC_LOG, "pc_screen_restore", *flag);
    }
}

static int screen_begin(uint32_t page)
{
    volatile uint8_t *p = (volatile uint8_t *)(uintptr_t)page;
    if (!p[0xcac] && !p[0xd21]) {
        p[0xd21] = KEEP_BIT;
        __sync_synchronize();
        if (p[0xd21] == KEEP_BIT) return 1;
        screen_end(page);
    }
    cs_log(PC_LOG, "pc_screen_skip", 2u);
    return 0;
}

static void refuse(uint32_t rec, const char *tag, uint32_t v)
{
    volatile struct pc_state *s = S;
    s->on = 0u;
    s->magic = 0u;
    if (s->gfxeng) lab_hub_unregister((uint8_t *)(uintptr_t)s->gfxeng, LAB_SLOT_PRE);
    s->gfxeng = 0u;
    cs_log(PC_LOG, tag, v);
    mod_show_err(rec, "Pre-Capture", (uint32_t)(uintptr_t)&refuse & ~1u);
}

/* rec: the loader's record of this mod, so that the MODS page can say ERR instead of ON (mod_shown.h). */
__attribute__((used)) void pc_on(int on, uint32_t rec)
{
    volatile struct pc_state *s = S;
    uint32_t tid = 0u;
    (void)on;
    s->magic = 0u;
    if (!known()) { refuse(rec, "pc_refused", pc_api[A_OBJ_HANDLE]); return; }
    uint8_t *ge = ((uint8_t *(*)(void))(uintptr_t)pc_api[A_GE_INST])();
    s->pg_path = map_page(PG_PATH, 0);
    s->cue = 0u;
    s->paint_ok = 1u;
    s->on = 1u;
    s->worker = 1u;
    __sync_synchronize();
    s->magic = PC_MAGIC;
    __sync_synchronize();
    if (!ge || !lab_hub_register(ge, LAB_SLOT_PRE, (uint32_t)(uintptr_t)&pc_draw)) { refuse(rec, "pc_nohub", (uint32_t)(uintptr_t)ge); return; }
    s->gfxeng = (uint32_t)(uintptr_t)ge;
    int rc = ((int (*)(uint32_t *, void *, void *(*)(void *), void *))(uintptr_t)pc_api[A_PTHREAD_CREATE])(&tid, (void *)0, pc_worker, (void *)0);
    if (rc) { s->worker = 0u; refuse(rec, "pc_nothread", (uint32_t)rc); return; }
    ((int (*)(uint32_t))(uintptr_t)pc_api[A_PTHREAD_DETACH])(tid);
    cs_log(PC_LOG, "pc_on", (s->pg_path ? 0x100u : 0u) | s->cfg[CFG_BEFORE]);
}

__attribute__((used)) void pc_off(int on)
{
    volatile struct pc_state *s = S;
    (void)on;
    if (s->magic != PC_MAGIC) return;
    s->on = 0u;
    __sync_synchronize();
    if (s->gfxeng) lab_hub_unregister((uint8_t *)(uintptr_t)s->gfxeng, LAB_SLOT_PRE);
    *(volatile uint8_t *)(uintptr_t)pc_api[A_PAINT_N] = 2u;          /* wipe the box off the screen */
    for (int i = 0; i < 600 && s->worker; i++) cs_sleep_ms(10);      /* the thread must be gone before the code may go */
    pc_lock();                                                       /* and Sony's camera thread must not be in the middle of it */
    s->magic = 0u;
    pc_unlock();
    cs_log(PC_LOG, s->worker ? "pc_off_busy" : "pc_off", s->ends);
    cs_sleep_ms(20);
    uint32_t a = s->pg_path;
    s->pg_path = 0u;
    if (!s->worker && a) cs_sc3(CS_NR_MUNMAP, (long)a, 0x1000, 0);
}
