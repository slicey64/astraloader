/* SPDX-License-Identifier: GPL-3.0-only */
/* BracketLab: Hookless HDR Exposure Bracketing, Intervalometer & Self-Timer automation
 * for Sony A7 III (ILCE-7M3 FW 4.04) built on verified lab_kit.h (SMOD v2, RAM-only).
 *
 * Modes:
 *   0 = HDR Bracket    : 3 / 5 / 7 shots at +/-1.0, 1.5, 2.0, or 3.0 EV; uses SET_BIAS
 *                        in P/A/S/Auto-ISO or SYNC_SHUT_DRIVE clicks in M+Fixed-ISO;
 *                        always restores original exposure on finish, cancel, or OFF.
 *   1 = Intervalometer : 2s / 5s / 10s / 30s / 60s cadence, 3..Unlimited shots,
 *                        keeps camera awake, live countdown overlay, one-press cancel.
 *   2 = Self-Timer     : 2s / 5s / 10s calm remote shutter release (zero shake).
 *
 * Zero firmware hooks, zero flash writes, zero VFP/NEON instructions.
 */
#include <stdint.h>

#define KIT_NAME  "Bracket Lab"
#define KIT_TAG   "BRKT"
#define KIT_LOG   "/tmp_bt/mods/bracket_lab.log"
#define KIT_PLACE 8u

struct my {
    uint32_t btn_was, btn_since, btn_used;
    uint32_t running;
    int32_t  orig_bias;
    int32_t  bias_touched;
    int32_t  shut_clicks;
    uint32_t taken;
    uint32_t pad[4];
};

#include "lab_kit.h"

static volatile struct press *btn_state(void)
{
    return (volatile struct press *)(uintptr_t)&M->btn_was;
}

enum { CFG_MODE, CFG_BTN, CFG_SHOTS, CFG_EVSTEP, CFG_INTV, CFG_DELAY };
enum { MODE_HDR = 0, MODE_INTV = 1, MODE_TIMER = 2 };

static const uint16_t SHOT_COUNTS[6] = { 3u, 5u, 7u, 10u, 30u, 0u /* unlimited */ };
static const uint16_t INTV_SECS[5]   = { 2u, 5u, 10u, 30u, 60u };
static const uint8_t  DELAY_SECS[4]  = { 0u, 2u, 5u, 10u };
/* EV step in tenths of a stop: 1.0, 1.5, 2.0, 3.0 EV */
static const uint8_t  EV_TENTHS[4]   = { 10u, 15u, 20u, 30u };

static uint32_t kit_begin(void) { return 0u; }
static uint32_t kit_ui(uint32_t w, uint32_t a) { (void)w; (void)a; return 1u; }

static int kit_hello(void)
{
    uint32_t b = S->cfg[CFG_BTN] & 3u;
    int ok = button_ok(b);
    if (ok < 0) return 0;
    if (!ok) return 1;
    uint32_t m = S->cfg[CFG_MODE];
    const char *ml = m == MODE_HDR ? "HDR BRACKET" : m == MODE_INTV ? "INTERVAL" : "SELF-TIMER";
    char t[KIT_TEXT];
    uint32_t k = t_add(t, 0u, button_name(b));
    k = t_add(t, k, ": ");
    (void)t_add(t, k, ml);
    say(SHOW_MS, t, "");
    return 1;
}

static int cancel_pressed(uint32_t bits)
{
    uint32_t now = look();
    if (!S->on || finger() || !front()) return 1;
    if (S->down & bits) {
        /* Consume release cleanly so cancelling does not immediately re-trigger kit_step(). */
        M->btn_was = bits;
        M->btn_used = 1u;
        return 1;
    }
    return pressed(btn_state(), bits, now, 1) != 0u;
}

/* Sleep ms while polling for cancel press or mod OFF. Returns 1 if completed, 0 if cancelled. */
static int wait_cancelable(uint32_t ms, uint32_t bits)
{
    uint32_t t0 = cs_now_ms();
    while (S->on) {
        if (cancel_pressed(bits)) return 0;
        stay_awake();
        uint32_t elapsed = cs_now_ms() - t0;
        if (elapsed >= ms) return 1;
        uint32_t left = ms - elapsed;
        cs_sleep_ms(left > 20u ? 20 : (long)left);
    }
    return 0;
}

