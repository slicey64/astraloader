/* Loader shim diagnostics & live MLCR v2 (core.bin) Mods API bridge.
 *
 * Discovery order (100% read-verified via /proc/self/mem before any call):
 *   1. Explicit ASTRA_PROVIDER_MAGIC ("AAP1") provider at ShimState + 0x100
 *      (inline or via pointer), if published by a future loader core.
 *   2. Fingerprint-verified MLCR v2 loader core (pinned core.bin SHA-256
 *      3795031f320e1ac1e6e52dcfb5fe68f42925108f3a6582763557be8708ed6e43,
 *      FNV 0xa61677a2) via ShimState + 0x10 (CoreState "2CTX" v4) and
 *      ShimState + 0x14/0x18/0x1c (set_root/refresh/open_item).
 *
 * Never dereferences unverified pointers and never toggles AstraUI itself. */
#include "astra_ui.h"
#include "../ui_test_common/test_io.h"

#define ASTRA_LOG "/tmp_bt/mods/astra_ui.log"
#define SHIM_MAGIC 0x4853324du      /* "M2SH" */
#define CORE_CTX_MAGIC 0x58544332u  /* "2CTX" */
#define CORE_CTX_VER 4u
#define CORE_HDR_FNV 0xa61677a2u

/* Verified 16-byte entry prologue & 8-byte toggle prologue of pinned core.bin
 * payload (core.bin[0x14:], mapped by mlv2.req without the 20-byte MLCR header). */
#define CORE_PAY_W0 0xe92d6a02u
#define CORE_PAY_W1 0x4b8e4ff0u
#define CORE_PAY_W2 0x429ab091u
#define CORE_PAY_W3 0xd01d4680u
#define CORE_TOG_W0 0xf890b5f8u
#define CORE_TOG_W1 0x4604308du

/* Verified Thumb function offsets inside loaded core.bin payload (file_off - 0x14). */
#define CORE_OFF_CALL_FN   0x09a0u
#define CORE_OFF_WRITE_CFG 0x19d0u
#define CORE_OFF_TOGGLE    0x1adcu
#define CORE_OFF_OPEN      0x1c0cu
#define CORE_OFF_SET_ROOT  0x2224u
#define CORE_OFF_REFRESH   0x2680u

/* Verified CoreState ("2CTX" v4) and ModEntry (0x644 B) layout. */
#define CORE_MAX_MODS      16u
#define CORE_CTX_COUNT_OFF 0x008u
#define CORE_CTX_MODS_OFF  0x528u
#define CORE_MOD_STRIDE    0x644u
#define MOD_OFF_NAME       0x000u
#define MOD_OFF_GROUP      0x070u
#define MOD_OFF_KIND       0x08cu
#define MOD_OFF_ENABLED    0x08du
#define MOD_OFF_FAILED     0x08eu
#define MOD_OFF_FLAGS      0x08fu
#define MOD_OFF_IMAGE_BASE 0x09cu
#define MOD_OFF_ON_ENTRY   0x0a8u
#define MOD_OFF_OFF_ENTRY  0x0acu
#define MOD_OFF_SUB_COUNT  0x1f4u
#define MOD_OFF_SUB_VALS   0x1f8u
#define MOD_OFF_CFG_CB     0x200u
#define MOD_OFF_SUBS       0x204u
#define SUB_STRIDE         0x088u
#define SUB_OFF_COUNT      0x000u
#define SUB_OFF_LABEL      0x004u
#define SUB_OFF_NAMES      0x01cu
#define SUB_NAME_STRIDE    0x012u

extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
extern const uint32_t astra_shim_slot[] __attribute__((visibility("hidden")));

struct astra_core_bridge {
    uint32_t ctx;
    uint32_t core_base;
    uint32_t mapi;
    struct astra_mod_provider api;
};
_Static_assert(ASTRA_CORE_BRIDGE_OFF + sizeof(struct astra_core_bridge) <= 2560u,
               "AstraUI core bridge exceeds 2560B BSS");

static struct astra_core_bridge *bridge(void)
{
    return (struct astra_core_bridge *)(void *)(__smod_bss + ASTRA_CORE_BRIDGE_OFF);
}
static int ptr_plausible(uint32_t p);

