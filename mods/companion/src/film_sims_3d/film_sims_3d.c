/* FilmSims3D: Hardware 4-channel 3D LUT + 3x3 Matrix + 8-Coef + 96-knot EC Gamma
 * Live Picker (SMOD v2 + ACTION + RLC1) for Sony A7 III (ILCE-7M3 FW 4.04).
 *
 * 100% RAM-only (zero flash / Backup.bin writes):
 * - Installs a7m3_color_hook.bin into A7 III LIRO tail RAM (CODE PA 0x04864000, SHM PA 0x04860000), only if
 *   that 32 KiB window and 64 KiB on each side hold only the (decayed) 0xAAAAAAAA boot fill (or it already holds
 *   this hook); it is never assumed free.
 * - Hooks CC_Cap VTable A (PA 0x04725618) & CC_MonLV VTable B (PA 0x04725638) after strict signature check.
 * - Ships all 56 pre-trained ZPLOOK01 hardware 3D LUT looks (Sony Creative Looks, Fuji Classic Chrome /
 *   Classic Neg / Eterna / Provia / Velvia / Astia / Reala Ace / Nostalgic Neg / Bleach Bypass,
 *   ARRI Vision / Eastman, Hasselblad HNCS, Kodak, Leica, Ricoh) + idx 0 = STOCK (OFF).
 *
 * Controls in Live View:
 * - Left / Right : previous / next 3D LUT look (real-time hardware preview + photo/video bake)
 * - Up / Down    : jump -5 / +5 looks
 * - Center       : lock look & disarm key capture (look stays active in ISP hardware)
 * - MENU         : disarm key capture & open MENU normally
 */
#include <stdint.h>
#include "../cinema_common/astra_picker.h"
#include "zvp_color_shm.h"
#include "a7m3_color_blob.h"
#include "zvp_zplook_default_only.h"
#include "fs3d_sd_lut.h"

#define FS3D_MAGIC          0x46533344u /* "FS3D" */
#define ZPLOOK_HDR_BYTES    24u
#define ZPLOOK_ENTRY_BYTES  2604u
#define ZPLOOK_COUNT        56u
#define FS3D_BUILTIN_SLOTS  (ZPLOOK_COUNT + 1u) /* 0 = STOCK/OFF, 1..56 = built-in, 57+ = SD LUTs */

/* Verified event identifiers used by the picker. */
#define KEY_ENTER_PRESS     0x15010062u
#define KEY_ENTER_REL       0x15010061u
#define KEY_UP_PRESS        0x15010072u
#define KEY_UP_REL          0x15010071u
#define KEY_DOWN_PRESS      0x15010082u
#define KEY_DOWN_REL        0x15010081u
#define KEY_RIGHT_PRESS     0x15010092u
#define KEY_RIGHT_REL       0x15010091u
#define KEY_LEFT_PRESS      0x150100a2u
#define KEY_LEFT_REL        0x150100a1u
#define KEY_MENU_EVENT      0x15010112u


/* Expected A7 III 4.04 stock VTable signatures (from verified av-cam.bin disassembly) */
#define A7M3_ORIG_CAP0      0x63b0d455u
#define A7M3_ORIG_LIVE0     0x63d9a34fu
#define A7M3_ORIG_EC0       0x63e7f708u

struct fs3d_state {
    /* Reserved fields preserve the established state layout. */
    uint32_t magic;
    uint32_t armed;
    uint32_t reserved_skip_first_menu;
    uint32_t reserved_swallow_enter_rel;
    uint32_t idx;
    uint32_t sd_buf;      /* mmap2 buffer of fs3d_sd_entry_t[FS3D_MAX_SD_LUTS] (0 if none) */
    uint32_t sd_count;    /* number of SD LUT entries loaded from /tmp_bt/luts */
    uint32_t hook_ready;
    uint32_t reserved_keeper;
    uint32_t reserved_kstack;
    uint32_t install_err; /* last ensure_liro_hook_installed() failure (0 = none), logged once */
    uint32_t tripped;     /* kit watchdog unhooked a changed kit: refuse (ERR 27) until the next ON */
    uint32_t reserved_idle;
    uint32_t pack;        /* active pack index (0..FS3D_PACK_COUNT-1) */
    uint32_t reserved_mode_evt;
    uint32_t is_on;       /* between fs3d_life(1) and fs3d_life(0) */
    uint32_t kit_lock;    /* install/apply (event thread) vs. watchdog (watch thread) */
    uint32_t reserved_watch;
    uint32_t reserved_wstack;
    uint32_t kit_ro;      /* own read-only /dev/mem map of the kit span (guards + window), never unmapped */
    uint32_t vt_ro;       /* own read-only /dev/mem map of the vtable page, never unmapped */
    uint32_t stock_valid; /* stock_vt_a/b + stock_ec hold the firmware's tables (for unhook) */
    uint32_t trip_pa;     /* first changed word found by kit_check() */
    uint32_t reserved_own_lock;
    uint32_t reserved_own_pa[4];
    uint32_t reserved_own_va[4];
    uint32_t stock_vt_a[8];
    uint32_t stock_vt_b[24];
    uint32_t stock_ec[ZVP_COLOR_EC_DIR_CNT];
    uint32_t pe_block;    /* look held in BYPASS: Recipe Lab has a Picture Effect recipe set */
    uint32_t pr_ok;       /* 1 = libObj.so GraphicsEngine::postRender holds 4.04 bytes */
    uint32_t gfxeng;      /* GraphicsEngine* where we registered postRender callback */
    uint32_t reserved_prev_pr_cb;
    struct picker_state picker;
    uint32_t pr_in_chain; /* 1 while fs3d_post_render_cb is linked in the postRender chain */
};

_Static_assert(sizeof(struct fs3d_state) <= 704, "fs3d_state must fit --bss 704 (build_film_sims_3d.py)");
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define FS3D_STATE ((volatile struct fs3d_state *)__smod_bss)
extern const uint32_t fs3d_obj_api[] __attribute__((visibility("hidden")));

