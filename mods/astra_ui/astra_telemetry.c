/* Hardware-verified live telemetry, battery reader, native CmnViewProcessDataMgr
 * settings bridge with async settle refresh & write diagnostics, 3-frame integer
 * ease-out menu focus tracker, and editable custom theme storage (ILCE-7M3 FW 4.04). */
#include "astra_telemetry.h"
#include "../ui_test_common/test_io.h"

#define ASTRA_LOG "/tmp_bt/mods/astra_ui.log"

extern const uint32_t astra_obj_api[] __attribute__((visibility("hidden")));
extern const uint32_t astra_view_api[] __attribute__((visibility("hidden")));
extern void astra_widget_entry(void) __attribute__((visibility("hidden")));

#define EXT_SHUTTER  1u
#define EXT_EV       2u
#define EXT_APERTURE 4u
#define EXT_PROCMGR  8u
#define EXT_POWER    16u
#define EXT_UI_WAKE  32u
#define EXT_UPM      64u
#define EXT_MENU     128u
#define EXT_HIST     256u

#define UPM_IDLE_CLEAR_MS 60000u

static const uint8_t anim_dur_tbl[3]  = {160u, 80u, 48u};
static const uint16_t anim_mul_tbl[3] = {1638u, 3276u, 5461u};
static const uint8_t anim_amp_tbl[3]  = {5u, 2u, 0u};

struct astra_runtime {
    uint32_t flags, ext_flags, pend_addr, wake_ms, last_pend_ms, last_poll_ms;
    uint32_t last_iso_poll_ms, last_pb_poll_ms, last_batt_ms, last_mfmt_ms, last_ev_ms;
    uint32_t usb_seed, usb_xfer_until_ms, last_disk_sectors, last_disk_ms;
    uint32_t obj_base, hist_holder, last_hist_ms, hist_cmd_ms, hist_sum;
    uint32_t settle_ms, max_draw_ms, max_gap_ms;
    uint32_t polled, pb_polled, batt_polled, ev_polled, rec_start_ms, rec_time_known;
    uint32_t sh_sync_ms, conflict_until_ms;
    int32_t last_pb;
    void *mgr;
    uint32_t mgr_get, mgr_gray, mgr_vgray, mgr_vdis, mgr_vinv, mgr_set;
    uint64_t sony_valid, sony_gray;
    uint32_t upm_id;
    uint16_t live_fps, sh_last_fps, sh_last_den;
    uint8_t last_menu_tab, settle_pending, settle_slot, upm_ready, upm_awake;
    uint8_t cam_hot, card_full, is_night, disk_init, aux_tick, hist_mine;
    uint8_t sh_last_mode, sh_sync_left, sh_stall;
    char conflict_msg[36];
    /* 3-frame integer ease-out focus highlight state (kept for compatibility). */
    uint8_t focus_init, focus_anim, focus_prev_tab;
    int16_t rail_y, focus_x, focus_y;
    int16_t sony_val[ASTRA_SONY_COUNT];
    /* Live View top-bar velocity-adaptive value transition state. */
    uint32_t anim_ms[ASTRA_ANIM_COUNT];
    int8_t anim_dir[ASTRA_ANIM_COUNT];
    uint8_t anim_spd[ASTRA_ANIM_COUNT];
    /* Reserved editable Custom Theme slot (zero ABI impact on struct astra_state). */
    struct astra_theme custom_theme;
};
_Static_assert(sizeof(struct astra_state) + sizeof(struct astra_runtime) <= ASTRA_CORE_BRIDGE_OFF,
               "AstraUI runtime collides with core bridge BSS");

static struct astra_runtime *runtime(struct astra_state *s)
{
    return (struct astra_runtime *)(void *)(s + 1);
}

static const struct astra_runtime *runtime_ro(const struct astra_state *s)
{
    return (const struct astra_runtime *)(const void *)(s + 1);
}

static int bytes_equal(uint32_t addr, const uint8_t *expected, unsigned n)
{
    const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)(addr & ~1u);
    for (unsigned i = 0; i < n; ++i) if (p[i] != expected[i]) return 0;
    return 1;
}

/* CONFIRMED_A7III, libObj.so 1117453a... . */
static const uint8_t gpu_fp[7][16] = {
    {0x03,0x4b,0x04,0x4a,0x7b,0x44,0x80,0xb5,0x00,0xaf,0x9b,0x58,0x18,0x68,0x80,0xbd},
    {0x90,0xf8,0x31,0x32,0xb0,0xb5,0x05,0x46,0x00,0xaf,0x9b,0xb1,0xd0,0xf8,0x2c,0x32},
    {0x02,0x48,0x80,0xb5,0x78,0x44,0x00,0x68,0x00,0xaf,0x80,0xbd,0xdc,0x53,0xce,0x00},
    {0x2d,0xe9,0xf0,0x47,0x86,0xb0,0x04,0xaf,0x99,0x46,0x04,0x46,0x0d,0x46,0x90,0x46},
    {0x90,0xb5,0x83,0xb0,0x04,0x46,0x00,0xaf,0xfb,0xf7,0x5e,0xff,0x5c,0xb1,0x22,0x78},
    {0x80,0xb5,0x00,0xaf,0xfb,0xf7,0x45,0xff,0x03,0x68,0x5b,0x69,0x98,0x47,0x80,0xbd},
    {0x2d,0xe9,0xf0,0x41,0x82,0xb0,0x0d,0x46,0x02,0xaf,0x04,0x46,0x90,0xf8,0x04,0x14}
};
static const uint8_t redraw_fp[32] = {
    0x98,0xb5,0x00,0xaf,0x1e,0xf7,0x2c,0xe5,0x04,0x46,0x40,0xb1,0x00,0xf1,0x74,0x00,
    0x24,0xf2,0x76,0xfa,0x48,0xf2,0x09,0xfc,0x01,0x23,0x84,0xf8,0x24,0x32,0x98,0xbd
};
static const uint8_t pend_fp[16] = {
    0x04,0x4b,0x80,0xb5,0x7b,0x44,0x00,0xaf,0x18,0x78,0x00,0x38,0x18,0xbf,0x01,0x20
};
/* EventManager UI-thread pipe wakeup: write(ui_pipe_fd, &1, 1) @ libObj.so +0x865224 */
static const uint8_t ui_wake_fp[16] = {
    0x98,0xb5,0x01,0x22,0x0d,0x4c,0x00,0xaf,0x0d,0x4b,0x7c,0x44,0x0d,0x49,0xe3,0x58
};
/* UpmWrapper AutoPowerOff keep-awake API @ libObj.so +0x8f9052/+0x8f903c/+0x8f9010/+0x8f8fe4 */
static const uint8_t upm_fp[4][16] = {
    {0x80,0xb5,0x03,0x46,0x00,0xaf,0x0a,0x46,0x49,0xb1,0x00,0x21,0x2a,0x20,0x11,0x60},
    {0x80,0xb5,0x02,0x46,0x00,0xaf,0x4a,0x20,0x00,0x21,0x0d,0xf4,0x42,0xe2,0xbd,0xe8},
    {0x80,0xb5,0x84,0xb0,0x00,0x23,0x02,0x46,0x02,0x90,0x04,0xaf,0x05,0x49,0x06,0x48},
    {0x80,0xb5,0x84,0xb0,0x00,0x23,0x02,0x46,0x02,0x90,0x04,0xaf,0x05,0x49,0x06,0x48}
};

/* CONFIRMED_A7III, viewUnified2.so f561a1e5... . */
static const uint8_t view_fp[8][16] = {
    {0x80,0xb5,0x16,0x22,0x00,0xaf,0x03,0x23,0xbd,0xe8,0x80,0x40,0x71,0xf6,0x0d,0xbb},
    {0x80,0xb5,0x00,0xaf,0x69,0xf6,0x2c,0xea,0x1b,0x38,0x0b,0x28,0x8c,0xbf,0x00,0x20},
    {0x80,0xb5,0x00,0xaf,0x6d,0xf6,0x94,0xed,0x40,0x28,0x0b,0xd0,0x03,0xdc,0x10,0x28},
    {0x90,0xb5,0x87,0xb0,0x00,0xaf,0x00,0x21,0x38,0x1d,0x77,0xf6,0xf4,0xe8,0x0f,0x48},
    {0x90,0xb5,0x87,0xb0,0x00,0xaf,0x00,0x21,0x38,0x1d,0x77,0xf6,0xcc,0xe8,0x0f,0x48},
    {0x90,0xb5,0x87,0xb0,0x00,0xaf,0x00,0x21,0x38,0x1d,0x90,0xf6,0x44,0xe9,0x0f,0x48},
    {0xf0,0xb5,0x89,0xb0,0x00,0xaf,0x00,0x20,0x0c,0x46,0x39,0x46,0x15,0x46,0x1e,0x46},
    {0xf8,0xb5,0x00,0xaf,0x10,0x4c,0x11,0x4b,0x7c,0x44,0xe6,0x58,0x33,0x68,0x13,0xf0}
};

static const uint8_t menu_fp[20] = {
    0x04,0x4b,0x05,0x4a,0x7b,0x44,0x80,0xb5,0x00,0xaf,
    0x9b,0x58,0x18,0x68,0xc0,0xf3,0x40,0x00,0x80,0xbd
};
static const uint8_t pwr_fp[7][16] = {
    {0x07,0xc6,0x8f,0xe2,0x88,0xca,0x8c,0xe2,0x7c,0xf0,0xbc,0xe5,0,0,0,0},
    {0x07,0xc6,0x8f,0xe2,0x88,0xca,0x8c,0xe2,0x6c,0xf5,0xbc,0xe5,0,0,0,0},
    {0x07,0xc6,0x8f,0xe2,0x87,0xca,0x8c,0xe2,0xd8,0xf6,0xbc,0xe5,0,0,0,0},
    {0x80,0xb5,0x01,0x22,0x00,0xaf,0xbd,0xe8,0x80,0x40,0xfd,0xf7,0xcd,0xbf,0,0},
    {0x07,0xc6,0x8f,0xe2,0x8b,0xca,0x8c,0xe2,0xec,0xf5,0xbc,0xe5,0,0,0,0},
    {0xf8,0xb5,0x0e,0x46,0x00,0xaf,0x01,0x21,0x05,0x4c,0x05,0x46,0xfc,0xf7,0x5e,0xeb},
    {0x07,0xc6,0x8f,0xe2,0x88,0xca,0x8c,0xe2,0xdc,0xf7,0xbc,0xe5,0,0,0,0}
};
static const uint8_t pwr_fp_len[7] = {12u, 12u, 12u, 14u, 12u, 16u, 12u};

/* CmnViewProcessDataMgr vtable slots:
 *   [0] +0x0c getValue, [1] +0x24 isGrayedOut, [2] +0x2c isValueGrayedOut,
 *   [3] +0x38 isValueDisable, [4] +0x40 isValueInvalid, [5] +0x44 setValue */