/* Native MAPI v1, as published by the v0.9.7 core at ShimState + 0x100. */
struct native_mapi {
    uint32_t magic, version;
    uint32_t (*count)(void);
    int (*info)(uint32_t, char *, uint8_t *);
    int (*sub_info)(uint32_t, uint32_t, char *, uint8_t *, char *);
    int (*sub_opt)(uint32_t, uint32_t, uint32_t, char *);
    int (*toggle)(uint32_t);
    int (*set_sub)(uint32_t, uint32_t, uint32_t);
    int (*action)(uint32_t);
};
static const struct native_mapi *native_api(void)
{ return (const struct native_mapi *)(uintptr_t)bridge()->mapi; }
static uint32_t native_count(void) { return native_api()->count(); }
static int native_info(uint32_t i, struct astra_mod_info *out)
{
    uint8_t flags[4] = {0,0,0,0};
    if (!out || !native_api()->info(i,out->name,flags)) return 0;
    out->name[31]=0;
    out->flags=(flags[0] ? ASTRA_MOD_ENABLED : 0u) |
               ((flags[2] & 0x10u) ? ASTRA_MOD_ACTION : 0u);
    out->sub_count=flags[3] <= 8u ? flags[3] : 0u;
    return !flags[1] && out->name[0];
}
static int native_sub(uint32_t i, uint32_t sub, struct astra_sub_info *out)
{
    uint8_t v[2]={0,0}; char name[18];
    if (!out || !native_api()->sub_info(i,sub,out->label,v,name)) return 0;
    out->label[23]=0; out->value=v[0]; out->count=v[1];
    return v[1]>=2u && v[1]<=6u && v[0]<v[1];
}
static int native_toggle(uint32_t i) { return native_api()->toggle(i)>=0; }
static int native_set(uint32_t i,uint32_t sub,uint32_t val)
{ return native_api()->set_sub(i,sub,val)>=0; }
static int native_action(uint32_t i) { return native_api()->action(i)>0; }
static int bind_native_mapi(struct astra_state *s, uint32_t addr)
{
    struct native_mapi api;
    if (!test_read_self(addr,&api,sizeof(api)) || api.magic!=0x4950414du || api.version!=1u)
        return 0;
    const uint32_t *f=(const uint32_t *)(const void *)&api;
    for (unsigned i=2u; i<9u; ++i) {
        uint16_t first;
        if (!(f[i]&1u) || !ptr_plausible(f[i]) || !test_read_self(f[i]&~1u,&first,2u)) return 0;
    }
    struct astra_core_bridge *b=bridge();
    b->mapi=addr;
    b->api.magic=ASTRA_PROVIDER_MAGIC; b->api.version=1u; b->api.size=sizeof(b->api);
    b->api.count=native_count; b->api.info=native_info; b->api.sub_info=native_sub;
    b->api.toggle=native_toggle; b->api.set_sub=native_set; b->api.action=native_action;
    if (!astra_registry_bind(s,&b->api)) { b->mapi=0u; return 0; }
    test_log_tag(ASTRA_LOG,"MAPI_BOUND",addr);
    return 1;
}

static int ptr_plausible(uint32_t p)
{
    return p >= 0x00010000u && p < 0xf0000000u;
}

static void copy_str(char *dst, unsigned cap, const volatile uint8_t *src, unsigned max_src)
{
    unsigned i = 0u, lim = cap - 1u;
    if (max_src < lim) lim = max_src;
    while (i < lim && src[i]) {
        dst[i] = (char)src[i];
        ++i;
    }
    dst[i] = 0;
}

static int str_eq_bytes(const volatile uint8_t *a, const volatile uint8_t *b, unsigned limit)
{
    for (unsigned i = 0u; i < limit; ++i) {
        uint8_t ca = a[i], cb = b[i];
        if (ca != cb) return 0;
        if (!ca) return 1;
    }
    return 1;
}

static uint32_t read_u32(const volatile uint8_t *p)
{
    return *(const volatile uint32_t *)(const volatile void *)p;
}