static long sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int16_t rd_le16s(const uint8_t *p) {
    return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void log_raw(const char *buf, int n) {
    int fd = (int)sc3(5, (long)"/tmp_bt/mods/film_sims_3d.log", 0x441, 0644);
    if (fd >= 0) {
        sc3(4, fd, (long)buf, n);
        sc3(6, fd, 0, 0);
    }
}

static void log_line(const char *tag, uint32_t v) {
    char buf[48];
    int n = 0;
    while (tag[n] && n < 24) { buf[n] = tag[n]; n++; }
    buf[n++] = ' ';
    for (int s = 28; s >= 0; s -= 4) {
        unsigned d = (v >> s) & 0xfu;
        buf[n++] = (char)(d < 10u ? '0' + d : 'a' + d - 10u);
    }
    buf[n++] = '\n';
    log_raw(buf, n);
}

/* ---------------- Physical memory (/dev/mem) access ---------------- */

static int phys_read(int fd, uint32_t pa, void *out, uint32_t len) {
    uint8_t *dst = (uint8_t *)out;
    uint32_t done = 0u;
    while (done < len) {
        uint32_t cur = pa + done;
        uint32_t page = cur & ~0xfffu;
        uint32_t off = cur - page;
        uint32_t chunk = 4096u - off;
        if (chunk > len - done) chunk = len - done;
        long m = sc6(192, 0, 4096, 1, 1, fd, (long)(page >> 12));
        if (m < 0 && m > -4096) return -1;
        const volatile uint8_t *src = (const volatile uint8_t *)(uintptr_t)(m + (long)off);
        for (uint32_t i = 0u; i < chunk; i++) dst[done + i] = src[i];
        sc3(91, m, 4096, 0);
        done += chunk;
    }
    return 0;
}

static int phys_write(int fd, uint32_t pa, const void *in, uint32_t len) {
    const uint8_t *src = (const uint8_t *)in;
    uint32_t done = 0u;
    while (done < len) {
        uint32_t cur = pa + done;
        uint32_t page = cur & ~0xfffu;
        uint32_t off = cur - page;
        uint32_t chunk = 4096u - off;
        if (chunk > len - done) chunk = len - done;
        long m = sc6(192, 0, 4096, 3, 1, fd, (long)(page >> 12));
        if (m < 0 && m > -4096) return -1;
        if (((off & 3u) == 0u) && ((chunk & 3u) == 0u)) {
            volatile uint32_t *dst32 = (volatile uint32_t *)(uintptr_t)(m + (long)off);
            uint32_t words = chunk >> 2;
            for (uint32_t i = 0u; i < words; i++) {
                dst32[i] = rd_le32(src + done + i * 4u);
            }
        } else {
            volatile uint8_t *dst8 = (volatile uint8_t *)(uintptr_t)(m + (long)off);
            for (uint32_t i = 0u; i < chunk; i++) dst8[i] = src[done + i];
        }
        __asm__ volatile("dsb" ::: "memory");
        sc3(91, m, 4096, 0);
        done += chunk;
    }
    return 0;
}

/* ---------------- A7 III 4.04 LIRO Hook Installer (100% RAM-only, idempotent) ---------------- */

/* Unused RTOS RAM on the camera holds the boot fill 0xAAAAAAAA, with a few bits decayed (QEMU leaves it zero).
 * Camera sample (HANDOFF 4.16): 256 words of 0x04850000/0x04860000/0x048a0000/0x0481c000 were all within
 * 4 bits of the fill, mostly 0->1; real data words differ in ~16 of 32 bits. A word counts as "fill" when it
 * is 0 or within FILL_MAX_BITS of 0xAAAAAAAA (camera 2026-12-07 23:56: 0x2e2298aa = 7 bits after a restart;
 * a random word passes with p ~ 2.5%, a block of real data never does). The kit window counts as
 * free only if every word of it AND of a 64 KiB guard on each side is fill: any other word refuses. */
#define RTOS_FILL       0xAAAAAAAAu
#define FILL_SOFT_BITS  15u  /* consecutive-word threshold (two adjacent words > 15 bits -> reject) */
#define FILL_HARD_BITS  20u  /* isolated single-word LPDDR3 decay ceiling (seen: 18-bit word 0x34d9aee5) */
#define FILL_CHUNK_MAX  576u /* <= 9.0 bits/word average across a 64-word (256 B) chunk (real RTOS data ~16 bits/word) */
#define KIT_GUARD       0x00010000u
static uint32_t popcount32(uint32_t v) {
    uint32_t n = 0u;
    while (v) { v &= v - 1u; n++; }
    return n;
}
static uint32_t fill_bits(uint32_t w) {
    return w == 0u ? 0u : popcount32(w ^ RTOS_FILL);
}
/* Two-tier DRAM fill check over a contiguous span of words:
 *  - rejects any word > FILL_HARD_BITS (20) bits off 0xAAAAAAAA,
 *  - rejects two consecutive words > FILL_SOFT_BITS (15) bits off 0xAAAAAAAA,
 *  - rejects any 64-word (256 B) chunk whose sum of bit flips exceeds FILL_CHUNK_MAX (576, avg > 9 bits/word).
 * Allows isolated warm/cold LPDDR3 decay words (up to 20 bits) while still rejecting real RTOS writes (~16 bits/word). */
static int fill_span_ok(const volatile uint32_t *words, uint32_t count,
                        uint32_t *prev_soft, uint32_t *fail_idx, uint32_t *max_bits) {
    uint32_t ps = prev_soft ? *prev_soft : 0u;
    uint32_t chunk_sum = 0u, chunk_n = 0u;
    for (uint32_t i = 0u; i < count; i++) {
        uint32_t b = fill_bits(words[i]);
        if (max_bits && b > *max_bits) *max_bits = b;
        if (b > FILL_HARD_BITS || (b > FILL_SOFT_BITS && ps)) {
            if (fail_idx) *fail_idx = i;
            if (prev_soft) *prev_soft = ps;
            return 0;
        }
        ps = (b > FILL_SOFT_BITS) ? 1u : 0u;
        chunk_sum += b;
        if (++chunk_n == 64u) {
            if (chunk_sum > FILL_CHUNK_MAX) {
                if (fail_idx) *fail_idx = i - 63u;
                if (prev_soft) *prev_soft = ps;
                return 0;
            }
            chunk_sum = 0u;
            chunk_n = 0u;
        }
    }
    if (prev_soft) *prev_soft = ps;
    if (chunk_n && chunk_sum > chunk_n * 9u) {
        if (fail_idx) *fail_idx = count - chunk_n;
        return 0;
    }
    return 1;
}
static int region_is_free(int mfd, uint32_t *first_nz, uint32_t *max_bits) {
    uint32_t buf[64];
    uint32_t start = ZVP_COLOR_SHM_PA - KIT_GUARD;
    uint32_t end = ZVP_COLOR_SHM_PA + ZVP_COLOR_SHM_SIZE + ZVP_COLOR_CODE_SIZE + KIT_GUARD;
    uint32_t prev_soft = 0u;
    *max_bits = 0u;
    for (uint32_t pa = start; pa < end; pa += sizeof(buf)) {
        if (phys_read(mfd, pa, buf, sizeof(buf)) != 0) return -1;
        uint32_t fi = 0u;
        if (!fill_span_ok(buf, 64u, &prev_soft, &fi, max_bits)) {
            *first_nz = pa + fi * 4u;
            return 0;
        }
    }
    return 1;
}

/* The CODE window holds exactly this build's hook blob. */
/* The previous kit (pack 2207c9f6 and older, no stock restore): same window, same SHM layout prefix.
 * After a power cycle (vtables stock again) it is replaced by this one instead of refusing with ERR 22. */
#define A7M3_PREV_BLOB_SIZE 2634u
#define A7M3_PREV_BLOB_FNV  0xf323daecu
static int code_is_prev(int mfd) {
    uint8_t buf[256];
    uint32_t h = 0x811c9dc5u;
    for (uint32_t off = 0u; off < A7M3_PREV_BLOB_SIZE; off += sizeof(buf)) {
        uint32_t n = A7M3_PREV_BLOB_SIZE - off;
        if (n > sizeof(buf)) n = sizeof(buf);
        if (phys_read(mfd, ZVP_COLOR_CODE_PA + off, buf, n) != 0) return -1;
        for (uint32_t i = 0u; i < n; i++) h = (h ^ buf[i]) * 0x01000193u;
    }
    return h == A7M3_PREV_BLOB_FNV;
}

static int code_is_ours(int mfd) {
    uint8_t buf[256];
    for (uint32_t off = 0u; off < A7M3_COLOR_BLOB_SIZE; off += sizeof(buf)) {
        uint32_t n = A7M3_COLOR_BLOB_SIZE - off;
        if (n > sizeof(buf)) n = sizeof(buf);
        if (phys_read(mfd, ZVP_COLOR_CODE_PA + off, buf, n) != 0) return -1;
        for (uint32_t i = 0u; i < n; i++)
            if (buf[i] != A7M3_COLOR_BLOB[off + i]) return 0;
    }
    return 1;
}

/* Read-only word sample: "dump <pa> w0 .. w7" x 8 lines (256 B) at pa & ~0xff. Nothing is written. */
static void log_words(int mfd, uint32_t pa) {
    uint32_t w[8];
    char line[5 + 9 + 8 * 9 + 1];
    pa &= ~0xffu;
    for (uint32_t row = 0u; row < 8u; row++) {
        uint32_t at = pa + row * 32u;
        if (phys_read(mfd, at, w, sizeof(w)) != 0) return;
        int n = 0;
        const char *t = "dump ";
        while (*t) line[n++] = *t++;
        for (int k = -1; k < 8; k++) {
            uint32_t v = k < 0 ? at : w[k];
            for (int sh = 28; sh >= 0; sh -= 4) {
                unsigned d = (v >> sh) & 0xfu;
                line[n++] = (char)(d < 10u ? '0' + d : 'a' + d - 10u);
            }
            line[n++] = k < 7 ? ' ' : '\n';
        }
        log_raw(line, n);
    }
}

/* ---------------- Kit watchdog (stability, 2026-12-09) ----------------
 * The kit lives in RTOS RAM that only LOOKS free (boot fill); nothing proves the RTOS never allocates there at
 * run time (e.g. in other movie modes). The RTOS calls our hook every frame, so a kit overwritten under live
 * vtables would crash the camera. While the kit is hooked, a watch thread re-checks it every second through our
 * own read-only map and unhooks (stock vtables + EC dir back) at the first sign that something else writes there:
 *   1 SHM magic gone, 2 code != this blob, 3 code tail (after the blob) no longer fill,
 *   4 SHM tail (after zvp_color_shm_t, zeroed at install) no longer zero, 5 a 64 KiB guard no longer fill.
 * Checks 3-5 also gate every re-hook. With FS3D OFF and the stock colour fully restored, it unhooks too, so the
 * RTOS runs pure stock code whenever FS3D is off. */
#define KIT_LO        (ZVP_COLOR_SHM_PA - KIT_GUARD)
#define KIT_HI        (ZVP_COLOR_CODE_PA + ZVP_COLOR_CODE_SIZE + KIT_GUARD)
#define VT_PAGE_PA    (ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_CC_VTABLE_A_VA) & ~0xfffu)
#define WATCH_STACK   0x4000u
#define WATCH_POLL_NS 1000000000L
#define ERR_TRIPPED   27
#define ERR_NOT_QUIET 28

static void nap_ms(long ms) {
    long ts[2] = {ms / 1000L, (ms % 1000L) * 1000000L};
    sc3(162, (long)ts, 0, 0);
}

static uint32_t map_ro(uint32_t pa, uint32_t len) {
    int fd = (int)sc3(5, (long)"/dev/mem", 0x101000 /* O_RDONLY|O_SYNC */, 0);
    if (fd < 0) return 0u;
    long m = sc6(192, 0, (long)len, 1 /* PROT_READ */, 1 /* MAP_SHARED */, fd, (long)(pa >> 12));
    sc3(6, fd, 0, 0);
    return (m < 0 && m > -4096) ? 0u : (uint32_t)m;
}

static int kit_maps(volatile struct fs3d_state *s) {
    if (!s->kit_ro) s->kit_ro = map_ro(KIT_LO, KIT_HI - KIT_LO);
    if (!s->vt_ro) s->vt_ro = map_ro(VT_PAGE_PA, 0x1000u);
    return s->kit_ro && s->vt_ro;
}

static uint32_t kit_word(volatile struct fs3d_state *s, uint32_t pa) {
    return *(const volatile uint32_t *)(uintptr_t)(s->kit_ro + (pa - KIT_LO));
}

/* 0 = kit as we left it; else the first failing check (1..5), its PA in s->trip_pa. from = first check to run. */
static int kit_check(volatile struct fs3d_state *s, int from) {
    const uint32_t shm_tail = ZVP_COLOR_SHM_PA + (((uint32_t)sizeof(zvp_color_shm_t) + 3u) & ~3u);
    const uint32_t code_tail = ZVP_COLOR_CODE_PA + ((A7M3_COLOR_BLOB_SIZE + 3u) & ~3u);
    const uint32_t code_end = ZVP_COLOR_CODE_PA + ZVP_COLOR_CODE_SIZE;
    if (from <= 1 && kit_word(s, ZVP_COLOR_SHM_PA) != ZVP_COLOR_MAGIC) { s->trip_pa = ZVP_COLOR_SHM_PA; return 1; }
    if (from <= 2) {
        const volatile uint8_t *c = (const volatile uint8_t *)(uintptr_t)(s->kit_ro + (ZVP_COLOR_CODE_PA - KIT_LO));
        for (uint32_t i = 0u; i < A7M3_COLOR_BLOB_SIZE; i++)
            if (c[i] != A7M3_COLOR_BLOB[i]) { s->trip_pa = ZVP_COLOR_CODE_PA + i; return 2; }
    }
    uint32_t prev_soft = 0u, fi = 0u;
    if (!fill_span_ok((const volatile uint32_t *)(uintptr_t)(s->kit_ro + (code_tail - KIT_LO)),
                      (code_end - code_tail) / 4u, &prev_soft, &fi, 0)) {
        s->trip_pa = code_tail + fi * 4u;
        return 3;
    }
    for (uint32_t pa = shm_tail; pa < ZVP_COLOR_SHM_PA + ZVP_COLOR_SHM_SIZE; pa += 4u)
        if (kit_word(s, pa)) { s->trip_pa = pa; return 4; }
    prev_soft = 0u;
    if (!fill_span_ok((const volatile uint32_t *)(uintptr_t)s->kit_ro,
                      (ZVP_COLOR_SHM_PA - KIT_LO) / 4u, &prev_soft, &fi, 0)) {
        s->trip_pa = KIT_LO + fi * 4u;
        return 5;
    }
    prev_soft = 0u;
    if (!fill_span_ok((const volatile uint32_t *)(uintptr_t)(s->kit_ro + (code_end - KIT_LO)),
                      (KIT_HI - code_end) / 4u, &prev_soft, &fi, 0)) {
        s->trip_pa = code_end + fi * 4u;
        return 5;
    }
    return 0;
}

static void kit_lock(volatile struct fs3d_state *s) {
    for (int i = 0; i < 100 && __sync_lock_test_and_set(&s->kit_lock, 1u); i++) nap_ms(5);
    /* After ~0.5 s proceed anyway: never leave a key event blocked on a stuck watch thread. */
}

static void kit_unlock(volatile struct fs3d_state *s) {
    __sync_lock_release(&s->kit_lock);
}

/* Remember the firmware's tables before the first vtable write (fresh install / re-hook). */
static void save_stock(volatile struct fs3d_state *s, const uint32_t *vt_a, const uint32_t *vt_b, const uint32_t *ec) {
    for (uint32_t i = 0u; i < 8u; i++) s->stock_vt_a[i] = vt_a[i];
    for (uint32_t i = 0u; i < 24u; i++) s->stock_vt_b[i] = vt_b[i];
    for (uint32_t i = 0u; i < ZVP_COLOR_EC_DIR_CNT; i++) s->stock_ec[i] = ec[i];
    s->stock_valid = 1u;
}

/* Kit hooked by an earlier load of this mod: rebuild the stock tables from the SHM's saved originals (the exact
 * values the thunks forward to), over the current vtables for the slots we never patch. */
static void stock_from_shm(volatile struct fs3d_state *s, int mfd, const uint32_t *vt_a, const uint32_t *vt_b) {
    uint32_t oc[ZVP_COLOR_CAP_HOOK_CNT], ol[ZVP_COLOR_LIVE_HOOK_CNT], ec[ZVP_COLOR_EC_DIR_CNT];
    if (phys_read(mfd, ZVP_COLOR_SHM_PA + __builtin_offsetof(zvp_color_shm_t, orig_cap_fn), oc, sizeof(oc)) != 0 ||
        phys_read(mfd, ZVP_COLOR_SHM_PA + __builtin_offsetof(zvp_color_shm_t, orig_live_fn), ol, sizeof(ol)) != 0 ||
        phys_read(mfd, ZVP_COLOR_SHM_PA + __builtin_offsetof(zvp_color_shm_t, orig_ec_dir), ec, sizeof(ec)) != 0)
        return;
    if (oc[0] != A7M3_ORIG_CAP0 || ol[0] != A7M3_ORIG_LIVE0 || ec[0] != A7M3_ORIG_EC0) {
        log_line("stock_unknown", oc[0]);
        return;
    }
    uint32_t a[8], b[24];
    for (uint32_t i = 0u; i < 8u; i++) a[i] = vt_a[i];
    for (uint32_t i = 0u; i < 24u; i++) b[i] = vt_b[i];
    static const uint8_t a_slot[ZVP_COLOR_CAP_HOOK_CNT] = {0, 1, 2, 3, 5, 6, 7};
    for (uint32_t j = 0u; j < ZVP_COLOR_CAP_HOOK_CNT; j++) a[a_slot[j]] = oc[j];
    /* vt_b slot -> live thunk index, as the installer patches them */
    static const uint8_t b_slot[17] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 16, 17, 18, 19, 21, 22};
    static const uint8_t b_thk[17]  = {10, 0, 1, 2, 2, 3, 2, 4, 4, 5, 6, 7, 8, 5, 1, 2, 9};
    for (uint32_t j = 0u; j < 17u; j++) b[b_slot[j]] = ol[b_thk[j]];
    save_stock(s, a, b, ec);
}