static int countdown(uint32_t secs, uint32_t bits)
{
    for (uint32_t s = secs; s > 0u; --s) {
        char t[KIT_TEXT];
        uint32_t k = t_add(t, 0u, "START IN ");
        k = t_num(t, k, s);
        (void)t_add(t, k, "S");
        say(1100u, t, "");
        if (!wait_cancelable(1000u, bits)) return 0;
    }
    return 1;
}

static void send_shutter_clicks(int32_t clicks)
{
    while (clicks != 0 && S->on) {
        int32_t step = clicks > 6 ? 6 : (clicks < -6 ? -6 : clicks);
        struct par p = { P_SHUT_CLICKS, step, 'c' };
        (void)obj_send(OBJ_CAMERA, MSG_CAT_CAMERA, MSG_SHUT_DRIVE, &p, 1, 1);
        clicks -= step;
        cs_sleep_ms(60);
    }
}

static void restore_exposure(void)
{
    if (M->bias_touched) {
        (void)ask(KW_BIAS, (uint32_t)M->orig_bias);
        M->bias_touched = 0;
    }
    if (M->shut_clicks != 0) {
        send_shutter_clicks(-M->shut_clicks);
        M->shut_clicks = 0;
    }
}

static int32_t steps_per_ev(uint32_t ex_step)
{
    /* Sony I_BIAS_STEP: 1 = 1/4 EV, 2 = 1/3 EV, 3 = 1/2 EV */
    return ex_step == 3u ? 2 : (ex_step == 1u ? 4 : 3);
}

static void run_hdr(uint32_t bits)
{
    if (!ask(KW_READ, 0u)) { say(NOTE_MS, "CAMERA BUSY", ""); return; }
    uint32_t count = SHOT_COUNTS[S->cfg[CFG_SHOTS] < 3u ? S->cfg[CFG_SHOTS] : 0u];
    uint32_t ev10  = EV_TENTHS[S->cfg[CFG_EVSTEP] < 4u ? S->cfg[CFG_EVSTEP] : 1u];
    int32_t spe    = steps_per_ev(S->ex_step);
    /* clicks per bracket step = round(ev10 * spe / 10) */
    int32_t step_clicks = (int32_t)((ev10 * (uint32_t)spe + 5u) / 10u);
    if (step_clicks < 1) step_clicks = 1;

    /* Manual + Fixed ISO uses shutter clicks; P/A/S or Auto-ISO uses Exposure Bias. */
    int by_shutter = (S->ex_mode == EXP_M && S->ex_iso != 0u);
    M->orig_bias = (int32_t)S->ex_bias;
    M->bias_touched = 0;
    M->shut_clicks = 0;

    /* Order: 0, -1, +1, -2, +2, -3, +3 (center exposure first, then symmetric pairs). */
    int32_t offsets[7];
    offsets[0] = 0;
    uint32_t n = 1u;
    for (int32_t k = 1; n < count && k <= 3; ++k) {
        offsets[n++] = -k * step_clicks;
        if (n < count) offsets[n++] = k * step_clicks;
    }

    int32_t max_bias = 5 * spe;
    int cancelled = 0;
    for (uint32_t i = 0u; i < n; ++i) {
        if (cancel_pressed(bits)) { cancelled = 1; break; }
        int32_t off = offsets[i];

        if (by_shutter) {
            int32_t delta = off - M->shut_clicks;
            if (delta != 0) {
                send_shutter_clicks(delta);
                M->shut_clicks += delta;
            }
        } else {
            int32_t tgt = M->orig_bias + off;
            if (tgt > max_bias) tgt = max_bias;
            if (tgt < -max_bias) tgt = -max_bias;
            if (tgt != M->orig_bias || M->bias_touched) {
                (void)ask(KW_BIAS, (uint32_t)tgt);
                M->bias_touched = 1;
            }
        }

        char t[KIT_TEXT];
        uint32_t k = t_add(t, 0u, "HDR ");
        k = t_num(t, k, i + 1u);
        k = t_add(t, k, "/");
        k = t_num(t, k, n);
        say(2000u, t, "");

        if (!wait_cancelable(220u, bits)) { cancelled = 1; break; }
        int prc = photo(15000u, (volatile uint32_t *)0);
        if (prc <= 0) { cancelled = 1; break; }
        M->taken++;
    }

    restore_exposure();
    say(SHOW_MS, cancelled ? "HDR CANCELLED" : "HDR DONE", "");
}

