/* long_clips.c -> LongClips.mod ("Long Clips"). Sony A7 III (ILCE-7M3, firmware 4.04), SMOD v2, one hook, settings page.
 * GPL-3.0-only, because it is built with helper files of Abet Llacer (../cinema_common, from github.com/abetllacer/a7iii-mods-private).
 *
 * The camera stops a movie after 29 min 50 s. That time is a setting (Backup 0x003c0373/74/75) which the recorder reads when
 * it is created, and every clip's limit goes through one function: libmpr.so +0x504418, set_limit(checker, hour | minute << 8
 * | second << 16), which keeps it as a number of 1/90000 s at checker +0x1ac. While a clip runs, +0x505e0c compares the
 * recorded time with that number and tells the recorder to stop; it is the only place that does. The hook on set_limit changes
 * exactly 0:29:50 into the time chosen on the settings page; every other time passes as it is.
 * Sony's setting is never written, so the camera is as before after OFF or after the battery was out.
 * Slow and quick motion have their own table of limits (+0xa068b0, +0xa0681c), which stays as it is. In that table Sony writes
 * 13 h 1 min where there is no limit (1/90000 s in 32 bits end at 13 h 15 min); the longest setting here is the same number.
 * The warnings and the switch-off for heat are separate and stay as they are.
 *
 * Log: /tmp_bt/mods/long_clips.log
 */
#include <stdint.h>
#include "../cinema_common/cinema_sys.h"

#define LC_LOG     "/tmp_bt/mods/long_clips.log"
#define SONY_LIMIT 0x00321d00u             /* 0 h, 29 min, 50 s */
#define OFF_CHECK  0xc8u                   /* recorder: its limit checker */
#define OFF_OWNER  0x20u                   /* checker: its recorder */
#define OFF_TICKS  0x1acu

enum { A_SET, A_CLASS, A_RECORDER, A_N };  /* set_limit(), class table of the checker, pointer to the recorder made at start-up */
extern const uint32_t lc_api[A_N] __attribute__((visibility("hidden")));

struct lc_state { uint8_t cfg[16]; uint32_t on, swaps, last; };     /* cfg: written by the loader, one byte per setting */
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define S ((volatile struct lc_state *)(uintptr_t)__smod_bss)

static inline uint32_t rd32(uint32_t a) { return *(const volatile uint32_t *)(uintptr_t)a; }
static uint32_t ours(uint32_t i) { return i == 0u ? 0x001u : i == 1u ? 0x002u : 0x10du; }     /* 1:00:00, 2:00:00, 13:01:00 */
static uint32_t want(void) { return ours(S->cfg[0]); }
static uint32_t ticks(uint32_t hms) { return ((hms & 255u) * 3600u + (hms >> 8 & 255u) * 60u + (hms >> 16 & 255u)) * 90000u; }

/* From the hook: the limit that is really set. */
__attribute__((used, visibility("hidden"))) uint32_t lc_swap(uint32_t hms)
{
    volatile struct lc_state *s = S;
    s->last = hms;
    if (!s->on || (hms & 0xffffffu) != SONY_LIMIT) return hms;
    s->swaps++;
    return want();
}

/* The recorder that exists since start-up: give it another limit, if it holds Sony's (to = one of ours) or one of ours. */
static uint32_t change(uint32_t to)
{
    uint32_t r = rd32(lc_api[A_RECORDER]), c = r ? rd32(r + OFF_CHECK) : 0u, now;
    if (!c || rd32(c) != lc_api[A_CLASS] || rd32(c + OFF_OWNER) != r) return 2u;   /* not there now: the next one gets it */
    now = rd32(c + OFF_TICKS);
    if (now != ticks(SONY_LIMIT) && now != ticks(ours(0u)) && now != ticks(ours(1u)) && now != ticks(ours(2u))) return 1u;
    ((void (*)(uint32_t, uint32_t))(uintptr_t)lc_api[A_SET])(c, to);
    return 0u;
}

__attribute__((used, visibility("hidden"))) void lc_start(int on, uint32_t rec)
{
    (void)on;
    (void)rec;
    S->on = 1u;
    __sync_synchronize();
    cs_log(LC_LOG, "lc_on", change(want()));
}

__attribute__((naked, visibility("default"))) void lc_on(void)
{
    __asm__ volatile("mov r1, r4\n\tb.w lc_start");                  /* r4 = the loader's record */
}

__attribute__((used, visibility("default"))) void lc_off(void)
{
    volatile struct lc_state *s = S;
    if (!s->on) return;
    s->on = 0u;
    __sync_synchronize();
    cs_log(LC_LOG, "lc_off", change(SONY_LIMIT));
    cs_log(LC_LOG, "lc_clips", s->swaps);
}

/* Another time was chosen while ON. */
__attribute__((used, visibility("default"))) void lc_cfg(int reason)
{
    (void)reason;
    if (!S->on) return;
    change(want());
}