/* Stock vtables first (the RTOS stops calling the kit), then the stock EC dir; written twice 100 ms apart so a
 * hook call already in flight cannot leave its EC redirection behind. When wipe_kit != 0 (clean user OFF, never
 * on a foreign-data watchdog trip), also zero our own 32 KiB SHM + CODE window so nothing remains in RAM. */
static int ensure_liro_hook_installed(int mfd) {
    const zvp_color_header_t *hdr = (const zvp_color_header_t *)A7M3_COLOR_BLOB;
    volatile struct fs3d_state *s = FS3D_STATE;
    if (s->tripped) return -ERR_TRIPPED;          /* the watchdog saw the kit change: no re-hook this ON */
    if (!kit_maps(s)) return -29;                 /* no read-only view for the watchdog: do not hook */
    uint32_t shm_magic = 0u;
    if (phys_read(mfd, ZVP_COLOR_SHM_PA, &shm_magic, 4u) != 0) return -1;

    /* Read stock VTable A (8 words), VTable B (24 words), EC_DIR (72 words) */
    uint32_t vt_a[8];
    uint32_t vt_b[24];
    uint32_t ec_dir[ZVP_COLOR_EC_DIR_CNT];
    if (phys_read(mfd, ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_CC_VTABLE_A_VA), vt_a, sizeof(vt_a)) != 0) return -2;
    if (phys_read(mfd, ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_CC_VTABLE_B_VA), vt_b, sizeof(vt_b)) != 0) return -3;

    int hooked = vt_a[0] == hdr->cap_thunks[0] && vt_b[2] == hdr->live_thunks[0];
    int stock = vt_a[0] == A7M3_ORIG_CAP0 && vt_b[2] == A7M3_ORIG_LIVE0;
    if (shm_magic == ZVP_COLOR_MAGIC) {
        if (hooked) {                                 /* installed (and really this code) */
            if (code_is_ours(mfd) != 1) return -26;
            if (!s->stock_valid) stock_from_shm(s, mfd, vt_a, vt_b);
            return 0;
        }
        if (!stock) return -20;                       /* our SHM, but vtables belong to someone else */
        int ours = code_is_ours(mfd);
        if (ours < 0) return -21;
        if (!ours) {
            int prev = code_is_prev(mfd);
            if (prev != 1) return -22;                /* magic without our code: not ours to reuse */
            log_line("kit_upgrade", A7M3_PREV_BLOB_SIZE);
        }
        /* The window is about to be rewritten: only if nothing else has written around or into it. */
        int q = kit_check(s, 3);
        if (q) {
            if (s->install_err != (uint32_t)ERR_NOT_QUIET) { log_line("not_quiet", (uint32_t)q); log_line("not_quiet_pa", s->trip_pa); }
            return -ERR_NOT_QUIET;
        }
        log_line("rehook_after_warmboot", vt_a[0]);
    } else {
        if (hooked) return -23;                       /* thunks live but SHM gone: inconsistent */
        uint32_t first_nz = 0u, max_bits = 0u;
        int zero = region_is_free(mfd, &first_nz, &max_bits);
        if (zero < 0) return -24;
        if (!zero) {
            if (FS3D_STATE->install_err != 25u) {                                   /* once */
                log_line("region_busy", first_nz);
                log_words(mfd, first_nz);                 /* the first blocking data, in context */
                log_words(mfd, ZVP_COLOR_SHM_PA);         /* start of the kit window */
                log_words(mfd, 0x048a0000u);              /* middle of the tail..limit area */
                log_words(mfd, 0x0481c000u);              /* first page after `tail` */
            }
            return -25;
        }
        log_line("fill_maxbits", max_bits);
    }
    if (phys_read(mfd, ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_EC_DIR_VA), ec_dir, sizeof(ec_dir)) != 0) return -4;

    /* Strict A7 III 4.04 signature verification before writing ANY byte! */
    if (vt_a[0] != A7M3_ORIG_CAP0 || vt_b[2] != A7M3_ORIG_LIVE0 || ec_dir[0] != A7M3_ORIG_EC0) {
        log_line("sig_fail_a0", vt_a[0]);
        log_line("sig_fail_b2", vt_b[2]);
        log_line("sig_fail_ec0", ec_dir[0]);
        return -5;
    }

    /* 1. Zero the 16 KiB SHM window (PA ZVP_COLOR_SHM_PA = 0x04860000) */
    {
        uint32_t zeros[64];
        for (uint32_t i = 0u; i < 64u; i++) zeros[i] = 0u;
        for (uint32_t off = 0u; off < ZVP_COLOR_SHM_SIZE; off += sizeof(zeros)) {
            if (phys_write(mfd, ZVP_COLOR_SHM_PA + off, zeros, sizeof(zeros)) != 0) return -6;
        }
    }

    /* 2. Write the LIRO hook code blob (PA ZVP_COLOR_CODE_PA = 0x04864000) */
    if (phys_write(mfd, ZVP_COLOR_CODE_PA, A7M3_COLOR_BLOB, A7M3_COLOR_BLOB_SIZE) != 0) return -7;

    /* 3. Populate orig_cap_fn[7], orig_live_fn[11], orig_ec_dir[72] in SHM */
    uint32_t orig_cap[ZVP_COLOR_CAP_HOOK_CNT] = {
        vt_a[0], vt_a[1], vt_a[2], vt_a[3], vt_a[5], vt_a[6], vt_a[7]
    };
    uint32_t orig_live[ZVP_COLOR_LIVE_HOOK_CNT] = {
        vt_b[2], vt_b[3], vt_b[4], vt_b[6], vt_b[8], vt_b[10],
        vt_b[11], vt_b[16], vt_b[17], vt_b[22], vt_b[1]
    };
    if (phys_write(mfd, ZVP_COLOR_SHM_PA + __builtin_offsetof(zvp_color_shm_t, orig_cap_fn),
                   orig_cap, sizeof(orig_cap)) != 0) return -8;
    if (phys_write(mfd, ZVP_COLOR_SHM_PA + __builtin_offsetof(zvp_color_shm_t, orig_live_fn),
                   orig_live, sizeof(orig_live)) != 0) return -9;
    if (phys_write(mfd, ZVP_COLOR_SHM_PA + __builtin_offsetof(zvp_color_shm_t, orig_ec_dir),
                   ec_dir, sizeof(ec_dir)) != 0) return -10;

    /* Publish proto_ver = 1, mode = BYPASS, magic = "ZPCL" */
    uint32_t hdr_words[5] = { ZVP_COLOR_MAGIC, ZVP_COLOR_PROTO_VER, ZVP_COLOR_MODE_BYPASS, 0u, 0u };
    if (phys_write(mfd, ZVP_COLOR_SHM_PA, hdr_words, sizeof(hdr_words)) != 0) return -11;

    /* Read back before touching any vtable: the window must hold exactly what was written. */
    {
        uint32_t back[5];
        int ok = code_is_ours(mfd);
        if (ok != 1 || phys_read(mfd, ZVP_COLOR_SHM_PA, back, sizeof(back)) != 0) {
            log_line("readback_fail", 1u);
            return -12;
        }
        for (uint32_t i = 0u; i < 5u; i++)
            if (back[i] != hdr_words[i]) { log_line("readback_fail", 2u + i); return -12; }
    }

    /* 4. Patch VTable A & VTable B to point to our LIRO thunks (stock copies kept for the watchdog) */
    save_stock(s, vt_a, vt_b, ec_dir);
    vt_a[0] = hdr->cap_thunks[0];
    vt_a[1] = hdr->cap_thunks[1];
    vt_a[2] = hdr->cap_thunks[2];
    vt_a[3] = hdr->cap_thunks[3];
    /* vt_a[4] skipped (passthrough copy helper) */
    vt_a[5] = hdr->cap_thunks[4];
    vt_a[6] = hdr->cap_thunks[5];
    vt_a[7] = hdr->cap_thunks[6];

    vt_b[1]  = hdr->live_thunks[10];
    vt_b[2]  = hdr->live_thunks[0];
    vt_b[3]  = hdr->live_thunks[1];
    vt_b[4]  = hdr->live_thunks[2];
    vt_b[5]  = hdr->live_thunks[2];
    vt_b[6]  = hdr->live_thunks[3];
    vt_b[7]  = hdr->live_thunks[2];
    vt_b[8]  = hdr->live_thunks[4];
    vt_b[9]  = hdr->live_thunks[4];
    vt_b[10] = hdr->live_thunks[5];
    vt_b[11] = hdr->live_thunks[6];
    vt_b[16] = hdr->live_thunks[7];
    vt_b[17] = hdr->live_thunks[8];
    vt_b[18] = hdr->live_thunks[5];
    vt_b[19] = hdr->live_thunks[1];
    vt_b[21] = hdr->live_thunks[2];
    vt_b[22] = hdr->live_thunks[9];

    if (phys_write(mfd, ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_CC_VTABLE_A_VA), vt_a, sizeof(vt_a)) != 0) return -12;
    if (phys_write(mfd, ZVP_COLOR_VMA_TO_PA(ZVP_COLOR_CC_VTABLE_B_VA), vt_b, sizeof(vt_b)) != 0) return -13;

    log_line("hook_installed", A7M3_COLOR_BLOB_SIZE);
    return 0;
}