static void run_interval(uint32_t bits)
{
    uint32_t total = SHOT_COUNTS[S->cfg[CFG_SHOTS] < 6u ? S->cfg[CFG_SHOTS] : 3u];
    uint32_t intv_ms = (uint32_t)INTV_SECS[S->cfg[CFG_INTV] < 5u ? S->cfg[CFG_INTV] : 1u] * 1000u;
    uint32_t done = 0u;
    int cancelled = 0;

    while (S->on && (total == 0u || done < total)) {
        if (cancel_pressed(bits)) { cancelled = 1; break; }
        volatile uint32_t began = cs_now_ms();
        char t[KIT_TEXT];
        uint32_t k = t_add(t, 0u, "INT ");
        k = t_num(t, k, done + 1u);
        if (total) { k = t_add(t, k, "/"); k = t_num(t, k, total); }
        say(1500u, t, "");

        int prc = photo(15000u, &began);
        if (prc <= 0) { cancelled = 1; break; }
        done++;
        M->taken++;
        if (total && done >= total) break;

        /* Wait remainder of interval with live 1s countdown updates. */
        while (S->on) {
            uint32_t elapsed = cs_now_ms() - began;
            if (elapsed >= intv_ms) break;
            uint32_t rem_ms = intv_ms - elapsed;
            uint32_t rem_s = (rem_ms + 999u) / 1000u;
            k = t_add(t, 0u, "INT ");
            k = t_num(t, k, done);
            if (total) { k = t_add(t, k, "/"); k = t_num(t, k, total); }
            k = t_add(t, k, " NEXT ");
            k = t_num(t, k, rem_s);
            (void)t_add(t, k, "S");
            say(1100u, t, "");
            if (!wait_cancelable(rem_ms > 1000u ? 1000u : rem_ms, bits)) { cancelled = 1; break; }
        }
        if (cancelled) break;
    }

    say(SHOW_MS, cancelled ? "INTERVAL STOPPED" : "INTERVAL DONE", "");
}

static void run_timer(uint32_t bits)
{
    uint32_t secs = DELAY_SECS[S->cfg[CFG_DELAY] < 4u ? S->cfg[CFG_DELAY] : 1u];
    if (secs == 0u) secs = 2u;
    if (!countdown(secs, bits)) { say(SHOW_MS, "CANCELLED", ""); return; }
    int prc = photo(15000u, (volatile uint32_t *)0);
    if (prc > 0) { M->taken++; say(SHOW_MS, "SHOT TAKEN", ""); }
    else say(SHOW_MS, "CANCELLED", "");
}

static void kit_step(uint32_t now)
{
    uint32_t btn = S->cfg[CFG_BTN] & 3u;
    uint32_t bits = button_bits(btn);
    uint32_t ev = pressed(btn_state(), bits, now, 0);
    if (ev == 0u) return;

    if (!still_live()) {
        say(NOTE_MS, "STILL MODE ONLY", "");
        return;
    }
    if (!button_ok(btn)) return;

    M->running = 1u;
    uint32_t mode = S->cfg[CFG_MODE];
    if (mode != MODE_TIMER) {
        uint32_t d = DELAY_SECS[S->cfg[CFG_DELAY] < 4u ? S->cfg[CFG_DELAY] : 0u];
        if (d > 0u && !countdown(d, bits)) {
            M->running = 0u;
            say(SHOW_MS, "CANCELLED", "");
            return;
        }
    }
    if (mode == MODE_HDR) run_hdr(bits);
    else if (mode == MODE_INTV) run_interval(bits);
    else run_timer(bits);
    M->running = 0u;
}

static void kit_end(void)
{
    if (M->bias_touched || M->shut_clicks != 0) restore_exposure();
    M->running = 0u;
}