static const uint8_t mgr_fp[6][16] = {
    {0x98,0xb5,0x00,0xaf,0x14,0x46,0xff,0xf7,0x98,0xfe,0x20,0xb1,0x03,0x68,0x21,0x46},
    {0x80,0xb5,0x00,0xaf,0xff,0xf7,0x3a,0xff,0x18,0xb1,0x03,0x68,0x9b,0x6b,0x98,0x47},
    {0x98,0xb5,0x00,0xaf,0x14,0x46,0xff,0xf7,0x45,0xff,0x20,0xb1,0x03,0x68,0x21,0x46},
    {0x98,0xb5,0x00,0xaf,0x14,0x46,0xff,0xf7,0x69,0xff,0x20,0xb1,0x03,0x68,0x21,0x46},
    {0x98,0xb5,0x00,0xaf,0x14,0x46,0xff,0xf7,0x7f,0xff,0x20,0xb1,0x03,0x68,0x21,0x46},
    {0x98,0xb5,0x00,0xaf,0x14,0x46,0xff,0xf7,0x8b,0xff,0x20,0xb1,0x03,0x68,0x21,0x46}
};

static const uint8_t widget_patch[10] = {0xdf,0xf8,0x08,0xf0,0x00,0xbf,0x00,0xbf,0x00,0xbf};

/* Verified libObj.so FW 4.04 ModelHistogram ("@M05B") & ObjMsg command fingerprints. */
static const uint32_t hist_offs[5] = {
    0x0086aa2eu, 0x003ac55eu, 0x00104be4u, 0x0010303cu, 0x00103764u
};
static const uint8_t hist_fp[5][12] = {
    {0x90,0xb5,0x85,0xb0,0x00,0xaf,0x07,0xf1,0x10,0x03,0x00,0xf1}, /* findModelHolder */
    {0x80,0xb5,0x00,0xaf,0xbd,0xe8,0x80,0x40,0x30,0xf0,0xbb,0xbc}, /* obj_handle(5) */
    {0x11,0xc6,0x8f,0xe2,0x67,0xca,0x8c,0xe2,0xb4,0xfb,0xbc,0xe5}, /* IdGenerator::Get */
    {0x11,0xc6,0x8f,0xe2,0x68,0xca,0x8c,0xe2,0x94,0xfe,0xbc,0xe5}, /* ObjMsg(u,u) */
    {0x11,0xc6,0x8f,0xe2,0x68,0xca,0x8c,0xe2,0xb0,0xf9,0xbc,0xe5}  /* IssueCommandSync */
};

static void hist_cmd(uint32_t base, uint32_t on)
{
    typedef void *(*obj_t)(uint32_t);
    typedef void (*p_t)(void *);
    typedef void (*pu_t)(void *, uint32_t);
    typedef void (*puu_t)(void *, uint32_t, uint32_t);
    typedef void (*pup_t)(void *, uint32_t, const void *);
    typedef int (*sync_t)(void *, void *, void *);
    void *obj = ((obj_t)(uintptr_t)(base + 0x003ac55fu))(5u);
    if (!obj) return;
    uint32_t cmd[4], reply[4], par[4];
    ((puu_t)(uintptr_t)(base + 0x0010303cu))(cmd, 0x3200u, 0x201cu);
    ((p_t)(uintptr_t)(base + 0x00102fd4u))(reply);
    ((pu_t)(uintptr_t)(base + 0x00103ff0u))(par, on ? 1u : 0u);
    ((pup_t)(uintptr_t)(base + 0x00104e18u))(cmd, 0x1050u, par);
    ((p_t)(uintptr_t)(base + 0x00107360u))(par);
    ((pu_t)(uintptr_t)(base + 0x00106454u))(par, 200u);
    ((pup_t)(uintptr_t)(base + 0x00104e18u))(cmd, 0x1051u, par);
    ((p_t)(uintptr_t)(base + 0x00100aecu))(par);
    (void)((sync_t)(uintptr_t)(base + 0x00103764u))(obj, cmd, reply);
    ((p_t)(uintptr_t)(base + 0x00102838u))(reply);
    ((p_t)(uintptr_t)(base + 0x00102838u))(cmd);
}

static unsigned udiv32(unsigned num, unsigned den)
{
    if (!den) return 0u;
    unsigned q = 0u, bit = 1u;
    while (den <= num && !(den & 0x80000000u) && (den << 1) <= num) { den <<= 1; bit <<= 1; }
    while (bit) { if (num >= den) { num -= den; q |= bit; } den >>= 1; bit >>= 1; }
    return q;
}

static void poll_histogram(struct astra_state *s, struct astra_runtime *r, uint32_t now)
{
    if (!(r->ext_flags & EXT_HIST)) return;
    if (!ASTRA_WAVE_ON(s) && !ASTRA_CLIP_ALERT(s)) {
        if (r->hist_mine) { hist_cmd(r->obj_base, 0u); r->hist_mine = 0u; }
        s->valid &= ~ASTRA_VALID_WAVE;
        return;
    }
    if (r->last_hist_ms && now - r->last_hist_ms < 200u) return;
    r->last_hist_ms = now ? now : 1u;

    uint32_t base = r->obj_base;
    if (!r->hist_holder) {
        uint32_t vm = 0u, mm = 0u;
        if (!test_read_self(base + 0x013289f4u, &vm, 4u) || vm < 0x10000u) return;
        if (!test_read_self(vm + 0x18u, &mm, 4u) || mm < 0x10000u) return;
        typedef uint32_t (*id_t)(const char *);
        typedef uint32_t (*find_t)(uint32_t, uint32_t);
        uint32_t id = ((id_t)(uintptr_t)(base + 0x00104be4u))("@M05B");
        if (!id) return;
        uint32_t h = ((find_t)(uintptr_t)(base + 0x0086aa2fu))(mm, id);
        if (h < 0x10000u) return;
        r->hist_holder = h;
    }
    uint32_t model = 0u, vt = 0u;
    if (!test_read_self(r->hist_holder + 0x1cu, &model, 4u) || model < 0x10000u) return;
    if (!test_read_self(model, &vt, 4u) || vt != base + 0x012486f8u) return;

    uint8_t sony_on = 0u;
    uint16_t bins[128];
    if (!test_read_self(model + 0x490u, &sony_on, 1u)) return;
    if (!test_read_self(model + 0x90u, bins, sizeof(bins))) return;

    uint32_t sum = 0u;
    for (unsigned i = 0u; i < 128u; ++i) sum += bins[i];
    if (sum != r->hist_sum) { r->hist_sum = sum; r->hist_cmd_ms = now; }
    if (sony_on) {
        r->hist_mine = 0u;
    } else if (!r->hist_mine || now - r->hist_cmd_ms >= 5000u) {
        hist_cmd(base, 1u);
        r->hist_mine = 1u;
        r->hist_cmd_ms = now;
    }
    if (!sum) return;

    uint32_t acc[ASTRA_WAVE_BINS], peak = 0u, inner_peak = 0u;
    for (unsigned i = 0u; i < ASTRA_WAVE_BINS; ++i) {
        unsigned b0 = udiv32(i * 128u, ASTRA_WAVE_BINS);
        unsigned b1 = udiv32((i + 1u) * 128u, ASTRA_WAVE_BINS);
        if (b1 <= b0) b1 = b0 + 1u;
        if (b1 > 128u) b1 = 128u;
        uint32_t v = 0u;
        for (unsigned j = b0; j < b1; ++j) v += bins[j];
        v = udiv32(v, b1 - b0);
        acc[i] = v;
        if (v > peak) peak = v;
        if (i >= 1u && i + 1u < ASTRA_WAVE_BINS && v > inner_peak) inner_peak = v;
    }
    uint32_t scale = inner_peak ? inner_peak : peak;
    if (!scale) return;
    for (unsigned i = 0u; i < ASTRA_WAVE_BINS; ++i) {
        uint32_t h = udiv32(acc[i] * 255u, scale);
        s->wave[i] = (uint8_t)(h > 255u ? 255u : h);
    }
    s->valid |= ASTRA_VALID_WAVE;
}

/* viewUnified2.so verified ProcIds for all 41 ASTRA_SONY_* slots. */
static const uint16_t sony_proc_id[ASTRA_SONY_COUNT] = {
    /* Video (0..11) */
    0x007u, 0x008u, 0x035u, 0x1dfu, 0x03cu, 0x03du, 0x03eu, 0x03fu, 0x03bu, 0x039u, 0x13cu, 0x016u,
    /* Photo (12..28) */
    0x004u, 0x1c0u, 0x003u, 0x011u, 0x012u, 0x02fu, 0x22au, 0x009u, 0x024u, 0x037u, 0x05au,
    0x124u, 0x215u, 0x019u, 0x02bu, 0x02au, 0x044u,
    /* Look (29..33) */
    0x13fu, 0x028u, 0x19cu, 0x03au, 0x027u,
    /* Setup Hardware (34..40) */
    0x047u, 0x048u, 0x111u, 0x0b1u, 0x107u, 0x0c5u, 0x053u
};

static const uint32_t iso_table[60] = {
    0u, 0u, 50u, 64u, 80u, 80u, 100u, 100u, 125u, 125u,
    160u, 200u, 250u, 320u, 400u, 500u, 640u, 800u, 1000u, 1250u,
    1600u, 2000u, 2500u, 3200u, 4000u, 5000u, 6400u, 8000u, 10000u, 12800u,
    16000u, 20000u, 25600u, 32000u, 40000u, 51200u, 64000u, 80000u, 102400u, 128000u,
    160000u, 204800u, 256000u, 320000u, 409600u, 16000u, 20000u, 25600u, 32000u, 40000u,
    51200u, 64000u, 80000u, 102400u, 128000u, 160000u, 204800u, 256000u, 320000u, 409600u
};

/* Flat zero-relocation candidate cycle pool for all writable Sony settings.
 * MREC covers all 31 FW 4.04 values (4K + XAVC S HD + AVCHD, NTSC & PAL);
 * astra_sony_options() filters out isValueDisable/isValueInvalid entries so
 * only valid options for the active file format and region appear. */