static int is_self_entry(const volatile uint8_t *m)
{
    static const char self[] = "astraui";
    unsigned match = 1u;
    for (unsigned i = 0u; i < 7u; ++i) {
        uint8_t c = m[MOD_OFF_NAME + i];
        if (c >= 'A' && c <= 'Z') c = (uint8_t)(c - 'A' + 'a');
        if (c != (uint8_t)self[i]) { match = 0u; break; }
    }
    if (match && m[MOD_OFF_NAME + 7u] == 0u) return 1;
    uint32_t img = read_u32(m + MOD_OFF_IMAGE_BASE);
    uint32_t me = (uint32_t)(uintptr_t)&astra_registry_probe;
    if (img && me >= img && me - img < 0x40000u) return 1;
    return 0;
}

static volatile uint8_t *core_mod_ptr(const struct astra_core_bridge *b, uint32_t index)
{
    if (!b->ctx || !b->core_base) return (volatile uint8_t *)0;
    const volatile uint8_t *ctx = (const volatile uint8_t *)(uintptr_t)b->ctx;
    if (read_u32(ctx) != CORE_CTX_MAGIC) return (volatile uint8_t *)0;
    uint32_t n = read_u32(ctx + CORE_CTX_COUNT_OFF);
    if (n > CORE_MAX_MODS) n = CORE_MAX_MODS;
    if (index >= n) return (volatile uint8_t *)0;
    return (volatile uint8_t *)(uintptr_t)(b->ctx + CORE_CTX_MODS_OFF + index * CORE_MOD_STRIDE);
}

static uint32_t core_count(void)
{
    const struct astra_core_bridge *b = bridge();
    if (!b->ctx || !b->core_base) return 0u;
    const volatile uint8_t *ctx = (const volatile uint8_t *)(uintptr_t)b->ctx;
    if (read_u32(ctx) != CORE_CTX_MAGIC) return 0u;
    uint32_t n = read_u32(ctx + CORE_CTX_COUNT_OFF);
    return n <= CORE_MAX_MODS ? n : CORE_MAX_MODS;
}

static int core_info(uint32_t index, struct astra_mod_info *out)
{
    if (!out) return 0;
    volatile uint8_t *m = core_mod_ptr(bridge(), index);
    if (!m) return 0;
    copy_str(out->name, sizeof(out->name), m + MOD_OFF_NAME, 31u);
    if (!out->name[0]) return 0;

    uint8_t kind = m[MOD_OFF_KIND];
    uint8_t en = m[MOD_OFF_ENABLED];
    uint8_t mflags = m[MOD_OFF_FLAGS];
    uint32_t off_entry = read_u32(m + MOD_OFF_OFF_ENTRY);
    uint32_t flags = 0u;
    if (en) flags |= ASTRA_MOD_ENABLED;
    if (kind == 2u && (mflags & 0x10u) && off_entry == 0u) flags |= ASTRA_MOD_ACTION;
    out->flags = flags;

    uint32_t sc = 0u;
    if (kind == 2u && (mflags & 0x20u)) {
        sc = (uint32_t)m[MOD_OFF_SUB_COUNT];
        if (sc > 8u) sc = 8u;
    }
    out->sub_count = sc;
    return 1;
}

static int core_sub_info(uint32_t index, uint32_t sub, struct astra_sub_info *out)
{
    if (!out || sub >= 8u) return 0;
    volatile uint8_t *m = core_mod_ptr(bridge(), index);
    if (!m || m[MOD_OFF_KIND] != 2u || !(m[MOD_OFF_FLAGS] & 0x20u)) return 0;
    if (sub >= (uint32_t)m[MOD_OFF_SUB_COUNT]) return 0;
    const volatile uint8_t *so = m + MOD_OFF_SUBS + sub * SUB_STRIDE;
    uint32_t opt_count = (uint32_t)so[SUB_OFF_COUNT];
    if (opt_count < 2u || opt_count > 6u) return 0;
    uint32_t val = (uint32_t)m[MOD_OFF_SUB_VALS + sub];
    if (val >= opt_count) val = 0u;
    copy_str(out->label, sizeof(out->label), so + SUB_OFF_LABEL, 23u);
    if (!out->label[0]) {
        out->label[0] = 'O'; out->label[1] = 'p'; out->label[2] = 't';
        out->label[3] = (char)('1' + sub); out->label[4] = 0;
    }
    out->value = val;
    out->count = opt_count;
    return 1;
}