/* Picture Effect guard (2026-12-09): the camera restarted when Picture Effect recipes were applied under a live look.
 * Recipe Lab writes '1' to /tmp_bt/mods/rl_pe while its recipe uses a Picture Effect; then no look is applied. */
static int rl_pe_active(void) {
    int fd = (int)sc3(5, (long)"/tmp_bt/mods/rl_pe", 0 /* O_RDONLY */, 0);
    if (fd < 0) return 0;
    char c = 0;
    long r = sc3(3, fd, (long)&c, 1);
    sc3(6, fd, 0, 0);
    return r == 1 && c == '1';
}

static uint32_t fs3d_sd_cnt(volatile struct fs3d_state *s) {
    return (s && s->sd_buf && s->sd_count <= FS3D_MAX_SD_LUTS) ? s->sd_count : 0u;
}

static uint32_t fs3d_total_slots(volatile struct fs3d_state *s) {
#ifdef FS3D_NO_BUILTINS
    return 1u + fs3d_sd_cnt(s);
#else
    return FS3D_BUILTIN_SLOTS + fs3d_sd_cnt(s);
#endif
}

/* ---------------- Pack Definitions (POC built-in packs + SD + All) ---------------- */
struct fs3d_pack_def {
    char     name[20];
    char     title[16];
    char     desc[36];
    uint8_t  count;
    uint8_t  items[12];
};