static const uint8_t cycle_pool[] = {
    /*  0: MFMT (4)   */ 5u, 4u, 0u, 1u,
    /*  4: MREC (31)  */ 17u, 16u, 23u, 22u, 20u, 19u,
                         25u, 38u, 21u, 40u, 15u, 28u, 29u, 27u,
                         24u, 39u, 18u, 41u, 30u, 31u, 26u,
                         6u, 0u, 2u, 8u, 10u, 7u, 1u, 3u, 9u, 11u,
    /* 35: MEXP (4)   */ 3u, 0u, 1u, 2u,
    /* 39: ONOFF (2)  */ 0u, 1u,
    /* 41: AUDIO (17) */ 0u, 2u, 4u, 6u, 8u, 10u, 12u, 14u, 16u, 18u, 20u, 22u, 24u, 26u, 28u, 30u, 31u,
    /* 58: MSTDY (4)  */ 3u, 2u, 0u, 1u,
    /* 62: SQUAL (5)  */ 0u, 1u, 2u, 3u, 4u,
    /* 67: ASPECT (4) */ 0u, 1u, 2u, 3u,
    /* 71: FMODE (5)  */ 0u, 1u, 2u, 4u, 6u,
    /* 76: FAREA (5)  */ 0u, 1u, 2u, 3u, 4u,
    /* 81: FACE (3)   */ 0u, 2u, 1u,
    /* 84: DRIVE (5)  */ 0u, 2u, 3u, 4u, 5u,
    /* 89: METER (8)  */ 0u, 2u, 1u, 3u, 6u, 7u, 8u, 9u,
    /* 97: ISO (10)   */ 1u, 7u, 11u, 14u, 17u, 20u, 23u, 26u, 29u, 32u,
    /*107: PP (11)    */ 10u, 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u,
    /*118: CSTYLE (13)*/ 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 13u,
    /*131: GAMMA (6)  */ 0u, 1u, 2u, 3u, 4u, 5u,
    /*137: AFSPD (3)  */ 0u, 1u, 2u,
    /*140: HISONR (4) */ 3u, 2u, 1u, 0u,
    /*144: AUTOREV(4) */ 3u, 2u, 1u, 0u,
    /*148: PEAKLV (4) */ 3u, 0u, 1u, 2u,
    /*152: PEAKCL (3) */ 0u, 1u, 2u,
    /*155: ZEBRA (11) */ 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u,
    /*166: PWRSAV (6) */ 5u, 4u, 3u, 2u, 1u, 0u,
    /*172: FINDER (3) */ 0u, 1u, 2u,
    /*175: APSC (3)   */ 0u, 1u, 2u
};
static const struct { uint8_t off, len; } cycle_span[ASTRA_SONY_COUNT] = {
    /* Video (0..11) */
    {  0u,  4u}, /* MFMT */
    {  4u, 31u}, /* MREC */
    { 35u,  4u}, /* MEXP */
    { 39u,  2u}, /* PROXY */
    { 39u,  2u}, /* AUDIO_REC */
    { 41u, 17u}, /* AUDIO */
    { 39u,  2u}, /* AUDIO_OUT */
    { 39u,  2u}, /* WIND */
    { 39u,  2u}, /* SLOWSHT */
    { 58u,  4u}, /* STEADY_M */
    {137u,  3u}, /* AF_SPEED */
    { 39u,  2u}, /* AF_TRACK */
    /* Photo (12..28) */
    { 62u,  5u}, /* SQUAL */
    { 39u,  2u}, /* RAW_TYPE */
    { 67u,  4u}, /* ASPECT */
    { 71u,  5u}, /* FMODE */
    { 76u,  5u}, /* FAREA */
    { 81u,  3u}, /* FACE */
    { 39u,  2u}, /* SUBJECT */
    { 84u,  5u}, /* DRIVE */
    { 89u,  8u}, /* METER */
    { 39u,  2u}, /* SILENT */
    { 39u,  2u}, /* EFCS */
    { 39u,  2u}, /* STEADY_S */
    {175u,  3u}, /* APSC */
    { 97u, 10u}, /* ISO */
    {140u,  4u}, /* HI_ISO_NR */
    { 39u,  2u}, /* LONG_NR */
    {144u,  4u}, /* AUTO_REV */
    /* Look (29..33) */
    {107u, 11u}, /* PP */
    {118u, 13u}, /* CSTYLE */
    {131u,  6u}, /* GAMMA */
    { 39u,  2u}, /* CSPACE */
    {  0u,  0u}, /* DRO (read-only) */
    /* Setup Hardware (34..40) */
    {148u,  4u}, /* PEAK_LVL */
    {152u,  3u}, /* PEAK_COL */
    {155u, 11u}, /* ZEBRA */
    {166u,  6u}, /* POWERSAVE */
    { 39u,  2u}, /* TOUCH_OP */
    { 39u,  2u}, /* REC_MEDIA */
    {172u,  3u}  /* FINDER_LCD */
};

static const uint8_t *cycle_list(unsigned slot, unsigned *len)
{
    if (slot >= ASTRA_SONY_COUNT || !cycle_span[slot].len) {
        *len = 0u;
        return (const uint8_t *)0;
    }
    *len = cycle_span[slot].len;
    return &cycle_pool[cycle_span[slot].off];
}

static uint16_t fps_from_mrec(int32_t mrec)
{
    switch (mrec) {
    case 8: case 10: case 15: case 16: case 17: return 24u;
    case 9: case 11: case 18: case 19: case 20: case 35: case 41: return 25u;
    case 21: case 22: case 23: case 34: case 40: return 30u;
    case 1: case 3: case 5: case 7: case 24: case 33: case 39: return 50u;
    case 0: case 2: case 4: case 6: case 25: case 32: case 38: return 60u;
    case 26: case 30: case 31: return 100u;
    case 27: case 28: case 29: return 120u;
    default: return 0u;
    }
}

/* Nominal Sony 1/3-stop movie shutter denominators (1/8000 .. 1/4). */
static const uint16_t sh_dens[34] = {
    8000u, 6400u, 5000u, 4000u, 3200u, 2500u, 2000u, 1600u, 1250u, 1000u, 800u, 640u,
    500u, 400u, 320u, 250u, 200u, 160u, 125u, 100u, 80u, 60u, 50u, 40u,
    30u, 25u, 20u, 15u, 13u, 10u, 8u, 6u, 5u, 4u
};
static const uint16_t sh_angle_req_x10[5] = { 0u, 1800u, 900u, 3600u, 1728u };

static uint32_t fps_to_milli(uint32_t fps)
{
    if (fps == 24u)  return 23976u;
    if (fps == 30u)  return 29970u;
    if (fps == 60u)  return 59940u;
    if (fps == 120u) return 119880u;
    return fps * 1000u;
}

static uint32_t sh_angle_x10(uint32_t fps_milli, uint32_t num, uint32_t den)
{
    if (!fps_milli || !num || !den) return 0u;
    /* Effective angle in tenths of a degree: 3600 * (fps_milli/1000) * (num/den). */
    uint32_t n = 36u * fps_milli;
    if (num > 1u) {
        if (num > 100u) return 3600u;
        n *= num;
    }
    uint32_t d = 10u * den;
    return udiv32(n + (d >> 1), d);
}

static uint16_t sh_pick_den(uint32_t fps, unsigned angle_mode)
{
    if (!fps || angle_mode == 0u || angle_mode >= 5u) return 0u;
    uint32_t fm = fps_to_milli(fps);
    uint32_t req = sh_angle_req_x10[angle_mode];
    uint32_t best_d = 0xffffffffu, best_eff = 0u;
    uint16_t best_den = 0u;
    for (unsigned i = 0u; i < 34u; ++i) {
        uint32_t eff = sh_angle_x10(fm, 1u, sh_dens[i]);
        if (eff > 3600u) continue;
        uint32_t d = eff > req ? (eff - req) : (req - eff);
        if (d < best_d || (d == best_d && eff < best_eff)) {
            best_d = d;
            best_eff = eff;
            best_den = sh_dens[i];
        }
    }
    return best_den;
}

void astra_shutter_sync_reset(struct astra_state *s)
{
    if (!s) return;
    struct astra_runtime *r = runtime(s);
    r->sh_last_mode = 0xffu;
    r->sh_last_fps = 0u;
    r->sh_sync_left = 16u;
    r->sh_stall = 0u;
    r->sh_sync_ms = 0u;
}

void astra_shutter_angle_info(const struct astra_state *s, unsigned *deg_x10, int *locked)
{
    if (deg_x10) *deg_x10 = 0u;
    if (locked) *locked = 0;
    if (!s) return;
    uint32_t fps = astra_sony_fps(s);
    if (!fps || !(s->valid & ASTRA_VALID_SHUTTER) || !s->shutter_den || !s->shutter_num) return;
    uint32_t eff = sh_angle_x10(fps_to_milli(fps), s->shutter_num, s->shutter_den);
    if (eff > 9999u) eff = 9999u;
    if (deg_x10) *deg_x10 = eff;
    unsigned mode = ASTRA_SHUTTER_ANGLE(s);
    if (mode > 0u && mode < 5u && locked) {
        uint16_t tgt = sh_pick_den(fps, mode);
        if (s->shutter_num == 1u && s->shutter_den == tgt) {
            *locked = 1;
        } else {
            uint32_t req = sh_angle_req_x10[mode];
            uint32_t d = eff > req ? (eff - req) : (req - eff);
            *locked = (d <= 150u) ? 1 : 0;
        }
    }
}

void astra_telemetry_note_conflict(struct astra_state *s, const char *msg)
{
    if (!s || !msg) return;
    struct astra_runtime *r = runtime(s);
    unsigned i = 0u;
    while (i < 35u && msg[i]) { r->conflict_msg[i] = msg[i]; ++i; }
    r->conflict_msg[i] = 0;
    r->conflict_until_ms = s->tick_ms + 3200u;
    astra_telemetry_wake(s, s->tick_ms);
}

int astra_telemetry_conflict_toast(const struct astra_state *s, char out[36])
{
    if (!s || !out) return 0;
    const struct astra_runtime *r = runtime_ro(s);
    if (!r->conflict_until_ms || !r->conflict_msg[0]) return 0;
    if ((int32_t)(r->conflict_until_ms - s->tick_ms) <= 0) return 0;
    unsigned i = 0u;
    while (i < 35u && r->conflict_msg[i]) { out[i] = r->conflict_msg[i]; ++i; }
    out[i] = 0;
    return i > 0u;
}

static int ensure_mgr(struct astra_runtime *r);

/* Auto-sync Sony shutter speed via verified CmnViewProcessDataMgr::setValue(0x15b, 1=faster/0=slower)
 * ONLY when FPS or Shutter Angle preset changes, never while recording or fighting manual dial tweaks. */
static void poll_shutter_angle(struct astra_state *s, struct astra_runtime *r, uint32_t now)
{
    unsigned mode = ASTRA_SHUTTER_ANGLE(s);
    if (!mode || !(s->valid & ASTRA_VALID_MODE) || !s->mode || s->recording || !r->live_fps) {
        r->sh_sync_left = 0u;
        return;
    }
    if (mode != r->sh_last_mode || r->live_fps != r->sh_last_fps) {
        r->sh_last_mode = (uint8_t)mode;
        r->sh_last_fps = r->live_fps;
        r->sh_sync_left = 16u;
        r->sh_stall = 0u;
        r->sh_last_den = 0u;
    }
    if (!r->sh_sync_left || !(s->valid & ASTRA_VALID_SHUTTER) || !s->shutter_den) return;
    if (r->sh_sync_ms && now - r->sh_sync_ms < 120u) return;

    uint16_t tgt = sh_pick_den(r->live_fps, mode);
    if (!tgt) { r->sh_sync_left = 0u; return; }
    if (s->shutter_num == 1u && s->shutter_den == tgt) {
        r->sh_sync_left = 0u;
        return;
    }
    /* Detect stall (e.g., Movie Program/Aperture auto mode where shutter cannot be stepped). */
    if (r->sh_last_den && s->shutter_den == r->sh_last_den) {
        if (++r->sh_stall >= 3u) { r->sh_sync_left = 0u; return; }
    } else {
        r->sh_stall = 0u;
    }
    if (!ensure_mgr(r) || !r->mgr_set) { r->sh_sync_left = 0u; return; }

    /* Current exposure = num/den; target = 1/tgt. Need faster if num/den > 1/tgt <=> num*tgt > den. */
    int faster = (s->shutter_num * (uint32_t)tgt > s->shutter_den) ? 1 : 0;
    typedef int (*set_t)(void *, uint32_t, uint32_t);
    (void)((set_t)(uintptr_t)r->mgr_set)(r->mgr, 0x15bu, faster ? 1u : 0u);
    r->sh_last_den = (uint16_t)(s->shutter_den > 65535u ? 65535u : s->shutter_den);
    r->sh_sync_ms = now ? now : 1u;
    --r->sh_sync_left;
}

