/* SPDX-License-Identifier: GPL-3.0-only */
/* button_keys.c - one camera button for what the other mods can do. Sony A7 III (ILCE-7M3, firmware 4.04), SMOD v2, RAM only.
 * Built four times: Button C1, Button C2, Button C3, Button Trash (BK_N 1..4).
 *
 * What it does
 *   You pick on the MODS page what the button does (button_keys.h). Short press: the next one, or on. Held 0.6 s: off, and back
 *   on as it was. The answer stands on the live picture for 1.5 s.
 *
 * How it works
 *   bk_worker     one thread while the mod is ON. It hooks nothing: it reads Sony's own table of every button's state (as Focus
 *                 Lab does) and only stores what was asked for.
 *   bk_draw       runs on Sony's UI thread at the end of every redraw (shared hub). It takes the wish there, because that is the
 *                 thread the MODS page and the Fn menu work on: mods are switched and set through the interface of our loader
 *                 (MlUiApi: switch_mod, set_sub_val), False Color and the guides through the mailbox of the Fn tiles.
 *   looks, recipes  the worker calls the key function of Film Sims 3D / Recipe Lab, the one their own hook calls for the right
 *                 arrow key, armed for that one call only. Known by a checksum of their code; any other version is left alone.
 *
 * With the author's loader (r5 is not our interface) only what works without switching anything is offered (item 0).
 * Nothing on the card is read or written. Log: /tmp_bt/mods/button_*.log (RAM disk).
 */
#include <stdint.h>
#include "../cinema_common/cinema_sys.h"
#include "../cinema_common/lab_hub.h"
#include "../cinema_common/fnt_mbox.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"     /* only a part of it is needed here */
#include "../mod_common/mod_off_kept.h"
#pragma GCC diagnostic pop
#include "button_keys.h"
#include "button_keys_prints.h"

/* ---------------- which button: Sony's id (here only its state is read), its two Custom Key settings ---------------- */
#if BK_N == 1                                  /* C1 has two ids, both are down during one press */
#define MY_NAME  "Button C1"
#define MY_TAG   "C1"
#define MY_KEY   "1"
#define MY_OPT   "C1"
#define MY_LOG   "/tmp_bt/mods/button_c1.log"
#define MY_ID    0x150102e0u
#define MY_ID2   0x150103a0u
#define CK_PHOTO 0x1070c71u
#define CK_MOVIE 0x107199cu
#elif BK_N == 2
#define MY_NAME  "Button C2"
#define MY_TAG   "C2"
#define MY_KEY   "2"
#define MY_OPT   "C2"
#define MY_LOG   "/tmp_bt/mods/button_c2.log"
#define MY_ID    0x150103b0u
#define MY_ID2   0x150103b0u
#define CK_PHOTO 0x1070c72u
#define CK_MOVIE 0x107199fu
#elif BK_N == 3
#define MY_NAME  "Button C3"
#define MY_TAG   "C3"
#define MY_KEY   "3"
#define MY_OPT   "C3"
#define MY_LOG   "/tmp_bt/mods/button_c3.log"
#define MY_ID    0x150103e0u
#define MY_ID2   0x150103e0u
#define CK_PHOTO 0x10713c6u
#define CK_MOVIE 0x107199eu
#elif BK_N == 4                                /* Sony's menu calls it Custom Button 4 */
#define MY_NAME  "Button Trash"
#define MY_TAG   "TRASH"
#define MY_KEY   "4"
#define MY_OPT   "Trash"
#define MY_LOG   "/tmp_bt/mods/button_trash.log"
#define MY_ID    0x15010100u
#define MY_ID2   0x15010100u
#define CK_PHOTO 0x1071742u
#define CK_MOVIE 0x107199bu
#else
#error "BK_N: 1 C1, 2 C2, 3 C3, 4 Trash"
#endif
enum { K_MINE, K_MINE2, K_S1, K_S2, K_POWER, K_N };
static const uint32_t KEY_ID[K_N] = { MY_ID, MY_ID2, 0x15010020u, 0x15010030u, 0x15010010u };
#define BIT(k) (1u << (k))
#define MINE   (BIT(K_MINE) | BIT(K_MINE2))

#define X(n, id, line) BK_##id = n,
enum { BK_CHOICES(X) BK_COUNT };
#undef X
#define X(n, id, line) line "\0"
static const char LINES[] = BK_CHOICES(X);
#undef X
#define BK_ALONE 6u                            /* choices 0..5 work with any loader */

/* See button_keys.h. Volatile: a tool on the Mac changes it in the finished file. */
__attribute__((used, aligned(4))) static const volatile uint8_t FAV_BLOCK[28] = {
    'B', 'K', 'F', '1', BK_FAV_MAX, BK_FAV_VERSION, 0, 0,
    16 /* Classic Chrome */, 21 /* Classic Neg */, 14 /* Velvia */, 19 /* Eterna */, 22 /* Nostalgic Neg */, 23 /* Bleach Bypass */,
    52 /* Vision */, 53 /* Vision Teal */, 46 /* Eastman */, 26 /* GR Positive */, 43 /* Leica M8 */, 30 /* GR Hard Mono */ };

/* ---------------- firmware (button_keys_trampoline.S; moved to the live library bases by the loader) ---------------- */
enum { A_EV_CTOR, A_EV_PUSH, A_NEW, A_PTHREAD_CREATE, A_PTHREAD_DETACH, A_GE_INST, A_POSTRENDER, A_CANVAS, A_SCISSOR, A_BEGIN,
       A_END, A_FILLRECT, A_PAINT_ASK, A_PAINT_DONE, A_KEY_LOOKUP, A_MENU_OPEN, A_CAPTURE, A_CUSTOM_KEY, A_FN,
       A_EV_MGR = A_FN, A_PAINT_N, A_INPUT, A_VIEW_SLOT };
extern const uint32_t bk_api[] __attribute__((visibility("hidden")));
static const uint32_t FN_FP[A_FN] = { BK_FN_PRINTS };           /* FNV-1a over the first 28 bytes (EventManager::push: 16) */

#define EV_REPAINT      0x150701a0u   /* Sony's "a key follows" notice: nothing acts on it, but it wakes the UI loop */
#define EV_RIGHT_PRESS  0x15010092u
#define EV_RIGHT_REL    0x15010091u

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

/* ---------------- our loader's interface for mods that drive other mods (src/loader_big/mlv2.h, MlUiApi) ---------------- */
#define UI_MAGIC        0x31304955u   /* "UI01" */
#define UI_VERSION      4u
#define UI_SET_SUB_VAL  0x88u         /* int (mod, item, value): as on the MODS page; -3 = a switch is going on */
#define UI_SWITCH_MOD   0x94u         /* int (mod, 1 or 0): 1 on, 0 off, -1 it says ERR, -2 all mods are off, -3 as above */
#define UI_SIZE         0x98u
/* More of a mod's record, the same in both loaders (the rest: mod_common) */
#define REC_SUBS        0x1f4u        /* number of menu items; their values from +4 */
#define REC_VALS        0x1f8u
#define REC_ITEMS       0x204u        /* 136 bytes each: options, start value, 2 bytes, label[24], option[6][18] */