#ifdef FS3D_NO_BUILTINS
#define FS3D_CURATED_PACKS 0u
#else
#define FS3D_CURATED_PACKS 6u
static const struct fs3d_pack_def FS3D_PACKS[FS3D_CURATED_PACKS] = {
    { "Fuji Film",      "FUJI FILM",     "Chrome, Eterna, Velvia",           11u, {13,14,15,16,17,18,19,20,21,22,23,0} },
    { "Cinema & ARRI",  "CINEMA ARRI",   "Vision, Eastman, Bleach",          10u, {52,53,46,47,48,45,51,49,50,44,0,0} },
    { "Sony Creative",  "SONY CREATIVE", "ST, VV, FL, IN, SH, BW",           12u, {1,2,3,4,5,6,7,8,9,10,11,12} },
    { "Ricoh GR",       "RICOH GR",      "Positive, Negative, Mono",          7u, {24,25,26,27,28,29,30,0,0,0,0,0} },
    { "Leica & Hassy",  "LEICA HASSY",   "Leica M8, Hassy HNCS",              4u, {43,54,55,56,0,0,0,0,0,0,0,0} },
    { "Lumix & Pentax", "LUMIX PENTAX",  "G9 CineD2, Pentax PX",             12u, {31,32,33,34,35,36,37,38,39,40,41,42} },
};
#endif

#define FS3D_PACK_SD    FS3D_CURATED_PACKS
#define FS3D_PACK_ALL   (FS3D_CURATED_PACKS + 1u)
#define FS3D_PACK_COUNT (FS3D_CURATED_PACKS + 2u)

static uint32_t fs3d_pack_len(volatile struct fs3d_state *s, uint32_t pack) {
    if (pack == FS3D_PACK_SD) return fs3d_sd_cnt(s);
    if (pack == FS3D_PACK_ALL) {
        uint32_t tot = fs3d_total_slots(s);
        return tot > 0u ? (tot - 1u) : 0u;
    }
#ifndef FS3D_NO_BUILTINS
    if (pack < FS3D_CURATED_PACKS) return FS3D_PACKS[pack].count;
#endif
    return 0u;
}

static uint32_t fs3d_pack_slots(volatile struct fs3d_state *s, uint32_t pack) {
    return 1u + fs3d_pack_len(s, pack);
}

static uint32_t fs3d_pack_to_global(volatile struct fs3d_state *s, uint32_t pack, uint32_t pos) {
    if (pos == 0u) return 0u;
    if (pack == FS3D_PACK_SD) {
        uint32_t sc = fs3d_sd_cnt(s);
        if (pos > sc) return 0u;
#ifdef FS3D_NO_BUILTINS
        return pos;
#else
        return FS3D_BUILTIN_SLOTS + (pos - 1u);
#endif
    }
    if (pack == FS3D_PACK_ALL) {
        return pos < fs3d_total_slots(s) ? pos : 0u;
    }
#ifndef FS3D_NO_BUILTINS
    if (pack < FS3D_CURATED_PACKS && pos <= FS3D_PACKS[pack].count) {
        return (uint32_t)FS3D_PACKS[pack].items[pos - 1u];
    }
#endif
    return 0u;
}

static uint32_t fs3d_global_to_pack_pos(volatile struct fs3d_state *s, uint32_t pack, uint32_t gidx) {
    if (gidx == 0u) return 0u;
    uint32_t len = fs3d_pack_len(s, pack);
    if (pack == FS3D_PACK_ALL) return gidx <= len ? gidx : 0u;
    for (uint32_t p = 1u; p <= len; p++) {
        if (fs3d_pack_to_global(s, pack, p) == gidx) return p;
    }
    return 0u;
}

static uint32_t fs3d_next_pack(volatile struct fs3d_state *s, uint32_t cur, int dir) {
    uint32_t p = cur;
    for (uint32_t step = 0u; step < FS3D_PACK_COUNT; step++) {
        if (dir < 0) p = (p == 0u) ? (FS3D_PACK_COUNT - 1u) : (p - 1u);
        else p = (p + 1u >= FS3D_PACK_COUNT) ? 0u : (p + 1u);
        if (p != FS3D_PACK_ALL && fs3d_pack_len(s, p) > 0u) return p;
    }
    return cur;
}

static void fs3d_copy_str(char *dst, const char *src, unsigned cap) {
    unsigned i = 0u;
    if (src) while (i + 1u < cap && src[i]) { dst[i] = src[i]; i++; }
    if (cap) dst[i] = 0;
}