static void notify_ui_thread(const struct astra_runtime *r)
{
    if (__atomic_load_n(&r->ext_flags, __ATOMIC_ACQUIRE) & EXT_UI_WAKE)
        ((void (*)(void))(uintptr_t)astra_obj_api[9])();
}

static void trigger_anim(struct astra_state *s, struct astra_runtime *r,
                         unsigned kind, int dir, uint32_t now)
{
    if (kind >= ASTRA_ANIM_COUNT) return;
    uint32_t stamp = now ? now : 1u;
    uint32_t prev = r->anim_ms[kind];
    uint8_t spd = 0u;
    if (prev) {
        uint32_t gap = stamp - prev;
        if (gap < 110u) spd = 2u;
        else if (gap < 240u) spd = 1u;
    }
    r->anim_ms[kind] = stamp;
    r->anim_dir[kind] = (int8_t)(dir >= 0 ? 1 : -1);
    r->anim_spd[kind] = spd;
    astra_telemetry_wake(s, now);
}

static void init_custom_theme(struct astra_theme *t)
{
    /* Editable emerald/teal cinema dark default for Custom Theme slot. */
    t->canvas           = (struct astra_color){11, 16, 21, 255};
    t->rail_bg          = (struct astra_color){7, 11, 15, 255};
    t->card_bg          = (struct astra_color){20, 28, 36, 255};
    t->card_sel         = (struct astra_color){30, 46, 58, 255};
    t->card_border      = (struct astra_color){36, 50, 62, 255};
    t->card_bevel       = (struct astra_color){52, 72, 88, 255};
    t->divider          = (struct astra_color){26, 36, 46, 255};
    t->text_primary     = (struct astra_color){244, 248, 252, 255};
    t->text_secondary   = (struct astra_color){188, 204, 218, 255};
    t->text_muted       = (struct astra_color){108, 126, 142, 255};
    t->accent_primary   = (struct astra_color){16, 185, 129, 255};
    t->accent_secondary = (struct astra_color){56, 189, 248, 255};
    t->toggle_on        = (struct astra_color){16, 185, 129, 255};
    t->toggle_off       = (struct astra_color){40, 52, 64, 255};
    t->icon_active      = (struct astra_color){244, 248, 252, 255};
    t->icon_inactive    = (struct astra_color){116, 134, 150, 255};
}

static int ensure_mgr(struct astra_runtime *r)
{
    if (r->mgr && r->mgr_get) return 1;
    if (!(r->ext_flags & EXT_PROCMGR)) return 0;
    void *m = ((void *(*)(void))(uintptr_t)astra_view_api[7])();
    if (!m || ((uintptr_t)m & 3u)) return 0;
    const volatile uint32_t *vt = *(const volatile uint32_t *const volatile *)m;
    if (!vt || ((uintptr_t)vt & 3u)) return 0;
    uint32_t f_get   = vt[3];
    uint32_t f_gray  = vt[9];
    uint32_t f_vgray = vt[11];
    uint32_t f_vdis  = vt[14];
    uint32_t f_vinv  = vt[16];
    uint32_t f_set   = vt[17];
    if (!f_get || !bytes_equal(f_get, mgr_fp[0], 16)) return 0;
    r->mgr = m;
    r->mgr_get   = f_get;
    r->mgr_gray  = (f_gray  && bytes_equal(f_gray,  mgr_fp[1], 16)) ? f_gray  : 0u;
    r->mgr_vgray = (f_vgray && bytes_equal(f_vgray, mgr_fp[2], 16)) ? f_vgray : 0u;
    r->mgr_vdis  = (f_vdis  && bytes_equal(f_vdis,  mgr_fp[3], 16)) ? f_vdis  : 0u;
    r->mgr_vinv  = (f_vinv  && bytes_equal(f_vinv,  mgr_fp[4], 16)) ? f_vinv  : 0u;
    r->mgr_set   = (f_set   && bytes_equal(f_set,   mgr_fp[5], 16)) ? f_set   : 0u;
    return 1;
}

static void poll_sony_slot(struct astra_state *s, struct astra_runtime *r,
                           unsigned slot, int check_gray, uint32_t now)
{
    if (slot >= ASTRA_SONY_COUNT || !r->mgr || !r->mgr_get) return;
    typedef int (*get_t)(void *, uint32_t, int32_t *);
    typedef int (*gray_t)(void *, uint32_t);
    get_t fn_get = (get_t)(uintptr_t)r->mgr_get;
    uint32_t pid = (uint32_t)sony_proc_id[slot];
    int32_t v = -1;
    if (fn_get(r->mgr, pid, &v)) {
        r->sony_val[slot] = (int16_t)v;
        r->sony_valid |= 1ull << slot;
        if (slot == ASTRA_SONY_ISO && v >= 1 && v < 60) {
            uint32_t new_iso = iso_table[v];
            if ((s->valid & ASTRA_VALID_ISO) && new_iso != s->iso && r->polled)
                trigger_anim(s, r, ASTRA_ANIM_ISO, new_iso > s->iso ? 1 : -1, now);
            s->iso = new_iso;
            s->valid |= ASTRA_VALID_ISO;
        } else if (slot == ASTRA_SONY_MREC) {
            uint16_t new_fps = fps_from_mrec(v);
            if (r->live_fps && new_fps && new_fps != r->live_fps && r->polled)
                trigger_anim(s, r, ASTRA_ANIM_FPS, new_fps > r->live_fps ? 1 : -1, now);
            r->live_fps = new_fps;
        }
    } else r->sony_valid &= ~(1ull << slot);
    if (check_gray && r->mgr_gray) {
        gray_t fn_gray = (gray_t)(uintptr_t)r->mgr_gray;
        if (fn_gray(r->mgr, pid)) r->sony_gray |= 1ull << slot;
        else r->sony_gray &= ~(1ull << slot);
    }
}

static void poll_tab_slots(struct astra_state *s, struct astra_runtime *r,
                           unsigned tab, uint32_t now)
{
    if (!ensure_mgr(r)) return;
    unsigned first = 0u, last = 0u;
    if (tab == ASTRA_VIDEO)         { first = 0u;  last = 11u; }
    else if (tab == ASTRA_CAMERA)   { first = 12u; last = 28u; }
    else if (tab == ASTRA_LOOK)     { first = 29u; last = 33u; }
    else if (tab == ASTRA_SETTINGS) { first = 34u; last = 40u; }
    else return;
    for (unsigned i = first; i <= last && i < ASTRA_SONY_COUNT; ++i)
        poll_sony_slot(s, r, i, 1, now);
}

static int32_t div3_round(uint32_t a)
{
    uint32_t num = a * 10u + 1u;
    uint32_t q = 0u;
    while (num >= 3u) { num -= 3u; ++q; }
    return (int32_t)q;
}

static void poll_meter(struct astra_state *s, struct astra_runtime *r, uint32_t now)
{
    if (r->ev_polled && now - r->last_ev_ms < 100u) return;
    r->last_ev_ms = now;
    r->ev_polled = 1u;

    int got = 0;
    int32_t tenths = 0;

    /* Primary: Sony's live metered exposure error ("M.M.") via getModelInfo("@M00B", 0x2f). */
    if (r->ext_flags & EXT_POWER) {
        typedef void (*ctor_t)(void *, uint32_t);
        typedef void (*dtor_t)(void *);
        typedef int  (*gmi_t)(const char *, int, void *, const void *);
        typedef void *(*find_t)(void *, uint32_t);
        ctor_t fn_ctor = (ctor_t)(uintptr_t)astra_view_api[8];
        dtor_t fn_dtor = (dtor_t)(uintptr_t)astra_view_api[9];
        gmi_t  fn_gmi  = (gmi_t)(uintptr_t)astra_view_api[10];
        find_t fn_find = (find_t)(uintptr_t)astra_view_api[11];
        uint32_t out[8];
        fn_ctor(out, 0u);
        if (fn_gmi("@M00B", 0x2f, out, (const void *)0)) {
            void *n_st  = fn_find(out, 0x19du);
            void *n_err = fn_find(out, 0x19eu);
            void *n_stp = fn_find(out, 0x1a0u);
            if (n_st && n_err && n_stp) {
                int32_t st  = *(const int32_t *)((const uint8_t *)n_st + 0x10u);
                int32_t raw = *(const int32_t *)((const uint8_t *)n_err + 0x10u);
                uint32_t unit = *(const uint32_t *)((const uint8_t *)n_stp + 0x10u);
                if (st != 1 && unit <= 2u) {
                    int32_t e = (int8_t)(raw & 0xff);
                    uint32_t a = (uint32_t)(e < 0 ? -e : e);
                    int32_t mag = unit == 1u ? div3_round(a)
                                : unit == 0u ? (int32_t)((a * 10u + 2u) >> 2)
                                             : (int32_t)(a * 5u);
                    tenths = e < 0 ? -mag : mag;
                    got = 1;
                }
            }
        }
        fn_dtor(out);
    }

    /* Fallback: Exposure compensation bias (1/3-stop units) when M.M. is inactive (P/A/S). */
    if (!got && (r->ext_flags & EXT_EV)) {
        int32_t bias = ((int32_t (*)(void))(uintptr_t)astra_view_api[5])();
        if (bias >= -15 && bias <= 15) {
            uint32_t a = (uint32_t)(bias < 0 ? -bias : bias);
            int32_t mag = div3_round(a);
            tenths = bias < 0 ? -mag : mag;
            got = 1;
        }
    }

    if (got) {
        if (tenths < -50) tenths = -50;
        if (tenths > 50) tenths = 50;
        s->ev_tenths = tenths;
        s->valid |= ASTRA_VALID_EV;
    } else {
        s->valid &= ~ASTRA_VALID_EV;
    }
}