int astra_core_sub_value_name(const struct astra_state *s, unsigned index, unsigned sub,
                              unsigned val, char out[32])
{
    const struct astra_core_bridge *b = bridge();
    if (s && out && b->mapi && s->mod_api==&b->api && val<6u) {
        char name[18];
        if (!native_api()->sub_opt(index,sub,val,name)) return 0;
        copy_str(out,32u,(const volatile uint8_t *)name,17u);
        return out[0]!=0;
    }
    if (!s || !out || s->mod_api != &b->api || sub >= 8u || val >= 6u) return 0;
    volatile uint8_t *m = core_mod_ptr(b, index);
    if (!m || m[MOD_OFF_KIND] != 2u || !(m[MOD_OFF_FLAGS] & 0x20u)) return 0;
    if (sub >= (uint32_t)m[MOD_OFF_SUB_COUNT]) return 0;
    const volatile uint8_t *so = m + MOD_OFF_SUBS + sub * SUB_STRIDE;
    if (val >= (uint32_t)so[SUB_OFF_COUNT]) return 0;
    copy_str(out, 32u, so + SUB_OFF_NAMES + val * SUB_NAME_STRIDE, 17u);
    return out[0] != 0;
}

static int core_toggle(uint32_t index)
{
    const struct astra_core_bridge *b = bridge();
    volatile uint8_t *m = core_mod_ptr(b, index);
    if (!m || is_self_entry(m) || m[MOD_OFF_FAILED]) return 0;

    typedef void (*toggle_fn_t)(void *);
    toggle_fn_t fn_toggle = (toggle_fn_t)(uintptr_t)((b->core_base + CORE_OFF_TOGGLE) | 1u);

    /* Match core.bin's conflict-group policy when enabling a mod: turn OFF any
     * other active mod in the same non-empty group (never touching AstraUI). */
    if (!m[MOD_OFF_ENABLED] && m[MOD_OFF_GROUP] != 0u) {
        uint32_t n = core_count();
        for (uint32_t i = 0u; i < n; ++i) {
            if (i == index) continue;
            volatile uint8_t *other = core_mod_ptr(b, i);
            if (!other || !other[MOD_OFF_ENABLED] || is_self_entry(other)) continue;
            if (str_eq_bytes(other + MOD_OFF_GROUP, m + MOD_OFF_GROUP, 28u))
                fn_toggle((void *)other);
        }
    }
    fn_toggle((void *)m);
    return 1;
}

static int core_set_sub(uint32_t index, uint32_t sub, uint32_t val)
{
    const struct astra_core_bridge *b = bridge();
    volatile uint8_t *m = core_mod_ptr(b, index);
    if (!m || sub >= 8u || m[MOD_OFF_KIND] != 2u || !(m[MOD_OFF_FLAGS] & 0x20u)) return 0;
    if (sub >= (uint32_t)m[MOD_OFF_SUB_COUNT]) return 0;
    const volatile uint8_t *so = m + MOD_OFF_SUBS + sub * SUB_STRIDE;
    uint32_t opt_count = (uint32_t)so[SUB_OFF_COUNT];
    if (opt_count < 2u || val >= opt_count) return 0;

    m[MOD_OFF_SUB_VALS + sub] = (uint8_t)val;
    if (m[MOD_OFF_ENABLED] && read_u32(m + MOD_OFF_IMAGE_BASE) != 0u) {
        typedef void (*cfg_fn_t)(void *);
        typedef void (*call_fn_t)(uint32_t, uint32_t);
        ((cfg_fn_t)(uintptr_t)((b->core_base + CORE_OFF_WRITE_CFG) | 1u))((void *)m);
        uint32_t cb = read_u32(m + MOD_OFF_CFG_CB);
        if (cb) {
            uint32_t img = read_u32(m + MOD_OFF_IMAGE_BASE);
            ((call_fn_t)(uintptr_t)((b->core_base + CORE_OFF_CALL_FN) | 1u))(img + cb, 2u);
        }
    }
    return 1;
}