static void fs3d_free_sd(volatile struct fs3d_state *s) {
    if (s->sd_buf) {
        fs3d_os_free((void *)(uintptr_t)s->sd_buf, FS3D_SD_ALLOC_BYTES);
        s->sd_buf = 0u;
    }
    s->sd_count = 0u;
}

static void fs3d_load_sd(volatile struct fs3d_state *s) {
    fs3d_free_sd(s);
    fs3d_sd_entry_t *arr = (fs3d_sd_entry_t *)fs3d_os_alloc(FS3D_SD_ALLOC_BYTES);
    if (!arr) return;
    const uint8_t *base_st = g_zvp_zplook_default_blob + ZPLOOK_HDR_BYTES;
    uint32_t cnt = fs3d_scan_dir(FS3D_SD_DIR, arr, FS3D_MAX_SD_LUTS, base_st);
    if (cnt == 0u) {
        fs3d_os_free(arr, FS3D_SD_ALLOC_BYTES);
        return;
    }
    s->sd_buf = (uint32_t)(uintptr_t)arr;
    s->sd_count = cnt;
    log_line("sd_luts", cnt);
}

/* ---------------- Apply 3D LUT Look via Ping-Pong SHM ---------------- */

static void apply_3d_look(uint32_t idx) {
    uint32_t total = fs3d_total_slots(FS3D_STATE);
    if (idx >= total) return;
    int mfd = (int)sc3(5, (long)"/dev/mem", 0x101002, 0);
    if (mfd < 0) {
        log_line("mem_open_err", (uint32_t)(-mfd));
        return;
    }
    kit_lock(FS3D_STATE);
    int irc = ensure_liro_hook_installed(mfd);
    if (irc != 0) {
        if (FS3D_STATE->install_err != (uint32_t)(-irc)) log_line("install_refused", (uint32_t)(-irc));
        FS3D_STATE->install_err = (uint32_t)(-irc);
        FS3D_STATE->hook_ready = 0u;
        kit_unlock(FS3D_STATE);
        sc3(6, mfd, 0, 0);
        return;
    }
    FS3D_STATE->install_err = 0u;
    FS3D_STATE->hook_ready = 1u;
    /* Leave the installed executable thunks intact on OFF. Setting mode = ZVP_COLOR_MODE_BYPASS cleanly restores
     * stock EC_DIR, 3x3 matrix, coef8, and 3D LUT on the next RTOS frame with zero vtable races
     * and zero I-cache hazards; battery pull / power off wipes all RAM cleanly. */

    uint32_t pe = idx != 0u && rl_pe_active();
    if (pe && !FS3D_STATE->pe_block) log_line("pe_block", idx);
    FS3D_STATE->pe_block = pe;
    if (idx == 0u || pe) {
        /* Bypass -> LIRO hook cleanly restores stock EC_DIR, 3x3 matrix, coef8, and 3D LUT; the watchdog then
         * unhooks once that is done (when FS3D is off). */
        uint32_t mode = ZVP_COLOR_MODE_BYPASS;
        phys_write(mfd, ZVP_COLOR_SHM_PA + __builtin_offsetof(zvp_color_shm_t, mode), &mode, 4u);
        kit_unlock(FS3D_STATE);
        sc3(6, mfd, 0, 0);
        return;
    }

    uint32_t cur_bank = 0u, cur_gen = 0u;
    phys_read(mfd, ZVP_COLOR_SHM_PA + __builtin_offsetof(zvp_color_shm_t, active_bank), &cur_bank, 4u);
    phys_read(mfd, ZVP_COLOR_SHM_PA + __builtin_offsetof(zvp_color_shm_t, generation), &cur_gen, 4u);
    uint32_t next_bank = (cur_bank ^ 1u) & 1u;
    uint32_t next_gen = cur_gen + 1u;
    if (next_gen == 0u) next_gen = 1u;

    zvp_color_bank_t bank;
    {
        uint8_t *bp = (uint8_t *)&bank;
        for (uint32_t i = 0u; i < sizeof(bank); i++) bp[i] = 0u;
    }
    bank.generation = next_gen;

    if (idx < FS3D_BUILTIN_SLOTS) {
        const uint8_t *e = g_zvp_zplook_default_blob + ZPLOOK_HDR_BYTES + (idx - 1u) * ZPLOOK_ENTRY_BYTES;
        bank.ch_mask = rd_le32(e + 112u);
        /* Force live LUT write on bank switch; disable dyn_chroma until 6500K ref is calibrated on A7 III */
        bank.flags = (rd_le32(e + 116u) & ~ZVP_COLOR_FLAG_DYN_CHROMA) | ZVP_COLOR_FLAG_FORCE_LUT_WRITE;

        for (uint32_t i = 0u; i < 9u; i++) {
            bank.photo_mat3x3[i] = rd_le16s(e + 120u + i * 2u);
            bank.live_mat3x3[i]  = rd_le16s(e + 138u + i * 2u);
        }
        for (uint32_t i = 0u; i < 8u; i++) {
            bank.photo_coef8[i] = rd_le16s(e + 156u + i * 2u);
            bank.live_coef8[i]  = rd_le16s(e + 172u + i * 2u);
        }
        bank.lut_blend_y   = e[188];
        bank.lut_blend_c   = e[189];
        bank.lut_mode_flag = e[190];
        bank.reserved0     = 0u;

        for (uint32_t i = 0u; i < 405u; i++) {
            bank.lut3d_hw[i] = rd_le32(e + 192u + i * 4u);
        }

        /* Convert ZPLOOK01 uint32_t y[96] + uint8_t exps[9] -> A7 III 4.04 uint16_t[109] (bit_depth=7) */
        for (uint32_t i = 0u; i < 96u; i++) {
            uint32_t y0 = rd_le32(e + 1812u + i * 4u);
            uint32_t y1 = rd_le32(e + 2196u + i * 4u);
            bank.ec_rec_sub0.y[i] = (uint16_t)(y0 > 65535u ? 65535u : y0);
            bank.ec_rec_sub1.y[i] = (uint16_t)(y1 > 65535u ? 65535u : y1);
        }
        for (uint32_t i = 0u; i < 9u; i++) {
            bank.ec_rec_sub0.exps[i] = (uint16_t)e[2580u + i];
            bank.ec_rec_sub1.exps[i] = (uint16_t)e[2589u + i];
        }
    } else {
        const fs3d_sd_entry_t *sd = &((const fs3d_sd_entry_t *)(uintptr_t)FS3D_STATE->sd_buf)[idx - FS3D_BUILTIN_SLOTS];
        bank.ch_mask = sd->ch_mask;
        bank.flags   = (sd->flags & ~ZVP_COLOR_FLAG_DYN_CHROMA) | ZVP_COLOR_FLAG_FORCE_LUT_WRITE;
        for (uint32_t i = 0u; i < 9u; i++) {
            bank.photo_mat3x3[i] = sd->photo_mat3x3[i];
            bank.live_mat3x3[i]  = sd->live_mat3x3[i];
        }
        for (uint32_t i = 0u; i < 8u; i++) {
            bank.photo_coef8[i] = sd->photo_coef8[i];
            bank.live_coef8[i]  = sd->live_coef8[i];
        }
        bank.lut_blend_y   = sd->lut_blend_y;
        bank.lut_blend_c   = sd->lut_blend_c;
        bank.lut_mode_flag = sd->lut_mode_flag;
        bank.reserved0     = 0u;
        for (uint32_t i = 0u; i < 405u; i++) bank.lut3d_hw[i] = sd->lut3d_hw[i];
        for (uint32_t i = 0u; i < 96u; i++) {
            bank.ec_rec_sub0.y[i] = sd->ec_y0[i];
            bank.ec_rec_sub1.y[i] = sd->ec_y1[i];
        }
        for (uint32_t i = 0u; i < 9u; i++) {
            bank.ec_rec_sub0.exps[i] = (uint16_t)sd->ec_exps0[i];
            bank.ec_rec_sub1.exps[i] = (uint16_t)sd->ec_exps1[i];
        }
    }

    bank.ec_rec_sub0.bit_depth = 7u;
    bank.ec_rec_sub0.flag0     = 0u;
    bank.ec_rec_sub0.flag1     = 1u;
    bank.ec_rec_sub0.flag2     = 1u;

    bank.ec_rec_sub1.bit_depth = 7u;
    bank.ec_rec_sub1.flag0     = 0u;
    bank.ec_rec_sub1.flag1     = 0u;
    bank.ec_rec_sub1.flag2     = 1u;

    uint32_t bank_pa = ZVP_COLOR_SHM_PA +
                       __builtin_offsetof(zvp_color_shm_t, banks) +
                       next_bank * (uint32_t)sizeof(zvp_color_bank_t);
    phys_write(mfd, bank_pa, &bank, sizeof(bank));

    /* Atomically flip active_bank, generation, and mode = ACTIVE */
    uint32_t ctrl[3] = { ZVP_COLOR_MODE_ACTIVE, next_bank, next_gen };
    phys_write(mfd, ZVP_COLOR_SHM_PA + __builtin_offsetof(zvp_color_shm_t, mode), ctrl, sizeof(ctrl));
    kit_unlock(FS3D_STATE);
    sc3(6, mfd, 0, 0);
}