static void poll_battery(struct astra_state *s, struct astra_runtime *r, uint32_t now)
{
    if (!(r->ext_flags & EXT_POWER)) return;
    if (r->batt_polled && now - r->last_batt_ms < 5000u) return;
    r->last_batt_ms = now;
    r->batt_polled = 1u;

    typedef void (*ctor_t)(void *, uint32_t);
    typedef void (*dtor_t)(void *);
    typedef int  (*gmi_t)(const char *, int, void *, const void *);
    typedef void *(*find_t)(void *, uint32_t);
    typedef void *(*new_t)(uint32_t);
    typedef void *(*pint_t)(void *, int32_t);
    typedef void (*add_t)(void *, uint32_t, void *);

    ctor_t fn_ctor = (ctor_t)(uintptr_t)astra_view_api[8];
    dtor_t fn_dtor = (dtor_t)(uintptr_t)astra_view_api[9];
    gmi_t  fn_gmi  = (gmi_t)(uintptr_t)astra_view_api[10];
    find_t fn_find = (find_t)(uintptr_t)astra_view_api[11];
    new_t  fn_new  = (new_t)(uintptr_t)astra_view_api[12];
    pint_t fn_pint = (pint_t)(uintptr_t)astra_view_api[13];
    add_t  fn_add  = (add_t)(uintptr_t)astra_view_api[14];

    uint32_t out1[8], out2[8], in[8];
    int pct = -1;
    fn_ctor(out1, 0u);
    if (fn_gmi("model/POWER", 0, out1, (const void *)0)) {
        void *n_type = fn_find(out1, 0x100u);
        void *n_slot = fn_find(out1, 0x105u);
        if (n_type && n_slot) {
            int32_t ptype = *(const int32_t *)((const uint8_t *)n_type + 0x10u);
            int32_t slot  = *(const int32_t *)((const uint8_t *)n_slot + 0x10u);
            if (ptype == 2 && slot >= 0 && slot <= 4) {
                fn_ctor(in, 0u);
                void *param = fn_new(0x14u);
                if (param) {
                    fn_pint(param, slot);
                    fn_add(in, 0x107u, param);
                    fn_ctor(out2, 0u);
                    if (fn_gmi("model/POWER", 1, out2, in)) {
                        void *n_ok  = fn_find(out2, 0x108u);
                        void *n_mod = fn_find(out2, 0x10bu);
                        void *n_pct = fn_find(out2, 0x10cu);
                        if (n_ok && n_mod && n_pct) {
                            int32_t ok  = *(const int32_t *)((const uint8_t *)n_ok + 0x10u);
                            int32_t mod = *(const int32_t *)((const uint8_t *)n_mod + 0x10u);
                            int32_t val = *(const int32_t *)((const uint8_t *)n_pct + 0x10u);
                            if (ok == 1 && mod == 2 && val >= 0 && val <= 100) pct = val;
                        }
                    }
                    fn_dtor(out2);
                }
                fn_dtor(in);
            }
        }
    }
    fn_dtor(out1);
    if (pct >= 0) {
        s->battery_pct = (uint32_t)pct;
        s->valid |= ASTRA_VALID_BATTERY;
    }
}

void astra_telemetry_poll_battery(struct astra_state *s, uint32_t now)
{
    if (!s) return;
    poll_battery(s, runtime(s), now);
}

static unsigned tel_udiv(unsigned num, unsigned den)
{
    if (!den) return 0u;
    unsigned q = 0u, bit = 1u;
    while (den <= num && !(den & 0x80000000u) && (den << 1) <= num) { den <<= 1; bit <<= 1; }
    while (bit) {
        if (num >= den) { num -= den; q |= bit; }
        den >>= 1; bit >>= 1;
    }
    return q;
}

/* Camera thermal caution flag via verified viewUnified2.so ACT_IconCautionTemp query:
 * getModelInfo("@M05F", 1, out, 0) -> key 0x12016008 != 0. */
static void poll_thermal(struct astra_state *s, struct astra_runtime *r)
{
    (void)s;
    if (!(r->ext_flags & EXT_POWER)) return;

    typedef void (*ctor_t)(void *, uint32_t);
    typedef void (*dtor_t)(void *);
    typedef int  (*gmi_t)(const char *, int, void *, const void *);
    typedef void *(*find_t)(void *, uint32_t);
    ctor_t fn_ctor = (ctor_t)(uintptr_t)astra_view_api[8];
    dtor_t fn_dtor = (dtor_t)(uintptr_t)astra_view_api[9];
    gmi_t  fn_gmi  = (gmi_t)(uintptr_t)astra_view_api[10];
    find_t fn_find = (find_t)(uintptr_t)astra_view_api[11];

    uint32_t out[8];
    fn_ctor(out, 0u);
    if (fn_gmi("@M05F", 1, out, (const void *)0)) {
        void *node = fn_find(out, 0x12016008u);
        if (node) {
            int32_t v = *(const int32_t *)((const uint8_t *)node + 0x10u);
            r->cam_hot = (v != 0) ? 1u : 0u;
        }
    }
    fn_dtor(out);
}

/* Camera local wall-clock hour via CLOCK_REALTIME (syscall 263, clk_id=0):
 * 00:00..04:59 -> automatic Midnight Nightcap (only when clock > 2020-01-01). */
static void poll_clock(struct astra_runtime *r)
{
    long ts[2] = {0, 0};
    if (cs_sc3(CS_NR_CLOCKGET, 0 /* CLOCK_REALTIME */, (long)ts, 0) == 0 &&
        ts[0] > 1577836800L) {
        uint32_t sec = (uint32_t)ts[0];
        uint32_t days = tel_udiv(sec, 86400u);
        uint32_t sod = sec - days * 86400u;
        uint32_t hr = tel_udiv(sod, 3600u);
        r->is_night = (hr < 5u) ? 1u : 0u;
    } else {
        r->is_night = 0u;
    }
}

/* Read-only SD card free-space check via /proc/mounts + statfs64 (syscall 266).
 * Only runs when NOT in USB mode, every 10 seconds. Flags card_full when <10% free. */
static int eq_tok(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { ++a; ++b; }
    return !*a && !*b;
}

static void poll_card_full(struct astra_runtime *r)
{
    int fd = (int)cs_sc3(CS_NR_OPEN, (long)"/proc/mounts", 0, 0);
    if (fd < 0) { r->card_full = 0u; return; }
    char chunk[512], line[256];
    unsigned n = 0u;
    int overflow = 0, found_full = 0, found_any = 0;
    for (unsigned reads = 0u; reads < 32u; ++reads) {
        long got = cs_sc3(CS_NR_READ, fd, (long)chunk, sizeof(chunk));
        if (got <= 0) break;
        for (long i = 0; i < got; ++i) {
            char c = chunk[i];
            if (c == '\n') {
                line[n] = 0;
                if (!overflow) {
                    char *f[4]; unsigned nf = 0u; char *p = line;
                    while (*p && nf < 4u) {
                        while (*p == ' ') ++p;
                        if (!*p) break;
                        f[nf++] = p;
                        while (*p && *p != ' ') ++p;
                        if (*p) *p++ = 0;
                    }
                    if (nf >= 3u &&
                        (eq_tok(f[0], "/dev/mmcb1") || eq_tok(f[0], "/dev/mmca1")) &&
                        (eq_tok(f[2], "vfat") || eq_tok(f[2], "exfat"))) {
                        uint8_t st[96];
                        for (unsigned k = 0u; k < sizeof(st); ++k) st[k] = 0u;
                        if (cs_sc3(266 /* statfs64 */, (long)f[1], 88, (long)st) == 0) {
                            uint64_t blocks = *(const uint64_t *)(const void *)(st + 8u);
                            uint64_t bavail = *(const uint64_t *)(const void *)(st + 24u);
                            if (blocks > 0ull) {
                                found_any = 1;
                                if (bavail * 10ull < blocks) found_full = 1;
                            }
                        }
                    }
                }
                n = 0u; overflow = 0;
            } else if (n < sizeof(line) - 1u) line[n++] = c;
            else overflow = 1;
        }
    }
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
    r->card_full = (found_any && found_full) ? 1u : 0u;
}

/* Read-only /proc/diskstats sector counter for mmca1/mmcb1 during USB Mass Storage.
 * Detects real host read/write transfer bursts without ever touching the SD card device. */
static uint32_t parse_u32_tok(const char **pp)
{
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') ++p;
    uint32_t v = 0u;
    while (*p >= '0' && *p <= '9') { v = v * 10u + (uint32_t)(*p - '0'); ++p; }
    *pp = p;
    return v;
}

static void poll_usb_diskstats(struct astra_runtime *r, uint32_t now)
{
    if (r->disk_init && now - r->last_disk_ms < 200u) return;
    r->last_disk_ms = now;

    int fd = (int)cs_sc3(CS_NR_OPEN, (long)"/proc/diskstats", 0, 0);
    if (fd < 0) return;
    char chunk[512], line[192];
    unsigned n = 0u;
    int overflow = 0, seen = 0;
    uint32_t sectors = 0u;
    for (unsigned reads = 0u; reads < 32u; ++reads) {
        long got = cs_sc3(CS_NR_READ, fd, (long)chunk, sizeof(chunk));
        if (got <= 0) break;
        for (long i = 0; i < got; ++i) {
            char c = chunk[i];
            if (c == '\n') {
                line[n] = 0;
                if (!overflow) {
                    const char *p = line;
                    (void)parse_u32_tok(&p); /* major */
                    (void)parse_u32_tok(&p); /* minor */
                    while (*p == ' ' || *p == '\t') ++p;
                    char dev[16]; unsigned dn = 0u;
                    while (*p && *p != ' ' && *p != '\t' && dn < 15u) dev[dn++] = *p++;
                    dev[dn] = 0;
                    if (eq_tok(dev, "mmcb1") || eq_tok(dev, "mmca1") ||
                        eq_tok(dev, "mmcb") || eq_tok(dev, "mmca")) {
                        (void)parse_u32_tok(&p); /* reads_completed */
                        (void)parse_u32_tok(&p); /* reads_merged */
                        uint32_t rsec = parse_u32_tok(&p);
                        (void)parse_u32_tok(&p); /* read_ms */
                        (void)parse_u32_tok(&p); /* writes_completed */
                        (void)parse_u32_tok(&p); /* writes_merged */
                        uint32_t wsec = parse_u32_tok(&p);
                        sectors += rsec + wsec;
                        seen = 1;
                    }
                }
                n = 0u; overflow = 0;
            } else if (n < sizeof(line) - 1u) line[n++] = c;
            else overflow = 1;
        }
    }
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
    if (!seen) return;
    if (r->disk_init && sectors != r->last_disk_sectors) {
        r->usb_xfer_until_ms = now + 1100u;
    }
    r->last_disk_sectors = sectors;
    r->disk_init = 1u;
}

void astra_usb_on_connect(struct astra_state *s, uint32_t now)
{
    if (!s) return;
    struct astra_runtime *r = runtime(s);
    uint32_t h = (now ^ (r->usb_seed * 1664525u + 1013904223u)) ^ (s->draw_count * 2654435761u) ^ (s->pet_photos * 40503u);
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15;
    if (!h) h = 0x5a5a1234u;
    r->usb_seed = h;
    r->disk_init = 0u;
    r->usb_xfer_until_ms = 0u;
    r->last_disk_ms = 0u;
}

uint32_t astra_usb_seed(const struct astra_state *s)
{
    return s ? runtime_ro(s)->usb_seed : 0u;
}

void astra_telemetry_poll_usb(struct astra_state *s, uint32_t now)
{
    if (!s) return;
    struct astra_runtime *r = runtime(s);
    int due_5s = !r->batt_polled || (now - r->last_batt_ms >= 5000u);
    poll_battery(s, r, now);
    if (due_5s) poll_clock(r);
    poll_usb_diskstats(r, now);
}