/* ---------------- Film Sims 3D and Recipe Lab, the camera-tested files of the 2026-12-22 pack ---------------- */
#define FS_NAME         "Film Sims 3D"
#define FS_CODE         158656u
#define FS_FILTER       0x301u        /* fs3d_event_filter(Event *): 1 = it was a key for the mod */
#define FS_BLOB         0x2e92u       /* the look data: 24 bytes, then 2604 per place, the name 32 bytes in */
#define FS_ENTRY        2604u
#define FS_PLACES       56u
#define FS_FIRST        16u           /* what its ON starts with */
enum { FS_MAGIC_AT, FS_ARMED, FS_SKIP, FS_IDX = 4, FS_ERR = 10, FS_IDLE = 12, FS_MODE_EVT = 14, FS_PE = 136, FS_PR_OK, FS_GFX, FS_WORDS };
#define FS_MAGIC        0x46533344u
#define RL_NAME         "Recipe Lab"
#define RL_CODE         10104u
#define RL_PUSH         0x2cdu        /* rl_event_push(EventManager *, Event *, notify): 0 = it was a key for the mod */
#define RL_LIST         0x1748u       /* 48 bytes per recipe: brand, ..., name[36] at +12 */
#define RL_LAST         76u
#define RL_BRANDS       0x25b8u       /* first recipe of each of the 12 brands */
#define RL_FIRST        11u
enum { RL_MAGIC_AT, RL_ARMED, RL_SKIP, RL_IDX = 4, RL_IDLE = 10, RL_MODE_EVT = 11, RL_PR_OK = 22, RL_GFX, RL_WORDS };
#define RL_MAGIC        0x524c4142u

/* ---------------- state ---------------- */
#define BK_MAGIC   0x314b4b42u
#define HOLD_MS    600u
#define SHOW_MS    1500u
#define NOTE_MS    3000u                /* something to read, not just the new setting */
#define HELLO_TRIES 5u
#define TEXT_N     64u
enum { W_PRESS = 1, W_HOLD, W_HELLO };                                 /* what the thread asks for */
enum { DONE = 1, JOB_LOOK, JOB_RECIPE, BUSY, LATER };                  /* what the UI thread answers */

struct bk_state {
    uint8_t  cfg[8];           /* the loader writes the choice into byte 0; the author's loader one byte per item */
    uint32_t magic, on;
    uint32_t worker;           /* 1 while the thread lives */
    uint32_t api;              /* our loader's interface, 0 = it is another loader */
    uint32_t ctx, ctx_v;       /* the loader's block with the list of mods, and its version */
    uint32_t gfxeng, lab;      /* GraphicsEngine; our second hub page */
    uint32_t pg_path, pg_rec, view_word;
    uint32_t key[K_N], keys_ms;                                        /* the buttons' records, 0 = not found */
    uint32_t down, front_ms;                                           /* held right now; when something last lay over the live view */
    uint32_t wish, answer;
    uint32_t hello;            /* say once what the button does now; how many tries are left */
    uint32_t told;             /* it has been said that another mod has the button */
    uint32_t to, at, data, fresh;                                      /* a look or recipe to choose: place, its number among the favourites */
    uint32_t fav_at;
    uint32_t event;            /* one Event of our own, used again and again */
    uint32_t msg_end, turn;
    uint32_t acts, draws, logged;
    char     text[2][TEXT_N];  /* the thread writes one while the UI thread draws the other */
};
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define S ((volatile struct bk_state *)(uintptr_t)__smod_bss)
_Static_assert(sizeof(struct bk_state) <= 512, "bk_state must fit --bss 512 (build_button_keys.py)");

static inline uint32_t rd32(uint32_t a) { return *(const volatile uint32_t *)(uintptr_t)a; }
static inline uint32_t rd16(uint32_t a) { return *(const volatile uint16_t *)(uintptr_t)a; }
static inline uint32_t rd8(uint32_t a) { return *(const volatile uint8_t *)(uintptr_t)a; }
static inline void wr32(uint32_t a, uint32_t v) { *(volatile uint32_t *)(uintptr_t)a = v; }
static volatile struct bk_shared *shared(void) { return (volatile struct bk_shared *)(uintptr_t)(S->lab + BK_TAB_SHARED); }

static void note_down(const char *tag, uint32_t v)
{
    if (S->logged < 200u) { S->logged++; cs_log(MY_LOG, tag, v); }
}

/* 1 = these bytes are there (asks the kernel, reads nothing). */
static int mapped(uint32_t p, uint32_t len)
{
    uint32_t page = p & ~0xfffu;
    return p >= 0x10000u && !(p & 3u) && p + len > p && msh_msync(page, p + len - page) == 0;
}