static int core_action(uint32_t index)
{
    const struct astra_core_bridge *b = bridge();
    volatile uint8_t *m = core_mod_ptr(b, index);
    if (!m || is_self_entry(m) || m[MOD_OFF_FAILED]) return 0;
    if (m[MOD_OFF_ENABLED] && m[MOD_OFF_KIND] == 2u &&
        (m[MOD_OFF_FLAGS] & 0x10u) && read_u32(m + MOD_OFF_OFF_ENTRY) == 0u) {
        uint32_t img = read_u32(m + MOD_OFF_IMAGE_BASE);
        uint32_t on_off = read_u32(m + MOD_OFF_ON_ENTRY);
        if (img && on_off) {
            typedef void (*call_fn_t)(uint32_t, uint32_t);
            ((call_fn_t)(uintptr_t)((b->core_base + CORE_OFF_CALL_FN) | 1u))(img + on_off, 1u);
        }
        return 1;
    }
    return core_toggle(index);
}

static int bind_core_bridge(struct astra_state *s, uint32_t shim)
{
    /* ShimState layout (verified in mlv2.req + core.bin):
     *   +0x04 fnv (0xa61677a2), +0x08 payload_base, +0x0c load_count,
     *   +0x10 ctx ("2CTX" v4), +0x14 set_root, +0x18 refresh, +0x1c open_item */
    uint32_t sh[7];
    if (!test_read_self(shim + 0x04u, sh, sizeof(sh))) {
        test_log_tag(ASTRA_LOG, "CORE_FAIL_STAGE", 1u);
        return 0;
    }
    uint32_t s_fnv = sh[0], s_base = sh[1];
    uint32_t ctx = sh[3], fn_root = sh[4], fn_ref = sh[5], fn_open = sh[6];
    if (!ptr_plausible(ctx) || (ctx & 3u)) {
        test_log_tag(ASTRA_LOG, "CORE_FAIL_STAGE", 2u);
        test_log_tag(ASTRA_LOG, "CORE_CTX", ctx);
        return 0;
    }
    if (!ptr_plausible(fn_root) || !(fn_root & 1u) || (fn_root & ~1u) < CORE_OFF_SET_ROOT) {
        test_log_tag(ASTRA_LOG, "CORE_FAIL_STAGE", 3u);
        test_log_tag(ASTRA_LOG, "CORE_FN_ROOT", fn_root);
        return 0;
    }

    uint32_t base = (fn_root & ~1u) - CORE_OFF_SET_ROOT;
    if ((base & 3u) || !ptr_plausible(base) ||
        fn_ref != ((base + CORE_OFF_REFRESH) | 1u) ||
        fn_open != ((base + CORE_OFF_OPEN) | 1u)) {
        test_log_tag(ASTRA_LOG, "CORE_FAIL_STAGE", 4u);
        test_log_tag(ASTRA_LOG, "CORE_SHIM_FNV", s_fnv);
        test_log_tag(ASTRA_LOG, "CORE_SHIM_BASE", s_base);
        test_log_tag(ASTRA_LOG, "CORE_FN_ROOT", fn_root);
        return 0;
    }
    if (s_fnv && (s_fnv != CORE_HDR_FNV || s_base != base)) {
        test_log_tag(ASTRA_LOG, "CORE_FAIL_STAGE", 5u);
        test_log_tag(ASTRA_LOG, "CORE_SHIM_FNV", s_fnv);
        test_log_tag(ASTRA_LOG, "CORE_SHIM_BASE", s_base);
        return 0;
    }

    uint32_t code[4] = {0, 0, 0, 0}, tog[2] = {0, 0};
    if (!test_read_self(base, code, sizeof(code)) ||
        code[0] != CORE_PAY_W0 || code[1] != CORE_PAY_W1 ||
        code[2] != CORE_PAY_W2 || code[3] != CORE_PAY_W3 ||
        !test_read_self(base + CORE_OFF_TOGGLE, tog, sizeof(tog)) ||
        tog[0] != CORE_TOG_W0 || tog[1] != CORE_TOG_W1) {
        test_log_tag(ASTRA_LOG, "CORE_FAIL_STAGE", 6u);
        test_log_tag(ASTRA_LOG, "CORE_CODE0", code[0]);
        return 0;
    }

    uint32_t chdr[3] = {0, 0, 0};
    if (!test_read_self(ctx, chdr, sizeof(chdr)) ||
        chdr[0] != CORE_CTX_MAGIC || chdr[1] != CORE_CTX_VER || chdr[2] > CORE_MAX_MODS) {
        test_log_tag(ASTRA_LOG, "CORE_FAIL_STAGE", 7u);
        test_log_tag(ASTRA_LOG, "CORE_CTX_MAGIC", chdr[0]);
        return 0;
    }

    struct astra_core_bridge *b = bridge();
    b->ctx = ctx;
    b->core_base = base;
    b->api.magic = ASTRA_PROVIDER_MAGIC;
    b->api.version = 1u;
    b->api.size = sizeof(b->api);
    b->api.count = core_count;
    b->api.info = core_info;
    b->api.sub_info = core_sub_info;
    b->api.toggle = core_toggle;
    b->api.set_sub = core_set_sub;
    b->api.action = core_action;

    if (!s || !astra_registry_bind(s, &b->api)) return 0;
    test_log_tag(ASTRA_LOG, "CORE_BASE", base);
    test_log_tag(ASTRA_LOG, "CORE_MODS", chdr[2]);
    test_log_tag(ASTRA_LOG, "CORE_BOUND", ctx);
    return 1;
}