static int ci_contains(const char *hay, const char *needle)
{
    for (unsigned i = 0u; hay[i]; ++i) {
        unsigned j = 0u;
        while (needle[j] && hay[i + j]) {
            char a = hay[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
            ++j;
        }
        if (!needle[j]) return 1;
    }
    return 0;
}

uint32_t astra_pet_live_flags(const struct astra_state *s)
{
    if (!s) return 0u;
    const struct astra_runtime *r = runtime_ro(s);
    uint32_t f = 0u;
    if ((s->valid & ASTRA_VALID_BATTERY) && s->battery_pct <= 20u) f |= ASTRA_PET_SLEEPY;
    if (r->cam_hot) f |= ASTRA_PET_HOT;
    if (r->card_full) f |= ASTRA_PET_STUFFED;
    if (r->is_night) f |= ASTRA_PET_NIGHT;
    if (s->usb && r->usb_xfer_until_ms && (int32_t)(r->usb_xfer_until_ms - s->tick_ms) > 0)
        f |= ASTRA_PET_XFER;
    if (s->og_live) f |= ASTRA_PET_OPENGATE;
    if (s->mod_api) {
        unsigned n = s->mod_api->count();
        if (n > 48u) n = 48u;
        for (unsigned i = 0u; i < n; ++i) {
            struct astra_mod_info info;
            if (!s->mod_api->info(i, &info) || !(info.flags & ASTRA_MOD_ENABLED)) continue;
            info.name[31] = 0;
            if (ci_contains(info.name, "film") || ci_contains(info.name, "recipe"))
                f |= ASTRA_PET_FILMSIMS;
            if (ci_contains(info.name, "opengate") || ci_contains(info.name, "open gate"))
                f |= ASTRA_PET_OPENGATE;
        }
    }
    return f;
}

unsigned astra_telemetry_init(struct astra_state *s)
{
    struct astra_runtime *r = runtime(s);
    for (unsigned i = 0; i < sizeof(*r); ++i) ((uint8_t *)r)[i] = 0;
    r->last_menu_tab = 0xffu;
    init_custom_theme(&r->custom_theme);

    uint32_t get = astra_obj_api[0] & ~1u;
    if (get < 0x005e1078u) return 0;
    uint32_t base = get - 0x005e1078u;
    if ((base & 0xfffu) || base < 0x10000u || base > UINT32_MAX - 0x0132eadcu) return 0;
    for (unsigned i = 0; i < 7u; ++i)
        if (!bytes_equal(astra_obj_api[i], gpu_fp[i], 16)) return 0;
    if (!bytes_equal(astra_obj_api[7], redraw_fp, 32)) return 0;
    r->flags |= ASTRA_FW_GRAPHICS;
    uint32_t widget = base + 0x00805842u;
    if (bytes_equal(widget, widget_patch, sizeof(widget_patch))) {
        const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)(widget + 10u);
        uint32_t handler = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        if (handler == ((uint32_t)(uintptr_t)&astra_widget_entry | 1u)) r->flags |= ASTRA_FW_WIDGET;
    }
    uint32_t pend_fn = astra_obj_api[8] & ~1u;
    if (pend_fn == base + 0x00614ca8u && bytes_equal(pend_fn, pend_fp, 16) &&
        *(const volatile uint32_t *)(uintptr_t)(pend_fn + 0x14u) == 0x00cde780u) {
        r->pend_addr = pend_fn + 0x00cde788u;
        r->flags |= ASTRA_FW_PEND;
    }
    if (bytes_equal(astra_obj_api[9], ui_wake_fp, 16)) r->ext_flags |= EXT_UI_WAKE;
    if (bytes_equal(astra_obj_api[10], upm_fp[0], 16) &&
        bytes_equal(astra_obj_api[11], upm_fp[1], 16) &&
        bytes_equal(astra_obj_api[12], upm_fp[2], 16) &&
        bytes_equal(astra_obj_api[13], upm_fp[3], 16)) r->ext_flags |= EXT_UPM;
    if (bytes_equal(astra_view_api[0], view_fp[0], 16)) r->flags |= ASTRA_FW_RECORD;
    if (bytes_equal(astra_view_api[1], view_fp[1], 16)) r->flags |= ASTRA_FW_MODE;
    if (bytes_equal(astra_view_api[2], view_fp[2], 16)) r->flags |= ASTRA_FW_PLAYBACK;
    if (bytes_equal(astra_view_api[15], menu_fp, sizeof(menu_fp))) r->ext_flags |= EXT_MENU;

    if (bytes_equal(astra_view_api[3], view_fp[3], 16) &&
        bytes_equal(astra_view_api[4], view_fp[4], 16)) r->ext_flags |= EXT_SHUTTER;
    if (bytes_equal(astra_view_api[5], view_fp[5], 16)) r->ext_flags |= EXT_EV;
    if (bytes_equal(astra_view_api[6], view_fp[6], 16)) r->ext_flags |= EXT_APERTURE;
    if (bytes_equal(astra_view_api[7], view_fp[7], 16)) r->ext_flags |= EXT_PROCMGR;

    int pwr_ok = 1;
    for (unsigned i = 0; i < 7u; ++i) {
        if (!bytes_equal(astra_view_api[8u + i], pwr_fp[i], pwr_fp_len[i])) {
            pwr_ok = 0;
            break;
        }
    }
    if (pwr_ok) r->ext_flags |= EXT_POWER;

    int hist_ok = 1;
    for (unsigned i = 0u; i < 5u; ++i) {
        uint8_t tmp[12];
        if (!test_read_self(base + hist_offs[i], tmp, 12u)) { hist_ok = 0; break; }
        for (unsigned j = 0u; j < 12u; ++j) if (tmp[j] != hist_fp[i][j]) { hist_ok = 0; break; }
        if (!hist_ok) break;
    }
    if (hist_ok) { r->obj_base = base; r->ext_flags |= EXT_HIST; }
    return r->flags;
}

int astra_telemetry_playback(struct astra_state *s)
{
    if (!(runtime(s)->flags & ASTRA_FW_PLAYBACK)) return -1;
    return ((uint32_t (*)(void))(uintptr_t)astra_view_api[2])() ? 1 : 0;
}

int astra_telemetry_menu_open(struct astra_state *s)
{
    if (!(runtime(s)->ext_flags & EXT_MENU)) return -1;
    /* Read Sony's full view status word via astra_view_api[15]'s GOT slot so AstraUI
     * automatically yields to Stock Menu (bit 1), Stock Fn (bit 27), Quick Navi (bit 23),
     * Warnings (bit 14), Dedicated Pages (+0x11: ISO/WB/Drive/Focus Area), and Auto Review (+0x23).
     * Falls back cleanly to calling astra_view_api[15]() in offline mocks without a mapped GOT. */
    uint32_t fn = astra_view_api[15] & ~1u;
    uint32_t got_off = 0u, slot_off = 0u, view_ptr = 0u, view_word = 0u;
    uint8_t dedicated = 0u, review = 0u;
    if (test_read_self(fn + 0x14u, &got_off, 4u) &&
        test_read_self(fn + 0x18u, &slot_off, 4u) &&
        got_off > 0x10000u && got_off < 0x02000000u && slot_off < 0x100000u &&
        test_read_self((fn + 8u) + got_off + slot_off, &view_ptr, 4u) &&
        view_ptr >= 0x10000u &&
        test_read_self(view_ptr, &view_word, 4u) &&
        test_read_self(view_ptr + 0x11u, &dedicated, 1u) &&
        test_read_self(view_ptr + 0x23u, &review, 1u)) {
        if ((view_word & 0x08d04002u) || dedicated || review) return 1;
        return 0;
    }
    return ((uint32_t (*)(void))(uintptr_t)astra_view_api[15])() ? 1 : 0;
}

int astra_telemetry_playback_poll(struct astra_state *s, uint32_t now)
{
    struct astra_runtime *r = runtime(s);
    if (!(r->flags & ASTRA_FW_PLAYBACK)) return -1;
    if (!__atomic_load_n(&s->playback, __ATOMIC_ACQUIRE) &&
        r->pb_polled && now - r->last_pb_poll_ms < 250u) return r->last_pb;
    r->last_pb_poll_ms = now;
    r->pb_polled = 1u;
    r->last_pb = ((uint32_t (*)(void))(uintptr_t)astra_view_api[2])() ? 1 : 0;
    return r->last_pb;
}

void astra_telemetry_note_timing(struct astra_state *s, uint32_t draw_ms, uint32_t gap_ms)
{
    if (!s) return;
    struct astra_runtime *r = runtime(s);
    if (draw_ms > r->max_draw_ms) r->max_draw_ms = draw_ms;
    if (gap_ms < 5000u && gap_ms > r->max_gap_ms) r->max_gap_ms = gap_ms;
}

uint32_t astra_telemetry_max_draw_ms(const struct astra_state *s)
{
    return s ? runtime_ro(s)->max_draw_ms : 0u;
}

uint32_t astra_telemetry_max_gap_ms(const struct astra_state *s)
{
    return s ? runtime_ro(s)->max_gap_ms : 0u;
}

void astra_telemetry_request(struct astra_state *s)
{
    const struct astra_runtime *r = runtime_ro(s);
    uint32_t addr = __atomic_load_n(&r->pend_addr, __ATOMIC_ACQUIRE);
    if (addr) {
        *(volatile uint8_t *)(uintptr_t)addr = 1u;
        notify_ui_thread(r);
    }
}