static uint32_t fnv(uint32_t at, uint32_t n)
{
    uint32_t h = 0x811c9dc5u;
    while (n--) h = (h ^ rd8(at++)) * 0x01000193u;
    return h;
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

/* ---------------- the message ---------------- */

static uint32_t add(char *t, uint32_t k, const char *a) { while (a && *a && k < TEXT_N - 1u) t[k++] = *a++; t[k] = 0; return k; }
static uint32_t add_num(char *t, uint32_t k, uint32_t v)               /* 0..99 */
{
    char d[3] = { 0, 0, 0 };
    uint32_t tens = 0u;
    while (v >= 10u && tens < 9u) { v -= 10u; tens++; }
    d[0] = (char)('0' + tens);
    d[1] = (char)('0' + v);
    return add(t, k, tens ? d : d + 1);
}

static void say(const char *a, const char *b, const char *c, uint32_t ms)
{
    volatile struct bk_state *s = S;
    uint32_t t = ~s->turn & 1u;
    char *to = (char *)(uintptr_t)s->text[t];
    if (!s->on) return;
    (void)add(to, add(to, add(to, 0u, a), b), c);
    __sync_synchronize();
    s->turn = t;
    s->msg_end = (cs_now_ms() + ms) | 1u;
    __sync_synchronize();
    shared()->shown = BK_N;
}
static uint32_t show(const char *a, const char *b) { say(a, b, (const char *)0, SHOW_MS); return DONE; }
static uint32_t note(const char *a, const char *b) { say(a, b, (const char *)0, NOTE_MS); return DONE; }

static const char *line_of(uint32_t choice)
{
    const char *p = LINES;
    while (choice--) while (*p++) { }
    return p;
}

/* ---------------- the loader's list of mods (UI thread: it is built again there at every opening of the MODS page) ---------------- */

static uint32_t mods(void)                                             /* how many; 0 = this is not that block any more */
{
    uint32_t b = S->ctx, v = S->ctx_v, n;
    if (rd32(b) != MOK_STATE_ID || rd32(b + 4u) != v) return 0u;
    n = rd32(b + 8u);
    return n <= MOK_REC_MAX(v) ? n : 0u;
}

static int same(uint32_t at, const char *t)                            /* 1 = this text stands there, 2 = "text: ...", a mod that refused */
{                                                                      /* its OFF and says so in its name (mod_off_kept.h) */
    while (*t) if (rd8(at++) != (uint8_t)*t++) return 0;
    return !rd8(at) ? 1 : rd8(at) == ':' ? 2 : 0;
}

static uint32_t find(const char *name, uint32_t *i)                    /* a mod's record, 0 = not loaded */
{
    uint32_t n = mods(), r = S->ctx + MOK_REC0(S->ctx_v);
    for (*i = 0u; *i < n; ++*i, r += MOK_REC_STEP(S->ctx_v))
        if (rd8(r + MSH_KIND) == 2u && same(r, name)) return r;
    return 0u;
}
static int listed_on(uint32_t r) { return rd8(r + MSH_ENABLED) != 0u; }
static int runs(uint32_t r) { return rd8(r + MSH_ENABLED) == 1u && !rd8(r + MSH_INVALID); }

static uint32_t item(uint32_t r, uint32_t k) { return r + REC_ITEMS + k * 136u; }
static uint32_t value(uint32_t r, uint32_t k) { return rd8(r + REC_VALS + k); }
static uint32_t options(uint32_t r, uint32_t k) { return rd8(item(r, k)); }
static uint32_t option(uint32_t r, uint32_t k, uint32_t v) { return item(r, k) + 28u + (v < 6u ? v : 0u) * 18u; }
static uint32_t item_by(uint32_t r, const char *label)                 /* ~0 = this mod has no such line */
{
    for (uint32_t k = 0u, n = rd8(r + REC_SUBS); k < n && k < 8u; k++) if (same(item(r, k) + 4u, label)) return k;
    return ~0u;
}
static int chosen_is(uint32_t r, const char *label, const char *opt)   /* does that line of the mod stand on this option? */
{
    uint32_t k = item_by(r, label);
    return k != ~0u && value(r, k) < options(r, k) && same(option(r, k, value(r, k)), opt);
}
static const char *words(uint32_t at) { return (const char *)(uintptr_t)at; }

static int do_switch(uint32_t i, uint32_t want)
{
    note_down("bk_switch", i << 4 | want);
    return ((int (*)(uint32_t, uint32_t))(uintptr_t)rd32(S->api + UI_SWITCH_MOD))(i, want);
}
static int do_set(uint32_t i, uint32_t k, uint32_t v)
{
    return ((int (*)(uint32_t, uint32_t, uint32_t))(uintptr_t)rd32(S->api + UI_SET_SUB_VAL))(i, k, v);
}

static uint32_t missing(const char *name) { return note(name, " IS NOT LOADED"); }

/* Switches a mod ON. 0 = it runs, otherwise what decide() answers. */
static uint32_t start(uint32_t i, uint32_t r, const char *name)
{
    int rc;
    if (recording()) return note("NOT WHILE RECORDING", (const char *)0);
    if (!S->api) { say("SWITCH ", name, " ON FIRST", NOTE_MS); return DONE; }
    if (listed_on(r) && do_switch(i, 0u) == -3) return BUSY;           /* it says ERR: OFF first, as on the MODS page */
    rc = do_switch(i, 1u);
    if (rc == -3) return BUSY;
    return rc == 1 && runs(r) ? 0u : note(name, " DID NOT START: SEE MODS");
}

static uint32_t stop(uint32_t i, const char *name)
{
    int rc = do_switch(i, 0u);
    return rc == -3 ? BUSY : rc ? note(name, " STAYS ON: SEE MODS") : show(name, ": OFF");
}

/* ---------------- what must not happen at the same time ---------------- */

/* The state words of Film Sims 3D / Recipe Lab, 0 = it is not running, or not the version whose key function is known here. */
static uint32_t looks_state(uint32_t r)
{
    uint32_t a = rd32(r + MSH_ADDR), d = a + FS_CODE;
    if (!runs(r) || rd32(r + MSH_CODE_SZ) != FS_CODE || !mapped(a, FS_CODE + 4u * FS_WORDS)) return 0u;
    if (fnv(a, FS_A_END) != FS_A_FP || fnv(a + FS_B_AT, FS_BLOB - FS_B_AT) != FS_B_FP || fnv(a + FS_C_AT, FS_CODE - FS_C_AT) != FS_C_FP) return 0u;
    return rd32(d) == FS_MAGIC && rd32(d + 4u * FS_PR_OK) && rd32(d + 4u * FS_GFX) && rd32(d + 4u * FS_IDX) <= FS_PLACES ? d : 0u;
}
static uint32_t recipes_state(uint32_t r)
{
    uint32_t a = rd32(r + MSH_ADDR), d = a + RL_CODE;
    if (!runs(r) || rd32(r + MSH_CODE_SZ) != RL_CODE || !mapped(a, RL_CODE + 4u * RL_WORDS)) return 0u;
    if (fnv(a, RL_A_END) != RL_A_FP || fnv(a + RL_B_AT, RL_CODE - RL_B_AT) != RL_B_FP) return 0u;
    return rd32(d) == RL_MAGIC && rd32(d + 4u * RL_PR_OK) && rd32(d + 4u * RL_GFX) && rd32(d + 4u * RL_IDX) <= RL_LAST ? d : 0u;
}

/* Right after ON both wait for the loader's own key and for the arrow keys. That is taken back before the long look at their code:
 * Sony's keys come on another thread, and a real press of the trash button in between would open the menu. The two words are
 * written only where ON has just put its 1 and 1 (0 if a key was quicker). */
static void disarm(uint32_t r, uint32_t size, uint32_t magic)
{
    uint32_t d = rd32(r + MSH_ADDR) + size;
    if (rd32(r + MSH_CODE_SZ) != size || rd32(d) != magic || (rd32(d + 4u * FS_ARMED) | rd32(d + 4u * FS_SKIP)) > 1u) return;
    wr32(d + 4u * FS_SKIP, 0u);
    wr32(d + 4u * FS_ARMED, 0u);
    __sync_synchronize();
}

/* One colour mod at a time: a look, a recipe or a curve that is live now, other than `mine`. A version that is not known counts. */
static const char *other_colour(uint32_t mine)
{
    uint32_t i, r, d;
    if (mine != BK_LOOK && (r = find(FS_NAME, &i)) && listed_on(r) && (!(d = looks_state(r)) || rd32(d + 4u * FS_IDX)))
        return "NOT NOW: A FILM LOOK IS ON";
    if (mine != BK_RECIPE && (r = find(RL_NAME, &i)) && listed_on(r) && (!(d = recipes_state(r)) || rd32(d + 4u * RL_IDX)))
        return "NOT NOW: A RECIPE IS ON";
    if (mine != BK_CURVE && (r = find("Arri Curves", &i)) && listed_on(r)) return "NOT NOW: ARRI CURVES IS ON";
    if ((r = find("S-Log3 Ext", &i)) && listed_on(r)) return "NOT NOW: S-LOG3 EXT IS ON";
    return (const char *)0;
}

static int pulls_focus(void)                                           /* Shot Lab in Focus pull: it keeps the lens all the time */
{
    uint32_t i, r = find("Shot Lab", &i);
    return r && runs(r) && chosen_is(r, "Mode", "Focus pull");
}

/* One of our mods is taking photos or moving the lens right now (lab_hub.h). */
static const char *lens_busy(void)
{
    uint32_t who = rd32(S->lab + LAB_OWNER_OFF);
    return !who || (who == LAB_WHO_SHOT && pulls_focus()) ? (const char *)0 : lab_busy(who);
}

/* Another mod has been given this button in its own settings: name of the mod. */
static const char *used_by(void)
{
    uint32_t i, r = find("Focus Lab", &i);
    if (r && runs(r) && (chosen_is(r, "Go button", MY_OPT) || chosen_is(r, "Step button", MY_OPT))) return "FOCUS LAB";
#if BK_N == 4
    if (in_movie() && pulls_focus()) return "SHOT LAB";
#endif
    return (const char *)0;
}

/* Shot Lab, Pre-Capture and Multi Shot all work with the shutter button: one at a time. */
static const char *other_shooter(uint32_t mine)
{
    uint32_t i, r;
    if (mine != BK_SHOT && (r = find("Shot Lab", &i)) && listed_on(r)) return "NOT NOW: SHOT LAB IS ON";
    if (mine != BK_PRE && (r = find("Pre-Capture", &i)) && listed_on(r)) return "NOT NOW: PRE-CAPTURE IS ON";
    if (mine != BK_MULTI && (r = find("Multi Shot", &i)) && listed_on(r)) return "NOT NOW: MULTI SHOT IS ON";
    return (const char *)0;
}

/* ---------------- UI thread: what a press does ---------------- */

static uint32_t fav(uint32_t k)                                        /* place number k (from 0), 0 = not a valid one */
{
    uint32_t n = FAV_BLOCK[5] == BK_FAV_VERSION ? FAV_BLOCK[4] : 0u, p = n <= BK_FAV_MAX && k < n ? FAV_BLOCK[8u + k] : 0u;
    return p <= FS_PLACES ? p : 0u;
}
static uint32_t fav_number(uint32_t place)                             /* its number in the list (from 1), 0 = none of them */
{
    uint32_t k = S->fav_at;                                            /* the same place may stand there twice */
    if (place && k && fav(k - 1u) == place) return k;
    for (k = 1u; k <= BK_FAV_MAX; k++) if (place && fav(k - 1u) == place) return k;
    return 0u;
}
static uint32_t fav_after(uint32_t k)                                  /* the next valid one after number k, 0 = the list is empty */
{
    for (uint32_t j = 0u; j < BK_FAV_MAX; j++) { k = k < BK_FAV_MAX ? k + 1u : 1u; if (fav(k - 1u)) return k; }
    return 0u;
}

static uint32_t act_look(uint32_t w, uint32_t c)
{
    volatile struct bk_state *s = S;
    volatile struct bk_shared *h = shared();
    uint32_t i, r = find(FS_NAME, &i), d = 0u, now = 0u, to, at = 0u, rc;
    const char *why;
    if (!r) return missing(FS_NAME);
    if (c == BK_FAV && !fav_after(0u)) return note("NO FAVOURITE LOOKS SET", (const char *)0);
    if (runs(r)) {
        d = looks_state(r);
        if (!d) return note(FS_NAME, ": VERSION NOT KNOWN");
        now = rd32(d + 4u * FS_IDX);
    }
    s->fresh = 0u;
    if (now && w == W_HOLD) { h->look = now; to = 0u; }
    else {
        why = other_colour(BK_LOOK);
        if (!why) why = lens_busy();
        if (why) return note(why, (const char *)0);
        if (now && c == BK_LOOK) to = now < FS_PLACES ? now + 1u : 1u;
        else if (now && c == BK_LOOK_BACK) to = now > 1u ? now - 1u : FS_PLACES;
        else if (now) { at = fav_after(fav_number(now)); to = fav(at - 1u); }
        else {                                                         /* on again as it was */
            to = h->look - 1u < FS_PLACES ? h->look : 0u;
            if (c == BK_FAV) { at = to ? fav_number(to) : fav_after(0u); if (!to) to = fav(at - 1u); }
            else if (!to) to = FS_FIRST;
        }
        if (!d) {
            if ((rc = start(i, r, FS_NAME))) return rc;
            disarm(r, FS_CODE, FS_MAGIC);                              /* its own arrow keys: off, the button does it */
            d = looks_state(r);
            if (!d) { (void)do_switch(i, 0u); return note(FS_NAME, ": VERSION NOT KNOWN"); }
            s->fresh = 1u;
        }
    }
    s->to = to;
    s->at = at;
    s->data = d;
    return JOB_LOOK;
}

static uint32_t act_recipe(uint32_t w, uint32_t c)
{
    volatile struct bk_state *s = S;
    volatile struct bk_shared *h = shared();
    uint32_t i, r = find(RL_NAME, &i), d = 0u, now = 0u, to, rc;
    const char *why;
    if (!r) return missing(RL_NAME);
    if (runs(r)) {
        d = recipes_state(r);
        if (!d) return note(RL_NAME, ": VERSION NOT KNOWN");
        now = rd32(d + 4u * RL_IDX);
    }
    s->fresh = 0u;
    if (now && w == W_HOLD) { h->recipe = now; to = 0u; }
    else {
        why = other_colour(BK_RECIPE);
        if (!why) why = lens_busy();
        if (why) return note(why, (const char *)0);
        if (!now) to = h->recipe - 1u < RL_LAST ? h->recipe : RL_FIRST;
        else if (c == BK_RECIPE) to = now < RL_LAST ? now + 1u : 1u;
        else {                                                         /* the first recipe of the next brand */
            to = 1u;
            for (uint32_t b = 0u; b < 12u && to == 1u; b++) {
                uint32_t first = rd8(d - RL_CODE + RL_BRANDS + b);
                if (first > now && first <= RL_LAST) to = first;
            }
        }
        if (!d) {
            if ((rc = start(i, r, RL_NAME))) return rc;
            disarm(r, RL_CODE, RL_MAGIC);
            d = recipes_state(r);
            if (!d) { (void)do_switch(i, 0u); return note(RL_NAME, ": VERSION NOT KNOWN"); }
            s->fresh = 1u;
        }
    }
    s->to = to;
    s->data = d;
    return JOB_RECIPE;
}

/* The two functions a mod has left in the mailbox of the Fn tiles, if they lie in that mod. -1 = not there: the mod is OFF. */
static int tile(uint32_t k, uint32_t r, int set, int v)
{
    volatile struct pr_hub *hub = pr_hub_find((uint8_t *)(uintptr_t)S->gfxeng);
    uint32_t m = (uint32_t)(uintptr_t)hub + FNT_MBOX_OFF, a = rd32(r + MSH_ADDR), n = rd32(r + MSH_CODE_SZ), get, put;
    if (!hub || rd32(m) != FNT_MBOX_MAGIC || !runs(r)) return -1;
    get = rd32(m + 8u + 8u * k);
    put = rd32(m + 12u + 8u * k);
    if (!(get & put & 1u) || get - a >= n || put - a >= n) return -1;
    return ((int (*)(int))(uintptr_t)(set ? put : get))(v);
}

static uint32_t act_false_color(uint32_t w)
{
    volatile struct bk_shared *h = shared();
    uint32_t i, r = find("False Color", &i), n, rc, last;
    int v, to;
    if (!r) return missing("False Color");
    n = options(r, 0u);
    v = tile(FNT_TILE_FC, r, 0, 0);
    if (n < 2u || n > 6u) return note("False Color", ": VERSION NOT KNOWN");
    last = h->palette - 1u < n - 1u ? h->palette : value(r, 0u) - 1u < n - 1u ? value(r, 0u) : 1u;
    if (v < 0) {
        if (runs(r)) return note("False Color", ": VERSION NOT KNOWN");
        if ((rc = start(i, r, "False Color"))) return rc;
        v = tile(FNT_TILE_FC, r, 0, 0);
        if (v < 0) return note("False Color", " DID NOT START: SEE MODS");
        to = v ? v : (int)last;
    } else if (!v) to = (int)last;
    else to = w == W_HOLD ? ((uint32_t)v + 1u < n ? v + 1 : 1) : 0;    /* held: the next palette */
    if (to != v && tile(FNT_TILE_FC, r, 1, to) != 1) return note("FALSE COLOR: NOT NOW", (const char *)0);
    if (to) h->palette = (uint32_t)to;
    return show("FALSE COLOR: ", words(option(r, 0u, (uint32_t)to)));
}

static const char *guide_name(int v)
{
    const char *p = "OFF\0" "1:1\0" "4:5\0" "9:16\0" "16:9 + 9:16\0" "16:9 + 4:5\0" "16:9 + 1:1\0" "4:3\0" "13:9\0" "14:9\0" "15:9\0"
                    "1.66:1\0" "1.85:1\0" "2.35:1\0" "ON\0";
    while (v-- > 0) while (*p++) { }
    return p;
}

static uint32_t act_guides(uint32_t w, uint32_t c)
{
    volatile struct bk_shared *h = shared();
    uint32_t i, r = find("Cinema HUD", &i), k = c == BK_GRID ? FNT_TILE_GRID : FNT_TILE_GUIDES, rc;
    int fresh = 0, v, to;
    if (!r) return missing("Cinema HUD");
    if (!in_movie()) return note(c == BK_GRID ? "GRID" : "GUIDES", ": MOVIE MODE ONLY");
    v = tile(k, r, 0, 0);
    if (v < 0) {
        if (runs(r)) return note("Cinema HUD", ": VERSION NOT KNOWN");
        if ((rc = start(i, r, "Cinema HUD"))) return rc;
        v = tile(k, r, 0, 0);
        if (v < 0) return note("Cinema HUD", " DID NOT START: SEE MODS");
        fresh = 1;
    }
    if (c == BK_GRID) to = fresh || !v;
    else if (v) to = fresh ? v : w == W_HOLD ? 0 : v < 13 ? v + 1 : 1;
    else to = h->guide - 1u < 13u ? (int)h->guide : 1;
    if (v && !to) h->guide = c == BK_GRID ? h->guide : (uint32_t)v;
    if (to != v && tile(k, r, 1, to) != 1) {                           /* an older Cinema HUD has fewer guides: from the start */
        if (to < 2 || tile(k, r, 1, 1) != 1) return note(c == BK_GRID ? "GRID" : "GUIDES", ": NOT NOW");
        to = 1;
    }
    if (c == BK_GRID) return show("GRID: ", guide_name(to ? 14 : 0));
    if (to) h->guide = (uint32_t)to;
    return show("GUIDES: ", guide_name(to));
}

static uint32_t act_curve(uint32_t w)
{
    uint32_t i, r = find("Arri Curves", &i), n, v, rc;
    const char *why;
    if (!r) return missing("Arri Curves");
    n = rd8(r + REC_SUBS) ? options(r, 0u) : 0u;                       /* the author's own version has no second curve */
    if (runs(r) && (w == W_HOLD || n < 2u)) return stop(i, "Arri Curves");
    why = other_colour(BK_CURVE);
    if (!why) why = lens_busy();
    if (why) return note(why, (const char *)0);
    if (runs(r)) {
        v = value(r, 0u) + 1u;
        if (do_set(i, 0u, v < n ? v : 0u) == -3) return BUSY;
        if (!runs(r)) return note("Arri Curves", " DID NOT START: SEE MODS");
    } else if ((rc = start(i, r, "Arri Curves"))) return rc;
    return n < 2u ? show("Arri Curves", ": ON") : show("CURVE: ", words(option(r, 0u, value(r, 0u))));
}

static uint32_t act_shot(uint32_t w)
{
    uint32_t i, r = find("Shot Lab", &i), k, n, v, to, pull = ~0u, was_on, rc;
    const char *why;
    if (!r) return missing("Shot Lab");
    k = item_by(r, "Mode");
    if (k == ~0u) return note("Shot Lab", ": VERSION NOT KNOWN");
    why = lens_busy();
    was_on = (uint32_t)runs(r);
    if (!why && was_on && w == W_HOLD) return stop(i, "Shot Lab");
    if (!why && !was_on) why = other_shooter(BK_SHOT);
    if (why) return note(why, (const char *)0);
    n = options(r, k);
    v = to = value(r, k);
    for (uint32_t o = 0u; o < n; o++) if (same(option(r, k, o), "Focus pull")) pull = o;
    if (in_movie()) { if (pull < n) to = pull; }                       /* the only mode for videos, and for nothing else */
    else if (was_on || v == pull) {
        to = v + 1u < n ? v + 1u : 0u;
        if (to == pull) to = to + 1u < n ? to + 1u : 0u;
    }
    if (to != v && do_set(i, k, to) == -3) return BUSY;                /* before ON: it starts in the right mode */
    if (!was_on && (rc = start(i, r, "Shot Lab"))) return rc;
    return show("SHOT LAB: ", words(option(r, k, value(r, k))));
}

/* ON and OFF, nothing else: Frame Lab, Expo Lab, Focus Lab, Pre-Capture, Multi Shot. */
static uint32_t act_mod(uint32_t c, const char *name)
{
    uint32_t i, r = find(name, &i), rc;
    const char *why = c == BK_FRAME || c == BK_EXPO ? (const char *)0 : lens_busy();
    if (!r) return missing(name);
    if (why) return note(why, (const char *)0);
    if (runs(r) || (listed_on(r) && same(r, name) == 2)) return stop(i, name);
    if (c == BK_PRE || c == BK_MULTI) {
        if (in_movie()) return note(name, ": PHOTO MODE ONLY");
        why = other_shooter(c);
        if (why) return note(why, (const char *)0);
    }
    if ((rc = start(i, r, name))) return rc;
    return show(name, ": ON");
}

static uint32_t choice_now(void)
{
    uint32_t c = S->cfg[0];
    return c < (S->api ? (uint32_t)BK_COUNT : BK_ALONE) ? c : BK_OFF;
}

/* w: 1 a short press, 2 the button is held, 3 just say what it does. */
static uint32_t decide(uint32_t w)
{
    volatile struct bk_state *s = S;
    const char *none = (const char *)0, *who;
    uint32_t c = choice_now();
    s->acts++;
    if (!c) return note(!s->api && (s->cfg[1] | s->cfg[2]) ? "THAT LINE NEEDS THE NEW LOADER" : "CHOOSE WHAT IT DOES IN MODS", none);
    if (((uint32_t (*)(uint32_t, uint32_t, uint32_t))(uintptr_t)bk_api[A_CUSTOM_KEY])(0u, CK_PHOTO, CK_MOVIE) & 0xffu)
        return note("SONY MENU: SET CUSTOM BUTTON " MY_KEY " TO NOT SET", none);
    who = used_by();
    if (who) {
        if (s->told) return DONE;
        s->told = 1u;
        return note("IS USED BY ", who);
    }
    s->told = 0u;
    if (w == W_HELLO && (c == BK_RECIPE || c == BK_BRAND)) {           /* a recipe writes Sony's own settings, and they stay */
        say("IS NOW: ", line_of(c), " (CHANGES COLOUR SETTINGS)", NOTE_MS);
        return DONE;
    }
    if (w == W_HELLO) return show("IS NOW: ", line_of(c));
    if (recording()) {                                                 /* only what is drawn on the screen and nowhere else */
        if (c != BK_FC && c != BK_GUIDES && c != BK_GRID) return note("NOT WHILE RECORDING", none);
    } else if (((uint32_t (*)(void))(uintptr_t)bk_api[A_CAPTURE])()) return LATER;
    if (c == BK_FAV || c == BK_LOOK || c == BK_LOOK_BACK) return act_look(w, c);
    if (c == BK_RECIPE || c == BK_BRAND) return act_recipe(w, c);
    if (c == BK_FC) return act_false_color(w);
    if (c == BK_GUIDES || c == BK_GRID) return act_guides(w, c);
    if (c == BK_CURVE) return act_curve(w);
    if (c == BK_SHOT) return act_shot(w);
    return act_mod(c, c == BK_FRAME ? "Frame Lab" : c == BK_EXPO ? "Expo Lab" : c == BK_FOCUS ? "Focus Lab" : c == BK_PRE ? "Pre-Capture" : "Multi Shot");
}

/* ---------------- UI thread: drawing ---------------- */

typedef struct { uint8_t r, g, b, a; } gpu_color_t;
typedef struct { int16_t x, y, w, h; } gpu_rect_t;
#define CANVAS_IN_SCENE 0x404u

static void gpu_rect(void *canvas, int x, int y, int w, int h, const gpu_color_t *c)
{
    gpu_rect_t r = { (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
    ((void (*)(void *, const gpu_color_t *, const gpu_rect_t *))(uintptr_t)bk_api[A_FILLRECT])(canvas, c, &r);
}

/* The 5 x 7 block font of Focus Lab, plus the signs in the names of looks and recipes. */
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
    { R(2,1,1,5), R(0,3,2,1), R(3,3,2,1) },                                          /* +, and & as in B&W */
};

static int glyph(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    return c == '-' ? 36 : c == '.' ? 37 : c == ':' ? 38 : c == '/' ? 39 : c == '(' ? 40 : c == ')' ? 41 : c == '+' || c == '&' ? 42 : -1;
}
static int advance(char c) { return c == '.' || c == ':' || c == '(' || c == ')' ? 3 : c == ' ' || c == 'I' || c == 'i' ? 4 : 6; }

static int width(const char *t, int k)
{
    int w = 0;
    while (*t) w += advance(*t++) * k;
    return w;
}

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
    static const gpu_color_t bg = { 0x10, 0x10, 0x14, 0xff }, fg = { 0xff, 0xff, 0xff, 0xff }, hot = { 0xff, 0x8c, 0x1a, 0xff };
    int name = width(MY_TAG, 2), w = 12 + name + 10 + width(t, 2) + 10, x;
    if (w > 636) w = 636;
    x = (640 - w) >> 1;
    gpu_rect(canvas, x, BOX_Y, w, BOX_H, &bg);
    gpu_rect(canvas, x, BOX_Y, 4, BOX_H, &hot);
    put(canvas, MY_TAG, x + 12, BOX_Y + 8, 640, &hot);
    put(canvas, t, x + 12 + name + 10, BOX_Y + 8, x + w - 4, &fg);
}

/* Called by the shared hub at the end of every redraw, inside GraphicsEngine::postRender. */
__attribute__((used, visibility("hidden"))) void bk_draw(void)
{
    volatile struct bk_state *s = S;
    if (s->magic != BK_MAGIC || !s->on || !front()) return;
    uint32_t w = s->wish;
    if (w && __sync_bool_compare_and_swap(&s->wish, w, 0u)) {
        uint32_t a = decide(w);
        __sync_synchronize();
        s->answer = a;
        if (!s->on) return;                                            /* the loader has switched everything OFF in there */
    }
    if (!s->msg_end || shared()->shown != BK_N) return;
    void *canvas = ((void *(*)(void))(uintptr_t)bk_api[A_CANVAS])();
    if (!canvas) return;
    int in_scene = *((const volatile uint8_t *)canvas + CANVAS_IN_SCENE) & 1;
    ((void (*)(int, int, int, int))(uintptr_t)bk_api[A_SCISSOR])(0, 0, 640, 480);
    if (!in_scene) ((void (*)(const void *))(uintptr_t)bk_api[A_BEGIN])((const void *)0);
    draw_box(canvas, (const char *)(uintptr_t)s->text[s->turn & 1u]);
    if (!in_scene) ((void (*)(void))(uintptr_t)bk_api[A_END])();
    s->draws++;
}

/* ---------------- the thread: buttons ---------------- */

/* Sony's button table: instance -> list of listeners -> the one of kind 3 -> records of 0x44 bytes, id at +4, state at
 * +0x14 (1 = down). The way InfraInput::GetEventStatus walks it. */
static void find_keys(void)
{
    volatile struct bk_state *s = S;
    uint32_t in = rd32(bk_api[A_INPUT]), n;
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

static uint32_t look(void)
{
    volatile struct bk_state *s = S;
    uint32_t now = cs_now_ms(), down = 0u, lost = 0u;
    for (int k = 0; k < K_N; k++) {
        uint32_t r = s->key[k];
        if (!r || rd32(r + 4u) != KEY_ID[k]) lost = 1u;
        else if (rd32(r + 0x14u) == 1u) down |= BIT(k);
    }
    if (lost && now - s->keys_ms > 2000u) { s->keys_ms = now; find_keys(); }
    s->down = down;
    if (!front()) s->front_ms = now;
    return now;
}

static void post_event(uint32_t id)
{
    uint32_t mgr = rd32(bk_api[A_EV_MGR]);
    void *ev = mgr ? ((void *(*)(uint32_t))(uintptr_t)bk_api[A_NEW])(0x10u) : (void *)0;
    if (!ev) return;
    ((void (*)(void *, uint32_t, uint32_t, uint32_t))(uintptr_t)bk_api[A_EV_CTOR])(ev, id, 4u, 1u);
    ((void (*)(uint32_t, void *, uint32_t))(uintptr_t)bk_api[A_EV_PUSH])(mgr, ev, 1u);
}

/* Have Sony repaint the whole screen, both buffers: its own counter "full repaints to do", then something that wakes the
 * UI loop (Focus Lab does the same). */
static void repaint(void)
{
    volatile uint8_t *n = (volatile uint8_t *)(uintptr_t)bk_api[A_PAINT_N];
    if (*n < 2u) *n = 2u;
    post_event(EV_REPAINT);
}

/* Gives the UI thread something to do and waits for its answer; 0 = nobody took it (something opened over the live view).
 * The push is over before the wish stands there: the UI thread may switch Recipe Lab, which hooks that very function. */
static uint32_t ask(uint32_t w)
{
    volatile struct bk_state *s = S;
    uint32_t t0 = cs_now_ms(), a;
    s->answer = 0u;
    while (s->on && cs_now_ms() - t0 < SHOW_MS && front()) {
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

/* ---------------- the thread: looks and recipes ---------------- */

static char *name_at(char *t, uint32_t k, uint32_t e, uint32_t n)      /* "ClassicChrome" -> "Classic Chrome", "GR_Vivid" -> "GR Vivid" */
{
    uint32_t was = ' ';
    for (uint32_t i = 0u; i < n && k < TEXT_N - 2u; i++) {
        uint32_t c = rd8(e + i);
        if (c < ' ' || c > 'z') break;
        if (c == '_') c = ' ';
        if (was >= 'a' && c >= 'A' && c <= 'Z') t[k++] = ' ';
        t[k++] = (char)c;
        was = c;
    }
    t[k] = 0;
    return t;
}

/* Film Sims 3D chooses the look itself, from its place before that one and one press of the right arrow key. */
static void look_job(void)
{
    volatile struct bk_state *s = S;
    uint32_t d = s->data, code = d - FS_CODE, to = s->to, idx = d + 4u * FS_IDX, was = rd32(idx), ok = s->fresh && was == to, k, err;
    uint32_t ev[4];
    char t[TEXT_N];
    for (int i = 0; i < 2 && !ok; i++) {
        if (!s->on || !front()) { wr32(idx, was); return; }
        ev[0] = ev[3] = 0u;
        ev[1] = EV_RIGHT_PRESS;
        ev[2] = 0x0104u;
        wr32(idx, to ? to - 1u : FS_PLACES);
        wr32(d + 4u * FS_SKIP, 0u);
        wr32(d + 4u * FS_IDLE, 0u);
        wr32(d + 4u * FS_MODE_EVT, 0u);
        __sync_synchronize();
        wr32(d + 4u * FS_ARMED, 1u);
        __sync_synchronize();
        ok = ((uint32_t (*)(void *))(uintptr_t)(code + FS_FILTER))(ev) == 1u && rd32(idx) == to;
        __sync_synchronize();
        wr32(d + 4u * FS_ARMED, 0u);                                   /* never left armed: a turn of the mode dial while armed */
        wr32(d + 4u * FS_SKIP, 0u);                                    /* restarted a real camera (its own notes) */
        __sync_synchronize();
    }
    err = rd32(d + 4u * FS_ERR);
    note_down("bk_look", ok << 16 | err << 8 | to);
    if (!ok) { wr32(idx, was); (void)note("FILM LOOK: PRESS AGAIN", (const char *)0); return; }
    if (err) { k = add(t, 0u, "FILM LOOK REFUSED: ERROR "); (void)add_num(t, k, err < 100u ? err : 99u); (void)note(t, (const char *)0); return; }
    if (to && rd32(d + 4u * FS_PE)) { (void)note("NOT WITH A PICTURE EFFECT RECIPE", (const char *)0); return; }
    if (!to) { (void)show("LOOK: OFF", (const char *)0); return; }
    shared()->look = to;
    if (s->at) s->fav_at = s->at;
    k = add(t, 0u, s->at ? "FAVOURITE " : "LOOK ");
    k = add_num(t, k, s->at ? s->at : to);
    k = add(t, k, "/");
    k = add_num(t, k, s->at ? FAV_BLOCK[4] : FS_PLACES);
    k = add(t, k, ": ");
    (void)show(name_at(t, k, code + FS_BLOB + 24u + (to - 1u) * FS_ENTRY + 32u, 24u), (const char *)0);
}

/* The same with Recipe Lab. It gets a real Event, because one it does not want goes on to Sony. */
static void recipe_job(void)
{
    volatile struct bk_state *s = S;
    uint32_t d = s->data, code = d - RL_CODE, to = s->to, idx = d + 4u * RL_IDX, was = rd32(idx), ok = s->fresh && was == to, k;
    uint32_t mgr = rd32(bk_api[A_EV_MGR]), before = to ? to - 1u : RL_LAST;
    char t[TEXT_N];
    for (int i = 0; i < 2 && !ok && mgr; i++) {
        if (!s->on || !front()) { wr32(idx, was); return; }
        if (!s->event) s->event = (uint32_t)(uintptr_t)((void *(*)(uint32_t))(uintptr_t)bk_api[A_NEW])(0x10u);
        if (!s->event) break;
        ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t))(uintptr_t)bk_api[A_EV_CTOR])(s->event, EV_RIGHT_PRESS, 4u, 1u);
        wr32(idx, before);
        wr32(d + 4u * RL_SKIP, 0u);
        wr32(d + 4u * RL_IDLE, 0u);
        wr32(d + 4u * RL_MODE_EVT, 0u);
        __sync_synchronize();
        wr32(d + 4u * RL_ARMED, 1u);
        __sync_synchronize();
        (void)((uint32_t (*)(uint32_t, uint32_t, uint32_t))(uintptr_t)(code + RL_PUSH))(mgr, s->event, 1u);
        __sync_synchronize();
        wr32(d + 4u * RL_ARMED, 0u);
        wr32(d + 4u * RL_SKIP, 0u);
        __sync_synchronize();
        ok = rd32(idx) == to;
        if (rd32(idx) == before) {                                     /* it went on to Sony after all: gone, and its release must follow */
            s->event = 0u;
            post_event(EV_RIGHT_REL);
        }
    }
    note_down("bk_recipe", ok << 16 | to);
    if (!ok) { wr32(idx, was); (void)note("RECIPE: PRESS AGAIN", (const char *)0); return; }
    if (!to) { (void)show("RECIPE OFF: FACTORY COLOURS", (const char *)0); return; }          /* not the owner's own settings */
    shared()->recipe = to;
    k = add(t, 0u, "RECIPE ");
    k = add_num(t, k, to);
    k = add(t, k, "/");
    k = add_num(t, k, RL_LAST);
    k = add(t, k, ": ");
    (void)show(name_at(t, k, code + RL_LIST + 48u * to + 12u, 36u), (const char *)0);
}

/* ---------------- the thread: one press ---------------- */

/* Only one of the four buttons works at a time. */
static int take_turn(void)
{
    volatile struct bk_shared *h = shared();
    uint32_t now = cs_now_ms(), who = h->busy;
    if (who && now - h->busy_ms < 10000u) return 0;
    if (!__sync_bool_compare_and_swap(&h->busy, who, (uint32_t)BK_N)) return 0;
    h->busy_ms = now;
    return 1;
}

static uint32_t act(uint32_t w)                                        /* 0 = the UI thread never got to it */
{
    volatile struct bk_state *s = S;
    uint32_t a = 0u, start = cs_now_ms();
    if (!take_turn()) return 0u;
    for (int busy = 0; s->on;) {
        a = ask(w);
        if (a == BUSY && busy++ < 5) cs_sleep_ms(60);
        else if (a == LATER && cs_now_ms() - start < 2500u) cs_sleep_ms(100);
        else break;
    }
    if (a == BUSY) (void)note("BUSY: PRESS AGAIN", (const char *)0);
    if (a == LATER) (void)note("NOT WHILE A PHOTO IS TAKEN", (const char *)0);
    if (a == JOB_LOOK) look_job();
    if (a == JOB_RECIPE) recipe_job();
    note_down("bk_act", (uint32_t)s->cfg[0] << 16 | w << 8 | a);
    (void)__sync_bool_compare_and_swap(&shared()->busy, (uint32_t)BK_N, 0u);
    if (a) repaint();
    return a;
}

static void *bk_worker(void *arg)
{
    volatile struct bk_state *s = S;
    uint32_t was, since = 0u, used = 1u;                               /* a button that is held at ON does nothing */
    (void)arg;
    find_keys();
    (void)look();
    was = s->down & MINE;
    note_down("bk_keys", (s->key[K_MINE] != 0u) | (s->key[K_MINE2] != 0u) << 1 | (s->key[K_S1] != 0u) << 2 | (s->key[K_S2] != 0u) << 3 |
                         (s->key[K_POWER] != 0u) << 4);
    while (s->on) {
        uint32_t now = look(), d = s->down & MINE, others = s->down & ~MINE, clear = now - s->front_ms >= 200u, box = shared()->shown;
        if (d && !was) { since = now; used = 0u; }
        if (d && (others || !clear)) used = 1u;                        /* a photo, or something opened: this press is over */
        if (d && !used && now - since >= HOLD_MS) { used = 1u; (void)act(W_HOLD); }
        else if (!d && was && !used) (void)act(W_PRESS);
        else if (!d && s->hello && !others && now - s->front_ms >= 400u && (!box || box == BK_N) && !shared()->busy)
            s->hello = act(W_HELLO) ? 0u : s->hello - 1u;
        was = d;
        now = cs_now_ms();
        if (s->msg_end && (int32_t)(now - s->msg_end) >= 0) {
            s->msg_end = 0u;
            __sync_synchronize();
            if (__sync_bool_compare_and_swap(&shared()->shown, (uint32_t)BK_N, 0u)) repaint();
        }
        cs_sleep_ms(20);
    }
    __sync_synchronize();
    s->worker = 0u;
    return (void *)0;
}

/* ---------------- ON / OFF (called by the loader on Sony's UI thread) ---------------- */

/* 0 = all as in 4.04, otherwise the number (from 1) of the first function that is not. */
static uint32_t stock(void)
{
    for (uint32_t i = 0u; i < A_FN; i++) {
        uint32_t fn = bk_api[i] & ~1u, w = rd32(fn & ~3u);
        if (i != A_EV_PUSH) {
            if (fnv(fn, 28u) != FN_FP[i]) return i + 1u;
            continue;
        }
        if (fnv(fn, 16u) == FN_FP[i]) continue;
        /* Recipe Lab listens in at this one while it is ON: the loader's jump stands in front, the rest is Sony's. */
        if (w == 0xf004f8dfu && rd32(fn + 4u) == 0xbf00bf00u && rd32(fn + 12u) == 0x4616460du) continue;
        if ((w & 0xd000f800u) == 0x9000f000u && fnv(fn + 4u, 12u) == BK_PUSH_TAIL) continue;
        return i + 1u;
    }
    return 0u;
}

/* Cached read-only page of /dev/mem: av-cam's variables are Normal write-back memory (no O_SYNC). */
static uint32_t map_page(uint32_t pa)
{
    int fd = (int)cs_sc3(CS_NR_OPEN, (long)"/dev/mem", CS_O_RDONLY_CLOEXEC, 0);
    if (fd < 0) return 0u;
    long m = cs_sc6(CS_NR_MMAP2, 0, 0x1000, 1 /* PROT_READ */, 1 /* MAP_SHARED */, fd, (long)(pa >> 12));
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
    return cs_is_err(m) || !m ? 0u : (uint32_t)m;
}
static void unmap_page(uint32_t va) { if (va) cs_sc3(CS_NR_MUNMAP, (long)va, 0x1000, 0); }
static void unmap_all(void)
{
    volatile struct bk_state *s = S;
    uint32_t a = s->pg_path, b = s->pg_rec;
    s->pg_path = s->pg_rec = 0u;
    __sync_synchronize();
    unmap_page(a);
    unmap_page(b);
}

static int core_is_404(void)
{
    uint32_t m = map_page(PG_CODE);
    int ok = m != 0u;
    for (uint32_t i = 0u; m && i < sizeof(FP_CORE); i++) if (rd8(m + CODE_AT + i) != FP_CORE[i]) ok = 0;
    unmap_page(m);
    return ok;
}

/* The loader's block, from this mod's record in it (mod_off_kept.h knows the two loaders there are). */
static int find_block(uint32_t rec)
{
    for (uint32_t w = 0u; w < 2u; w++) {
        uint32_t v = w ? MOK_LAB : MOK_V4, max = MOK_REC_MAX(v), b = rec - MOK_REC0(v);
        for (uint32_t i = 0u; i < max && b <= rec; i++, b -= MOK_REC_STEP(v)) {
            if ((b & 0xfffu) || !mapped(b, MOK_STATE_SZ(v))) continue;
            if (rd32(b) != MOK_STATE_ID || rd32(b + 4u) != v || i >= rd32(b + 8u) || rd32(b + 8u) > max) continue;
            S->ctx = b;
            S->ctx_v = v;
            return 1;
        }
    }
    return 0;
}

/* r5 at ON: our loader's interface, or whatever the author's loader had in it. */
static uint32_t interface(uint32_t p)
{
    if (!mapped(p, UI_SIZE) || rd32(p) != UI_MAGIC || rd32(p + UI_VERSION) < 2u) return 0u;
    return rd32(p + UI_SET_SUB_VAL) & rd32(p + UI_SWITCH_MOD) & 1u ? p : 0u;
}

/* A place for this mod's overlay (button_keys.h). 1 = the hub calls bk_draw from now on. */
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
    wr32(page + BK_TAB_WORDS + 4u * (BK_N - 1u), (uint32_t)(uintptr_t)&bk_draw);
    __sync_synchronize();
    *(volatile uint8_t *)(ge + PR_GFXENG_EN_OFF) = 1u;
    return 1;
}
static void place_off(void)
{
    wr32(S->lab + BK_TAB_WORDS + 4u * (BK_N - 1u), 0u);
    __sync_synchronize();
    pr_nap_20ms();                                                     /* a redraw that is in bk_draw right now ends */
}