/* GPU-only picker. The LIRO installer and ping-pong bank writer above are unchanged. */
extern void fs3d_post_render_cb(void);
static volatile struct astra_mbox *fs3d_mbox(volatile struct fs3d_state *s) {
    return astra_mbox_find(pr_hub_find((uint8_t *)(uintptr_t)s->gfxeng));
}
static const char *fs3d_name(volatile struct fs3d_state *s, uint32_t idx) {
    if (idx == 0u) return "Stock";
#ifndef FS3D_NO_BUILTINS
    if (idx < FS3D_BUILTIN_SLOTS) {
        return (const char *)(g_zvp_zplook_default_blob + ZPLOOK_HDR_BYTES + (idx - 1u) * ZPLOOK_ENTRY_BYTES + 32u);
    }
#endif
    uint32_t total = fs3d_total_slots(s);
    if (idx < total) {
        const fs3d_sd_entry_t *sd = (const fs3d_sd_entry_t *)(uintptr_t)s->sd_buf;
#ifdef FS3D_NO_BUILTINS
        return sd[idx - 1u].name;
#else
        return sd[idx - FS3D_BUILTIN_SLOTS].name;
#endif
    }
    return "Stock";
}
static void fs3d_publish(volatile struct fs3d_state *s,volatile struct astra_mbox *m);
static int fs3d_pack_info(uint32_t pack_idx, struct astra_pack_info *out) {
    volatile struct fs3d_state *s = FS3D_STATE;
    if (!s->is_on || !out || pack_idx >= FS3D_PACK_COUNT) return 0;
    out->flags = 0u;
    out->count = (uint16_t)fs3d_pack_len(s, pack_idx);
    if (pack_idx == FS3D_PACK_SD) {
        fs3d_copy_str(out->name, "SD Card LUTs", sizeof(out->name));
        fs3d_copy_str(out->desc, "Custom LUTs on SD:/LUTS", sizeof(out->desc));
        out->flags = ASTRA_PACK_FLAG_SD;
        return 1;
    }
    if (pack_idx == FS3D_PACK_ALL) {
        fs3d_copy_str(out->name, "All Looks", sizeof(out->name));
        fs3d_copy_str(out->desc, "All installed 3D LUTs", sizeof(out->desc));
        out->flags = ASTRA_PACK_FLAG_ALL;
        return 1;
    }
#ifndef FS3D_NO_BUILTINS
    fs3d_copy_str(out->name, FS3D_PACKS[pack_idx].name, sizeof(out->name));
    fs3d_copy_str(out->desc, FS3D_PACKS[pack_idx].desc, sizeof(out->desc));
    return 1;
#else
    return 0;
#endif
}
static int fs3d_set_pack(uint32_t pack_idx) {
    volatile struct fs3d_state *s = FS3D_STATE;
    if (!s->is_on || pack_idx >= FS3D_PACK_COUNT) return 0;
    s->pack = pack_idx;
    uint32_t len = fs3d_pack_len(s, pack_idx);
    uint32_t cur_pos = fs3d_global_to_pack_pos(s, pack_idx, s->idx);
    uint32_t target_pos = (cur_pos > 0u) ? cur_pos : (len > 0u ? 1u : 0u);
    __atomic_store_n(&s->picker.pending, target_pos + 1u, __ATOMIC_RELEASE);
    volatile struct astra_mbox *m = fs3d_mbox(s);
    fs3d_publish(s, m);
    picker_wake(fs3d_obj_api, s->picker.wake_ok);
    return 1;
}
static void fs3d_open(void) {
    volatile struct fs3d_state *s=FS3D_STATE;
    if (!s->is_on) return;
    volatile struct astra_mbox *m=fs3d_mbox(s);
    picker_open(&s->picker,&s->armed,m,2u,fs3d_obj_api);
    fs3d_publish(s,m);
}
static void fs3d_set(uint32_t pos) {
    volatile struct fs3d_state *s=FS3D_STATE;
    if (!s->is_on || pos>=fs3d_pack_slots(s, s->pack)) return;
    __atomic_store_n(&s->picker.pending,pos+1u,__ATOMIC_RELEASE);
    picker_wake(fs3d_obj_api,s->picker.wake_ok);
}
static void fs3d_publish(volatile struct fs3d_state *s,volatile struct astra_mbox *m) {
    if (!m) return;
    uint32_t pack = s->pack < FS3D_PACK_COUNT ? s->pack : FS3D_PACK_ALL;
    uint32_t slots = fs3d_pack_slots(s, pack);
    uint32_t pos = fs3d_global_to_pack_pos(s, pack, s->idx);
    m->fs3d_idx=(uint16_t)pos; m->fs3d_count=(uint16_t)slots;
    m->fs3d_flags=(uint16_t)((s->hook_ready?1u:0u)|(s->pe_block?2u:0u)|(s->install_err?4u:0u)|(s->sd_count?8u:0u));
    astra_mbox_text(m->fs3d_name,fs3d_name(s,s->idx),sizeof(m->fs3d_name));
    m->fs3d_open_fn=(uint32_t)(uintptr_t)&fs3d_open|1u;
    m->fs3d_set_fn=(uint32_t)(uintptr_t)&fs3d_set|1u;
    m->fs3d_pack_idx=(uint8_t)pack;
    m->fs3d_pack_count=(uint8_t)FS3D_PACK_COUNT;
    m->fs3d_pack_info_fn=(uint32_t)(uintptr_t)&fs3d_pack_info|1u;
    m->fs3d_set_pack_fn=(uint32_t)(uintptr_t)&fs3d_set_pack|1u;
    m->fs3d_armed=(uint8_t)!!s->armed;
    __atomic_store_n(&m->fs3d_on,1u,__ATOMIC_RELEASE);
}
static void fs3d_clear(volatile struct astra_mbox *m) {
    if (!m) return;
    m->fs3d_open_fn=0; m->fs3d_set_fn=0; m->fs3d_armed=0; m->fs3d_on=0;
    m->fs3d_pack_info_fn=0; m->fs3d_set_pack_fn=0; m->fs3d_pack_count=0;
    astra_mbox_release(m,2u);
}
__attribute__((used)) void fs3d_post_render_cb(void) {
    volatile struct fs3d_state *s=FS3D_STATE;
    if (s->magic!=FS3D_MAGIC || !s->is_on) return;
    volatile struct astra_mbox *m=fs3d_mbox(s);
    if (picker_stock(&s->picker,fs3d_obj_api,m)) {
        s->picker.stock_wait=1;
        picker_awake(&s->picker,fs3d_obj_api,0);
        fs3d_publish(s,m);
        return;
    }
    uint32_t pack = s->pack < FS3D_PACK_COUNT ? s->pack : FS3D_PACK_ALL;
    uint32_t slots = fs3d_pack_slots(s, pack);
    uint32_t now=picker_now(), id;
    uint32_t pos = fs3d_global_to_pack_pos(s, pack, s->idx);
    if (pos >= slots) pos = 0u;
    if (s->picker.stock_wait) { s->picker.stock_wait=0; s->picker.last_ms=now; }
    picker_timeout(&s->picker,&s->armed,m,2u,now);
    if (!s->picker.pb_ok || ((uint32_t (*)(void))(uintptr_t)fs3d_obj_api[9])()) {
        s->armed=0; astra_mbox_release(m,2u);
    }
    int pack_changed = 0;
    while (picker_pop(&s->picker,&id)) {
        if (id==KEY_LEFT_PRESS) pos = pos ? pos - 1u : slots - 1u;
        else if (id==KEY_RIGHT_PRESS) pos = (pos + 1u >= slots) ? 0u : pos + 1u;
        else if (id==KEY_UP_PRESS || id==KEY_DOWN_PRESS) {
            if (pack == FS3D_PACK_ALL) {
                if (id==KEY_UP_PRESS) pos = pos >= 5u ? pos - 5u : (slots > 5u ? slots + pos - 5u : 0u);
                else pos = (pos + 5u >= slots) ? (slots > 5u ? pos + 5u - slots : 0u) : pos + 5u;
            } else {
                pack = fs3d_next_pack(s, pack, id == KEY_UP_PRESS ? -1 : 1);
                s->pack = pack;
                slots = fs3d_pack_slots(s, pack);
                pos = slots > 1u ? 1u : 0u;
                pack_changed = 1;
            }
        }
    }
    uint32_t pending=__atomic_exchange_n(&s->picker.pending,0u,__ATOMIC_ACQ_REL);
    if (pending && pending<=slots) pos=pending-1u;
    uint32_t next_global = fs3d_pack_to_global(s, pack, pos);
    if (next_global!=s->idx || pending || pack_changed) {
        apply_3d_look(next_global);
        if (!s->install_err) s->idx=next_global;
    }
    picker_awake(&s->picker,fs3d_obj_api,s->armed && !(m && m->astra_active));
    fs3d_publish(s,m);
    if (!s->armed || (m && m->astra_active && (m->astra_view || m->modal_owner!=2u))) return;
    char title[32];
    const char *lbl = "3D LUT";
    if (pack == FS3D_PACK_SD) lbl = "SD LUT";
    else if (pack == FS3D_PACK_ALL) {
#ifdef FS3D_NO_BUILTINS
        lbl = "SD LUT";
#else
        lbl = (s->idx >= FS3D_BUILTIN_SLOTS) ? "SD LUT" : "3D LUT";
#endif
    }
#ifndef FS3D_NO_BUILTINS
    else if (pack < FS3D_CURATED_PACKS) lbl = FS3D_PACKS[pack].title;
#endif
    uint32_t cur_pos = fs3d_global_to_pack_pos(s, pack, s->idx);
    picker_title(title,sizeof(title),lbl,cur_pos,slots > 1u ? slots - 1u : 0u);
    uint32_t prev_p = cur_pos ? cur_pos - 1u : slots - 1u;
    uint32_t next_p = (cur_pos + 1u >= slots) ? 0u : cur_pos + 1u;
    const char *hint = s->pe_block ? "PICTURE EFFECT ON"
                     : s->install_err ? "NOT INSTALLED"
                     : (pack == FS3D_PACK_ALL ? "UP/DN +/-5   SET LOCK" : "UP/DN PACK   SET LOCK");
    picker_draw(fs3d_obj_api,m,title,hint,
        fs3d_name(s,fs3d_pack_to_global(s,pack,prev_p)),
        fs3d_name(s,s->idx),
        fs3d_name(s,fs3d_pack_to_global(s,pack,next_p)),
        s->pe_block||s->install_err);
}
uint32_t fs3d_event_filter(void *ev) {
    volatile struct fs3d_state *s=FS3D_STATE;
    if (s->magic!=FS3D_MAGIC || !s->is_on || !ev) return 0u;
    uint32_t id=*(const volatile uint32_t *)((uintptr_t)ev+4u);
    if (picker_stock(&s->picker,fs3d_obj_api,fs3d_mbox(s))) return 0u;
    uint32_t was_armed=s->armed;
    int consume=picker_input(&s->picker,&s->armed,fs3d_mbox(s),2u,id);
    if (consume || (was_armed && !s->armed)) picker_wake(fs3d_obj_api,s->picker.wake_ok);
    return (uint32_t)consume;
}
void fs3d_life(int on) {
    volatile struct fs3d_state *s=FS3D_STATE;
    if (!on) {
        volatile struct astra_mbox *m=fs3d_mbox(s);
        picker_stop(&s->picker,fs3d_obj_api);
        fs3d_clear(m); s->armed=0; s->is_on=0; __sync_synchronize();
        if (s->gfxeng && s->pr_in_chain) pr_hub_unregister((uint8_t *)(uintptr_t)s->gfxeng,PR_HUB_SLOT_FS3D);
        s->pr_in_chain=0;
        if (s->hook_ready) apply_3d_look(0u);
        fs3d_free_sd(s);
        log_line("fs3d_off",s->idx);
        return;
    }
    uint32_t prev_idx=(s->magic==FS3D_MAGIC)?s->idx:16u;
    uint32_t prev_pack=(s->magic==FS3D_MAGIC && s->pack<FS3D_PACK_COUNT)?s->pack:FS3D_PACK_ALL;
    fs3d_free_sd(s);
    for (unsigned i=0;i<sizeof(*s);i++) ((volatile uint8_t *)s)[i]=0;
    s->is_on=1; s->magic=FS3D_MAGIC;
    fs3d_load_sd(s);
    uint32_t total=fs3d_total_slots(s);
    s->pack=prev_pack;
    s->idx=(prev_idx<total)?prev_idx:(total>16u?16u:(total>1u?1u:0u));
    static const uint8_t fp[16]={0x90,0xf8,0x31,0x32,0xb0,0xb5,0x05,0x46,0x00,0xaf,0x9b,0xb1,0xd0,0xf8,0x2c,0x32};
    s->pr_ok=picker_fp(fs3d_obj_api[1],fp,16);
    if (!s->pr_ok) { fs3d_free_sd(s); s->is_on=0; log_line("fp_fail",0); return; }
    s->picker.wake_ok=picker_wake_init(fs3d_obj_api);
    s->picker.pb_ok=picker_playback_init(fs3d_obj_api);
    picker_env_init(&s->picker,fs3d_obj_api);
    uint8_t *ge=((uint8_t *(*)(void))(uintptr_t)fs3d_obj_api[0])();
    s->gfxeng=(uint32_t)(uintptr_t)ge;
    if (!ge || !pr_hub_register(ge,PR_HUB_SLOT_FS3D,(uint32_t)(uintptr_t)&fs3d_post_render_cb|1u)) {
        fs3d_free_sd(s); s->is_on=0; log_line("slot_fail",0); return;
    }
    s->pr_in_chain=1;
    volatile struct astra_mbox *m=astra_mbox_of(pr_hub_find(ge));
    if (m && m->fs3d_want_pack && (uint32_t)(m->fs3d_want_pack - 1u) < FS3D_PACK_COUNT) {
        s->pack = (uint32_t)(m->fs3d_want_pack - 1u);
        m->fs3d_want_pack = 0u;
        s->idx = fs3d_pack_len(s, s->pack) ? fs3d_pack_to_global(s, s->pack, 1u) : 0u;
    }
    apply_3d_look(s->idx);
    fs3d_open();
    log_line("fs3d_on",s->idx);
}