void astra_telemetry_poll(struct astra_state *s, uint32_t now)
{
    struct astra_runtime *r = runtime(s);
    uint32_t view = __atomic_load_n(&s->view, __ATOMIC_ACQUIRE);

    /* MENU MODE: refresh active Sony tab on tab entry (skip while scrolling rail)
     * and run single-slot post-write settle poll (next frame + 100ms) so async Sony
     * commits appear immediately with minimal UI-thread IPC overhead. */
    if (view == ASTRA_MENU) {
        unsigned tab = s->tab;
        if (s->rail_focus) return;
        if (tab != r->last_menu_tab) {
            r->last_menu_tab = (uint8_t)tab;
            r->settle_pending = 0u;
            poll_tab_slots(s, r, tab, now);
        } else if (r->settle_pending == 2u) {
            r->settle_pending = 1u;
            if (ensure_mgr(r)) {
                poll_sony_slot(s, r, r->settle_slot, 1, now);
                if (r->settle_slot == ASTRA_SONY_MFMT) poll_sony_slot(s, r, ASTRA_SONY_MREC, 1, now);
            }
            r->settle_ms = now + 100u;
        } else if (r->settle_pending == 1u && (int32_t)(now - r->settle_ms) >= 0) {
            r->settle_pending = 0u;
            if (ensure_mgr(r)) {
                poll_sony_slot(s, r, r->settle_slot, 1, now);
                if (r->settle_slot == ASTRA_SONY_MFMT) poll_sony_slot(s, r, ASTRA_SONY_MREC, 1, now);
            }
        }
        return;
    }
    r->last_menu_tab = 0xffu;
    r->settle_pending = 0u;

    /* LIVE / FN MODE: 33ms (~30Hz) polling for lightweight direct getters. */
    if (r->polled && now - r->last_poll_ms < 33u) return;

    uint32_t recording = 0;
    if (r->flags & ASTRA_FW_RECORD) {
        uint32_t (*is_recording)(uint32_t, uint32_t) = (uint32_t (*)(uint32_t, uint32_t))(uintptr_t)astra_view_api[0];
        recording = is_recording(0, 0) ? 1u : 0u;
        s->valid |= ASTRA_VALID_REC;
    }
    if (recording && !s->recording && r->polled) {
        r->rec_start_ms = now;
        r->rec_time_known = 1;
    }
    if (!recording) r->rec_time_known = 0;
    s->recording = recording;

    if (r->flags & ASTRA_FW_MODE) {
        uint32_t (*is_movie)(uint32_t, uint32_t) = (uint32_t (*)(uint32_t, uint32_t))(uintptr_t)astra_view_api[1];
        s->mode = is_movie(0, 0) || recording ? 1u : 0u;
        s->valid |= ASTRA_VALID_MODE;
    } else if (recording) {
        s->mode = 1u;
        s->valid |= ASTRA_VALID_MODE;
    } else {
        s->valid &= ~ASTRA_VALID_MODE;
    }

    if (recording && r->rec_time_known) {
        uint32_t elapsed = now - r->rec_start_ms;
        uint32_t sec = 0;
        while (elapsed >= 1000u) { elapsed -= 1000u; ++sec; }
        s->rec_seconds = sec;
        s->valid |= ASTRA_VALID_REC_TIME;
    } else {
        s->valid &= ~ASTRA_VALID_REC_TIME;
    }

    /* Live Shutter Speed (~30Hz) */
    if (r->ext_flags & EXT_SHUTTER) {
        uint32_t num = ((uint32_t (*)(void))(uintptr_t)astra_view_api[3])();
        uint32_t den = ((uint32_t (*)(void))(uintptr_t)astra_view_api[4])();
        if (den && num) {
            if ((s->valid & ASTRA_VALID_SHUTTER) && r->polled &&
                (num != s->shutter_num || den != s->shutter_den)) {
                int faster = (den > s->shutter_den) || (den == s->shutter_den && num < s->shutter_num);
                trigger_anim(s, r, ASTRA_ANIM_SHUTTER, faster ? 1 : -1, now);
            }
            s->shutter_num = num;
            s->shutter_den = den;
            s->valid |= ASTRA_VALID_SHUTTER;
        }
    }

    /* Live Aperture (~30Hz, F*100 -> tenths) */
    if (r->ext_flags & EXT_APERTURE) {
        int32_t cur = 0, lo = 0, hi = 0;
        typedef int (*ap_t)(void *, int32_t *, int32_t *, int32_t *);
        if (((ap_t)(uintptr_t)astra_view_api[6])((void *)0, &cur, &lo, &hi) && cur > 0) {
            uint32_t v = (uint32_t)cur, tenths = 0;
            while (v >= 10u) { v -= 10u; ++tenths; }
            if ((s->valid & ASTRA_VALID_APERTURE) && r->polled && tenths != s->aperture_tenths) {
                trigger_anim(s, r, ASTRA_ANIM_APERTURE, tenths > s->aperture_tenths ? 1 : -1, now);
            }
            s->aperture_tenths = tenths;
            s->valid |= ASTRA_VALID_APERTURE;
        } else {
            s->valid &= ~ASTRA_VALID_APERTURE;
        }
    }

    /* ISO (~15Hz) + MREC (500ms) + MFMT (2000ms) */
    if (ensure_mgr(r) && (!r->polled || now - r->last_iso_poll_ms >= 66u)) {
        r->last_iso_poll_ms = now;
        poll_sony_slot(s, r, ASTRA_SONY_ISO, 0, now);
        if (!r->polled || now - r->last_mfmt_ms >= 500u) {
            poll_sony_slot(s, r, ASTRA_SONY_MREC, 0, now);
            if (!r->polled || now - r->last_mfmt_ms >= 2000u) {
                r->last_mfmt_ms = now;
                poll_sony_slot(s, r, ASTRA_SONY_MFMT, 0, now);
                poll_sony_slot(s, r, ASTRA_SONY_PP, 0, now);
            }
        }
    }

    /* Live Stop Meter (~10Hz), Live Histogram (~5Hz), Shutter Angle Auto-Sync, + 5s auxiliary cadence */
    poll_meter(s, r, now);
    poll_histogram(s, r, now);
    poll_shutter_angle(s, r, now);
    int due_5s = !r->batt_polled || (now - r->last_batt_ms >= 5000u);
    poll_battery(s, r, now);
    if (due_5s) {
        poll_thermal(s, r);
        if ((r->aux_tick & 1u) == 0u) poll_card_full(r);
        if (r->aux_tick == 0u || r->aux_tick >= 6u) { poll_clock(r); r->aux_tick = 1u; }
        else ++r->aux_tick;
    }

    r->last_poll_ms = now;
    r->polled = 1;
}

int astra_sony_get(const struct astra_state *s, unsigned slot, int32_t *out, int *grayed)
{
    if (!s || slot >= ASTRA_SONY_COUNT) return 0;
    const struct astra_runtime *r = runtime_ro(s);
    if (!(r->sony_valid & (1ull << slot))) return 0;
    if (out) *out = (int32_t)r->sony_val[slot];
    if (grayed) *grayed = (r->sony_gray & (1ull << slot)) ? 1 : 0;
    return 1;
}

uint32_t astra_sony_fps(const struct astra_state *s)
{
    if (!s) return 0u;
    return (uint32_t)runtime_ro(s)->live_fps;
}

/* Enumerate valid options for the active camera mode/format/region, filtering
 * out isValueDisable/isValueInvalid entries so no dead placeholders appear. */
unsigned astra_sony_options(const struct astra_state *s, unsigned slot,
                            uint32_t values[32], uint8_t locked[32], unsigned *selected)
{
    if (selected) *selected = 0u;
    if (!s || slot >= ASTRA_SONY_COUNT || !values || !locked) return 0u;
    const struct astra_runtime *r = runtime_ro(s);
    unsigned len = 0u;
    const uint8_t *list = cycle_list(slot, &len);
    if (!list || !r->mgr || !r->mgr_get || len > 32u) return 0u;
    typedef int (*get_t)(void *, uint32_t, int32_t *);
    typedef int (*check_t)(void *, uint32_t, uint32_t);
    typedef int (*gray_t)(void *, uint32_t);
    uint32_t pid = sony_proc_id[slot];
    int32_t current = -1;
    if (!((get_t)(uintptr_t)r->mgr_get)(r->mgr, pid, &current)) return 0u;
    int gray = r->mgr_gray && ((gray_t)(uintptr_t)r->mgr_gray)(r->mgr, pid);
    unsigned out_n = 0u;
    for (unsigned i = 0; i < len; ++i) {
        uint32_t v = list[i];
        int dis = (r->mgr_vdis && ((check_t)(uintptr_t)r->mgr_vdis)(r->mgr, pid, v)) ||
                  (r->mgr_vinv && ((check_t)(uintptr_t)r->mgr_vinv)(r->mgr, pid, v));
        if (dis && (int32_t)v != current) continue;
        int vgray = r->mgr_vgray && ((check_t)(uintptr_t)r->mgr_vgray)(r->mgr, pid, v);
        /* For MREC, Sony also uses vgray to hide other file-format/region modes on FW 4.04. */
        if (slot == ASTRA_SONY_MREC && vgray && (int32_t)v != current) continue;
        values[out_n] = v;
        locked[out_n] = (uint8_t)(!r->mgr_set || gray || s->recording || dis || vgray);
        if ((int32_t)v == current && selected) *selected = out_n;
        ++out_n;
    }
    if (!out_n && current >= 0) {
        values[0] = (uint32_t)current;
        locked[0] = 1u;
        if (selected) *selected = 0u;
        out_n = 1u;
    }
    return out_n;
}

int astra_sony_select(struct astra_state *s, unsigned slot, uint32_t value)
{
    uint32_t values[32]; uint8_t locked[32]; unsigned selected;
    unsigned n = astra_sony_options(s, slot, values, locked, &selected);
    unsigned i = 0u;
    while (i < n && values[i] != value) ++i;
    if (i == n || locked[i]) return 0;
    struct astra_runtime *r = runtime(s);
    if (!r->mgr_set) return 0;
    typedef int (*get_t)(void *, uint32_t, int32_t *);
    int32_t current = -1;
    if (!((get_t)(uintptr_t)r->mgr_get)(r->mgr, sony_proc_id[slot], &current)) return 0;
    if ((uint32_t)current != value) {
        typedef int (*set_t)(void *, uint32_t, uint32_t);
        uint32_t pid = sony_proc_id[slot];
        if (!((set_t)(uintptr_t)r->mgr_set)(r->mgr, pid, value)) {
            test_log_tag(ASTRA_LOG, "SET_FAIL", pid);
            return 0;
        }
    }
    /* Optimistically update the cached value immediately so async Sony req_exec
     * commits never flash "--", then run a single-slot next-frame + 100ms settle poll. */
    int32_t after = (int32_t)value;
    int32_t probe = current;
    if (((get_t)(uintptr_t)r->mgr_get)(r->mgr, sony_proc_id[slot], &probe) && probe != current)
        after = probe;
    r->sony_val[slot] = (int16_t)after;
    r->sony_valid |= (1ull << slot);
    r->sony_gray &= ~(1ull << slot);
    if (slot == ASTRA_SONY_ISO && after >= 1 && after < 60) {
        s->iso = iso_table[after];
        s->valid |= ASTRA_VALID_ISO;
    } else if (slot == ASTRA_SONY_MREC) {
        r->live_fps = fps_from_mrec(after);
    } else if (slot == ASTRA_SONY_MFMT) {
        poll_sony_slot(s, r, ASTRA_SONY_MREC, 1, s->tick_ms);
    }
    r->last_menu_tab = (uint8_t)s->tab;
    r->settle_slot = (uint8_t)slot;
    r->settle_pending = 2u;
    r->settle_ms = s->tick_ms + 100u;
    astra_telemetry_wake(s, s->tick_ms);
    return 1;
}

int astra_sony_step(struct astra_state *s, unsigned slot, int direction)
{
    uint32_t values[32]; uint8_t locked[32]; unsigned selected;
    unsigned n = astra_sony_options(s, slot, values, locked, &selected);
    for (unsigned step = 1u; step <= n; ++step) {
        unsigned i;
        if (direction < 0) i=selected>=step ? selected-step : selected+n-step;
        else { i=selected+step; if (i>=n) i-=n; }
        if (!locked[i] && i != selected) return astra_sony_select(s, slot, values[i]);
    }
    return 0;
}