void astra_registry_probe(struct astra_state *s)
{
    struct astra_core_bridge *b = bridge();
    b->ctx = 0u;
    b->core_base = 0u;
    b->mapi = 0u;

    uint32_t slot = astra_shim_slot[0], shim = 0, magic = 0, raw[2] = {0, 0};
    test_log_tag(ASTRA_LOG, "SHIM_SLOT", slot);
    if (!test_read_self(slot, &shim, 4)) {
        test_log_tag(ASTRA_LOG, "SHIM_READ_FAIL", slot);
        return;
    }
    test_log_tag(ASTRA_LOG, "SHIM_PTR", shim);
    if (!shim || (shim & 3u) || shim > UINT32_MAX - 0x128u ||
        !test_read_self(shim, &magic, 4)) return;
    test_log_tag(ASTRA_LOG, "SHIM_MAGIC", magic);
    if (magic != SHIM_MAGIC) return;
    if (!test_read_self(shim + 0x100u, raw, sizeof(raw))) {
        test_log_tag(ASTRA_LOG, "MAPI_READ_FAIL", shim + 0x100u);
        return;
    }
    test_log_tag(ASTRA_LOG, "MAPI_RAW0", raw[0]);
    test_log_tag(ASTRA_LOG, "MAPI_RAW1", raw[1]);

    if (raw[0]==0x4950414du && bind_native_mapi(s,shim+0x100u)) return;

    /* 1. Explicit ASTRA_PROVIDER_MAGIC provider at shim + 0x100 (inline or pointer). */
    uint32_t api_addr = 0u;
    struct astra_mod_provider hdr;
    if (raw[0] == ASTRA_PROVIDER_MAGIC) {
        api_addr = shim + 0x100u;
    } else if (ptr_plausible(raw[0]) && !(raw[0] & 3u)) {
        uint32_t m2 = 0u;
        if (test_read_self(raw[0], &m2, 4) && m2 == ASTRA_PROVIDER_MAGIC)
            api_addr = raw[0];
    }

    if (api_addr && test_read_self(api_addr, &hdr, sizeof(hdr)) &&
        hdr.magic == ASTRA_PROVIDER_MAGIC && hdr.version == 1u &&
        hdr.size >= sizeof(hdr) &&
        ptr_plausible((uint32_t)(uintptr_t)hdr.count) &&
        ptr_plausible((uint32_t)(uintptr_t)hdr.info) &&
        ptr_plausible((uint32_t)(uintptr_t)hdr.sub_info) &&
        ptr_plausible((uint32_t)(uintptr_t)hdr.toggle) &&
        ptr_plausible((uint32_t)(uintptr_t)hdr.set_sub) &&
        ptr_plausible((uint32_t)(uintptr_t)hdr.action) &&
        s && astra_registry_bind(s, (const struct astra_mod_provider *)(uintptr_t)api_addr)) {
        test_log_tag(ASTRA_LOG, "MAPI_BOUND", api_addr);
        return;
    }

    /* 2. Live MLCR v2 core.bin (FNV 0xa61677a2) bridge via ShimState + 0x10..0x1c. */
    if (bind_core_bridge(s, shim)) return;

    test_log_tag(ASTRA_LOG, "MAPI_UNVERIFIED", 0);
}