static void bk_on(uint32_t rec, uint32_t api)
{
    volatile struct bk_state *s = S;
    uint32_t why, tid = 0u;
    uint8_t *ge = (uint8_t *)0;
    s->magic = 0u;
    why = stock();
    if (!why && !core_is_404()) why = 0x40u;
    if (!why) {
        s->pg_path = map_page(PG_PATH);
        s->pg_rec = map_page(PG_REC);
        s->view_word = rd32(bk_api[A_VIEW_SLOT]);
        if (!s->pg_path || !s->pg_rec) why = 0x41u;
        else if (!mapped(s->view_word, 0x24u)) why = 0x42u;
        else if (!find_block(rec)) why = 0x43u;
    }
    if (!why) {
        s->api = s->ctx_v == MOK_LAB ? interface(api) : 0u;
        s->on = s->worker = 1u;
        s->hello = HELLO_TRIES;
        s->front_ms = s->keys_ms = cs_now_ms();
        ge = ((uint8_t *(*)(void))(uintptr_t)bk_api[A_GE_INST])();
        s->gfxeng = (uint32_t)(uintptr_t)ge;
        s->magic = BK_MAGIC;
        __sync_synchronize();
        if (!ge || !place_on(ge)) why = 0x44u;
    }
    if (!why) {
        if (((int (*)(uint32_t *, void *, void *(*)(void *), void *))(uintptr_t)bk_api[A_PTHREAD_CREATE])(&tid, (void *)0, bk_worker, (void *)0)) {
            why = 0x45u;
            place_off();
        } else ((int (*)(uint32_t))(uintptr_t)bk_api[A_PTHREAD_DETACH])(tid);
    }
    if (why) {                                                         /* the MODS page says ERR, and the name says why */
        s->on = s->worker = s->magic = 0u;
        unmap_all();
        cs_log(MY_LOG, "bk_refused", why);
        if (mod_show_err(rec, MY_NAME, (uint32_t)(uintptr_t)&bk_draw))
            mok_name(rec, why == 0x43u ? MY_NAME ": loader not known" : why < 0x41u ? MY_NAME ": not for this one" : MY_NAME ": did not start");
        return;
    }
    cs_log(MY_LOG, s->api ? "bk_on" : "bk_on_alone", s->cfg[0]);
}