unsigned astra_anim_ease(const struct astra_state *s, unsigned kind, int *dir_out, int *amp_out)
{
    if (!s || kind >= ASTRA_ANIM_COUNT) return 0u;
    const struct astra_runtime *r = runtime_ro(s);
    uint32_t start = r->anim_ms[kind];
    if (!start) return 0u;
    unsigned spd = r->anim_spd[kind] < 3u ? r->anim_spd[kind] : 0u;
    uint32_t dur = (uint32_t)anim_dur_tbl[spd];
    uint32_t dt = s->tick_ms - start;
    if (dt >= dur) return 0u;
    uint32_t rem = ((dur - dt) * (uint32_t)anim_mul_tbl[spd]) >> 10;
    if (rem > 255u) rem = 255u;
    if (dir_out) *dir_out = (int)r->anim_dir[kind];
    if (amp_out) *amp_out = (int)anim_amp_tbl[spd];
    return (rem * rem) >> 8;
}

/* Compute exact pixel targets for the left-rail tab indicator and menu focus ring/bar. */
static void target_focus_coords(const struct astra_state *s, int *ry, int *fx, int *fy)
{
    unsigned tab = s->tab < ASTRA_TABS ? s->tab : 0u;
    *ry = (tab == ASTRA_SETTINGS) ? 426 : (int)(28u + tab * 62u);
    if (tab == ASTRA_VIDEO || tab == ASTRA_CAMERA || tab == ASTRA_LOOK) {
        unsigned page = ASTRA_GRID_COLS * ASTRA_GRID_ROWS;
        unsigned local = s->row % page;
        *fx = (int)ASTRA_GRID_X + (int)(local & 1u) * (int)(ASTRA_GRID_W + ASTRA_GRID_GAP);
        *fy = (int)ASTRA_GRID_Y + (int)(local >> 1) * (int)(ASTRA_GRID_H + ASTRA_GRID_GAP);
    } else {
        unsigned vis = s->row >= 8u ? 7u : s->row;
        *fx = (int)ASTRA_LIST_X;
        *fy = (int)ASTRA_LIST_Y + (int)vis * (int)ASTRA_LIST_H;
    }
}

static int ease_step_i(int cur, int target, int *moved)
{
    int d = target - cur;
    if (d >= -2 && d <= 2) return target;
    *moved = 1;
    return cur + ((d + (d > 0 ? 1 : -1)) >> 1);
}

/* Ultra-light 3-frame integer ease-out for ONLY the left-rail indicator & focus highlight. */
void astra_menu_focus_step(struct astra_state *s)
{
    if (!s) return;
    struct astra_runtime *r = runtime(s);
    if (__atomic_load_n(&s->view, __ATOMIC_ACQUIRE) != ASTRA_MENU) {
        r->focus_init = 0u;
        r->focus_anim = 0u;
        return;
    }
    int ty, tx, fy;
    target_focus_coords(s, &ty, &tx, &fy);
    if (!r->focus_init) {
        r->rail_y = (int16_t)ty;
        r->focus_x = (int16_t)tx;
        r->focus_y = (int16_t)fy;
        r->focus_prev_tab = (uint8_t)s->tab;
        r->focus_init = 1u;
        r->focus_anim = 0u;
        return;
    }
    int moved = 0;
    r->rail_y = (int16_t)ease_step_i((int)r->rail_y, ty, &moved);
    /* Snap card/row focus immediately on tab switch (only rail indicator glides);
     * glide card/row highlight smoothly when moving within the same tab. */
    if (r->focus_prev_tab != (uint8_t)s->tab) {
        r->focus_prev_tab = (uint8_t)s->tab;
        r->focus_x = (int16_t)tx;
        r->focus_y = (int16_t)fy;
    } else {
        r->focus_x = (int16_t)ease_step_i((int)r->focus_x, tx, &moved);
        r->focus_y = (int16_t)ease_step_i((int)r->focus_y, fy, &moved);
    }
    r->focus_anim = moved ? 1u : 0u;
}

void astra_menu_focus_pos(const struct astra_state *s, int *rail_y, int *fx, int *fy)
{
    int ty, tx, tfy;
    target_focus_coords(s, &ty, &tx, &tfy);
    if (s && runtime_ro(s)->focus_init) {
        const struct astra_runtime *r = runtime_ro(s);
        ty = (int)r->rail_y;
        tx = (int)r->focus_x;
        tfy = (int)r->focus_y;
    }
    if (rail_y) *rail_y = ty;
    if (fx) *fx = tx;
    if (fy) *fy = tfy;
}

int astra_menu_focus_animating(const struct astra_state *s)
{
    return s ? (int)runtime_ro(s)->focus_anim : 0;
}

const struct astra_theme *astra_custom_theme_ro(const struct astra_state *s)
{
    return s ? &runtime_ro(s)->custom_theme : (const struct astra_theme *)0;
}

void astra_telemetry_wake(struct astra_state *s, uint32_t now)
{
    struct astra_runtime *r = runtime(s);
    __atomic_store_n(&r->wake_ms, now, __ATOMIC_RELEASE);
    uint32_t addr = __atomic_load_n(&r->pend_addr, __ATOMIC_ACQUIRE);
    if (addr && __atomic_load_n(&s->active, __ATOMIC_ACQUIRE)) {
        *(volatile uint8_t *)(uintptr_t)addr = 1u;
        __atomic_store_n(&r->last_pend_ms, now, __ATOMIC_RELEASE);
        notify_ui_thread(r);
    }
}

void astra_telemetry_pace(struct astra_state *s, uint32_t now)
{
    struct astra_runtime *r = runtime(s);
    uint32_t addr = __atomic_load_n(&r->pend_addr, __ATOMIC_ACQUIRE);
    if (!__atomic_load_n(&s->active, __ATOMIC_ACQUIRE) || !addr) return;
    uint32_t pend_age = now - __atomic_load_n(&r->last_pend_ms, __ATOMIC_ACQUIRE);
    if (__atomic_load_n(&s->usb, __ATOMIC_ACQUIRE)) {
        if (ASTRA_USB_CUSTOM_ON(s) && !__atomic_load_n(&s->stock_escape, __ATOMIC_ACQUIRE)) {
            /* Ultra-low-power 2 Hz (500ms) idle breathing; boosts to ~15 Hz (66ms)
             * ONLY while real /proc/diskstats transfer bursts are actively moving photos. */
            int xfer = r->usb_xfer_until_ms && (int32_t)(r->usb_xfer_until_ms - now) > 0;
            uint32_t period = xfer ? 66u : 500u;
            if (pend_age >= period) {
                *(volatile uint8_t *)(uintptr_t)addr = 1u;
                __atomic_store_n(&r->last_pend_ms, now, __ATOMIC_RELEASE);
                notify_ui_thread(r);
            }
        }
        return;
    }
    uint32_t view = __atomic_load_n(&s->view, __ATOMIC_ACQUIRE);

    if (view == ASTRA_MENU) {
        /* Pace ONLY while time-based micro-ease (<=64ms) is active OR waiting on
         * the two-stage Sony async settle poll (next frame + 100ms). 0 Hz idle! */
        int want = 0;
        if (s->anim_active && pend_age >= 16u) want = 1;
        else if (r->settle_pending == 2u && pend_age >= 16u) want = 1;
        else if (r->settle_pending == 1u && (now >= r->settle_ms || pend_age >= 50u)) want = 1;
        if (want) {
            *(volatile uint8_t *)(uintptr_t)addr = 1u;
            __atomic_store_n(&r->last_pend_ms, now, __ATOMIC_RELEASE);
            notify_ui_thread(r);
        }
        return;
    }
    if (view != ASTRA_LIVE) return;

    uint32_t wake_age = now - __atomic_load_n(&r->wake_ms, __ATOMIC_ACQUIRE);
    if ((wake_age < 160u && pend_age >= 16u) ||
        ((ASTRA_WAVE_ON(s) || ASTRA_CLIP_ALERT(s)) && (r->ext_flags & EXT_HIST) && pend_age >= 200u) ||
        (s->recording && pend_age >= 1000u)) {
        *(volatile uint8_t *)(uintptr_t)addr = 1u;
        __atomic_store_n(&r->last_pend_ms, now, __ATOMIC_RELEASE);
        notify_ui_thread(r);
    }
}

/* Prevent Sony Auto Power Off / LCD timeout while actively navigating AstraUI,
 * automatically releasing after 60s of inactivity or on return to Live/USB/OFF. */
void astra_telemetry_keepalive(struct astra_state *s, uint32_t now, int want_awake)
{
    if (!s) return;
    struct astra_runtime *r = runtime(s);
    if (!(r->ext_flags & EXT_UPM)) return;
    if (want_awake) {
        uint32_t last = __atomic_load_n(&r->wake_ms, __ATOMIC_ACQUIRE);
        if (now - last >= UPM_IDLE_CLEAR_MS) want_awake = 0;
    }
    if (want_awake) {
        if (!r->upm_ready) {
            typedef uint32_t (*gen_t)(uint32_t, uint32_t *);
            uint32_t id = 0u;
            if (((gen_t)(uintptr_t)astra_obj_api[10])(0u, &id) == 0u && id) {
                r->upm_id = id;
                r->upm_ready = 1u;
            }
        }
        if (r->upm_ready && !r->upm_awake) {
            typedef uint32_t (*upm_t)(uint32_t);
            ((upm_t)(uintptr_t)astra_obj_api[12])(r->upm_id);
            r->upm_awake = 1u;
        }
    } else if (r->upm_ready && r->upm_awake) {
        typedef uint32_t (*upm_t)(uint32_t);
        ((upm_t)(uintptr_t)astra_obj_api[13])(r->upm_id);
        r->upm_awake = 0u;
    }
}

void astra_telemetry_stop(struct astra_state *s)
{
    struct astra_runtime *r = runtime(s);
    if ((r->ext_flags & EXT_UPM) && r->upm_ready) {
        typedef uint32_t (*upm_t)(uint32_t);
        if (r->upm_awake) ((upm_t)(uintptr_t)astra_obj_api[13])(r->upm_id);
        ((upm_t)(uintptr_t)astra_obj_api[11])(r->upm_id);
    }
    if ((r->ext_flags & EXT_HIST) && r->hist_mine) {
        hist_cmd(r->obj_base, 0u);
        r->hist_mine = 0u;
    }
    r->flags = 0;
    r->ext_flags = 0;
    r->obj_base = r->hist_holder = r->last_hist_ms = r->hist_cmd_ms = r->hist_sum = 0u;
    r->mgr = (void *)0;
    r->mgr_get = r->mgr_gray = r->mgr_vgray = r->mgr_vdis = r->mgr_vinv = r->mgr_set = 0u;
    r->sony_valid = r->sony_gray = 0ull;
    r->upm_id = 0u;
    r->upm_ready = r->upm_awake = 0u;
    r->live_fps = r->sh_last_fps = r->sh_last_den = 0u;
    r->sh_last_mode = r->sh_sync_left = r->sh_stall = 0u;
    r->conflict_until_ms = 0u; r->conflict_msg[0] = 0;
    r->batt_polled = r->pb_polled = r->focus_init = r->focus_anim = r->settle_pending = 0u;
    r->cam_hot = r->card_full = r->is_night = r->disk_init = r->aux_tick = 0u;
    r->usb_xfer_until_ms = 0u;
    __atomic_store_n(&r->pend_addr, 0u, __ATOMIC_RELEASE);
}