static void bk_off(uint32_t rec)
{
    volatile struct bk_state *s = S;
    if (s->magic != BK_MAGIC) {                                        /* it was refused: the name back, the next ON tries again */
        if (mok_ours(rec, (uint32_t)(uintptr_t)&bk_draw) && same(rec, MY_NAME) == 2) mok_name(rec, MY_NAME);
        return;
    }
    s->on = 0u;
    __sync_synchronize();
    place_off();
    for (int i = 0; i < 400 && s->worker; i++) cs_sleep_ms(10);        /* the thread must be gone before the code may go */
    if (__sync_bool_compare_and_swap(&shared()->shown, (uint32_t)BK_N, 0u))
        *(volatile uint8_t *)(uintptr_t)bk_api[A_PAINT_N] = 2u;        /* wipe the message off the screen */
    (void)__sync_bool_compare_and_swap(&shared()->busy, (uint32_t)BK_N, 0u);
    s->magic = 0u;
    cs_log(MY_LOG, s->worker ? "bk_off_busy" : "bk_off", s->acts << 16 | (s->draws & 0xffffu));
    cs_sleep_ms(20);
    if (!s->worker) unmap_all();
}

/* SMOD v2 lifecycle, through bk_life in the trampoline: rec = the loader's record of this mod, api = its interface or anything. */
__attribute__((used, visibility("hidden"))) void bk_start(int on, uint32_t rec, uint32_t api)
{
    if (on) bk_on(rec, api);
    else bk_off(rec);
}

/* Another line was picked while the mod is ON. */
__attribute__((used)) void bk_cfg(int reason)
{
    (void)reason;
    S->told = 0u;
    S->hello = HELLO_TRIES;
}
