/* AstraLoader v2: pure native in-process LD_PRELOAD mod loader for Sony ILCE-7M3 FW 4.04.
 *
 * Loaded via /setting/mode/dmode + /setting/env.txt (LD_PRELOAD=/setting/astra_loader.so).
 * Zero writes to /etc, zero libc imports (-nostdlib), zero guard, zero ptrace, zero VFP/NEON.
 *
 * Lifecycle inside /usr/bin/im.elf:
 *   1. DT_INIT_ARRAY constructor verifies /proc/self/exe == "/usr/bin/im.elf", uid == 0,
 *      no kill switch (/setting/disable_astra_loader or /setting/disable_sd_boot), and
 *      /setting/astra_core.bin readable.
 *   2. Blocks signals temporarily, maps a 64 KiB thread stack, spawns 1 raw Linux clone()
 *      thread (CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|CLONE_THREAD) whose exit uses
 *      SYS_exit (nr=1, never exit_group), restores parent signal mask, and returns cleanly.
 *   3. Worker thread mounts RAM tmpfs (8 MiB) on /tmp_bt, waits for libtestcmd.so,
 *      viewUnified2.so, and libObj.so in /proc/self/maps, stages up to 48 loose *.mod files
 *      (+ optional AUTO.CFG) from Slot 1 (/dev/mmcb1) or Slot 2 (/dev/mmca1) — with seamless
 *      fallback to legacy MLV2.TAR + MLV2.SHA.
 *   4. Loads & FNV-verifies /setting/astra_core.bin into RWX mmap, verifies exact FW 4.04
 *      viewUnified2.so hook & rect fingerprints, initializes ShimState + core_init() (which
 *      publishes MlModsApi "MAPI" @ ShimState+0x100 and AstraBootApi "A2BT" @ +0x140),
 *      publishes ShimState* at libtestcmd.so+0x2800, emits native Thumb-2 trampolines into a
 *      4 KiB RWX page, and patches the 3 viewUnified2.so Tab 7 hooks + rects in-process.
 *   5. If AUTO.CFG is present, waits for GraphicsEngine::getInstance() (libObj+0x5e1078|1)
 *      and schedules a one-shot PRH1 Slot 7 callback that clears Slot 7 and runs
 *      AstraBootApi::auto_boot() on Sony's UI thread — auto-enabling listed mods at power-on
 *      without pressing MENU.
 *   6. Monitors the active SD slot with a 2-strike debounce for clean hot-eject / reactivation.
 */
#define MLV2_TARGET_ILCE7M3 1
#include <stdint.h>
#include "mlv2.h"
#include "mlv2_sys.h"
#include "astra_sd.h"
#include "astra_tramp.h"
#include "../cinema_common/cinema_pr_hub.h"

#define TARGET_IM          "/usr/bin/im.elf"
#define DISABLE_ASTRA      "/setting/disable_astra_loader"
#define DISABLE_SDBOOT     "/setting/disable_sd_boot"
#define CORE_PATH          "/setting/astra_core.bin"
#define SLOT1_DEV          "/dev/mmcb1"
#define SLOT2_DEV          "/dev/mmca1"
#define SLOT1_RDEV         0xfa1fu /* 250:31 Slot 1 (bottom UHS-II) */
#define SLOT2_RDEV         0xfa0bu /* 250:11 Slot 2 (top UHS-I) */

#define TMP_ROOT           "/tmp_bt"
#define STAGE_DIR          "/tmp_bt/mlv2"
#define MODS_DIR           "/tmp_bt/mods"
#define ASTRA_DIR          "/tmp_bt/astra"
#define LUTS_DIR           "/tmp_bt/luts"
#define PRESETS_DIR        "/tmp_bt/presets"
#define RECEIPT_PATH       "/tmp_bt/mlv2/receipt"

/* Verified ILCE-7M3 FW 4.04 viewUnified2.so (f561a1e5...) offsets */
#define VIEW_HOOK_SET_ROOT   0x5828cau
#define VIEW_HOOK_REFRESH    0x582a20u
#define VIEW_HOOK_OPEN_ITEM  0x582fd0u
#define VIEW_RECT_TBL1_SLOT6 0x790de4u
#define VIEW_RECT_TBL2_SLOT6 0x790e64u

/* Verified ILCE-7M3 FW 4.04 libObj.so (1117453a...) GraphicsEngine::getInstance() */
#define LIBOBJ_GE_INST_OFF   0x5e1078u

/* Linux ARM EABI syscall numbers */
#define NR_EXIT              1
#define NR_READ              3
#define NR_WRITE             4
#define NR_OPEN              5
#define NR_CLOSE             6
#define NR_UNLINK            10
#define NR_MOUNT             21
#define NR_ACCESS            33
#define NR_MKDIR             39
#define NR_READLINK          85
#define NR_CLONE             120
#define NR_NANOSLEEP         162
#define NR_RT_SIGPROCMASK    175
#define NR_MMAP2             192
#define NR_GETUID32          199

#define CLONE_FLAGS          0x00010f00u /* VM|FS|FILES|SIGHAND|THREAD */
#define SIG_BLOCK            0
#define SIG_SETMASK          2

static inline long a2_sc0(long n) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = 0;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7) : "memory", "cc");
    return r0;
}
static inline long a2_sc2(long n, long a, long b) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1) : "memory", "cc");
    return r0;
}
static inline long a2_sc3(long n, long a, long b, long c) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory", "cc");
    return r0;
}
static inline long a2_sc4(long n, long a, long b, long c, long d) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c, r3 __asm__("r3") = d;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3) : "memory", "cc");
    return r0;
}
static inline long a2_sc5(long n, long a, long b, long c, long d, long e) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c, r3 __asm__("r3") = d, r4 __asm__("r4") = e;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4) : "memory", "cc");
    return r0;
}

static void a2_sleep_ms(uint32_t ms) {
    uint32_t sec = 0;
    while (ms >= 1000u) { ms -= 1000u; sec++; }
    long ts[2];
    ts[0] = (long)sec;
    ts[1] = (long)(ms * 1000000u);
    a2_sc2(NR_NANOSLEEP, (long)ts, 0);
}

static void a2_log_str(const char *s) {
    int fd = ml_open(RECEIPT_PATH, ML_O_WR_CREAT_APP);
    if (fd < 0) return;
    uint32_t n = 0;
    while (s[n]) n++;
    ml_write(fd, s, n);
    ml_close(fd);
}

static void a2_log_kv(const char *tag, uint32_t val) {
    ml_log_to(RECEIPT_PATH, ML_O_WR_CREAT_APP, tag, val);
}

/* ---- Minimal /proc/self/maps parser (finds first file-offset-0 base for a library name) ---- */
static uint32_t a2_parse_hex(const char *s, uint32_t *pos) {
    uint32_t v = 0;
    while (1) {
        char c = s[*pos];
        if (c >= '0' && c <= '9') v = (v << 4) | (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v = (v << 4) | (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v = (v << 4) | (uint32_t)(c - 'A' + 10);
        else break;
        (*pos)++;
    }
    return v;
}

static int a2_ends_with_slash_name(const char *line, uint32_t len, const char *name) {
    uint32_t nlen = 0;
    while (name[nlen]) nlen++;
    if (len <= nlen || line[len - nlen - 1u] != '/') return 0;
    for (uint32_t i = 0; i < nlen; i++) {
        if (line[len - nlen + i] != name[i]) return 0;
    }
    return 1;
}

static int a2_find_lib_bases(uint32_t *view_base, uint32_t *testcmd_base, uint32_t *libobj_base) {
    *view_base = *testcmd_base = *libobj_base = 0u;
    int fd = ml_open("/proc/self/maps", ML_O_RDONLY);
    if (fd < 0) return 0;
    char buf[1024], line[256];
    uint32_t lpos = 0;
    int n;
    while ((n = ml_read(fd, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n') {
                line[lpos] = 0;
                uint32_t p = 0;
                uint32_t start = a2_parse_hex(line, &p);
                while (p < lpos && line[p] != ' ') p++; /* skip -end */
                while (p < lpos && line[p] == ' ') p++;
                while (p < lpos && line[p] != ' ') p++; /* skip perms */
                while (p < lpos && line[p] == ' ') p++;
                uint32_t foff = a2_parse_hex(line, &p);
                if (foff == 0u) {
                    if (!*view_base && a2_ends_with_slash_name(line, lpos, "viewUnified2.so"))
                        *view_base = start;
                    else if (!*testcmd_base && a2_ends_with_slash_name(line, lpos, "libtestcmd.so"))
                        *testcmd_base = start;
                    else if (!*libobj_base && a2_ends_with_slash_name(line, lpos, "libObj.so"))
                        *libobj_base = start;
                }
                lpos = 0;
            } else if (lpos + 1u < sizeof(line)) {
                line[lpos++] = c;
            }
        }
    }
    ml_close(fd);
    return (*view_base && *testcmd_base && *libobj_base) ? 1 : 0;
}

static int a2_is_tmp_bt_mounted(void) {
    int fd = ml_open("/proc/mounts", ML_O_RDONLY);
    if (fd < 0) return 0;
    char buf[1024], line[256];
    uint32_t lpos = 0;
    int n, found = 0;
    while ((n = ml_read(fd, buf, sizeof(buf))) > 0 && !found) {
        for (int i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n') {
                line[lpos] = 0;
                /* Look for " /tmp_bt tmpfs rw" */
                for (uint32_t j = 0; j + 17u <= lpos; j++) {
                    if (ml_memcmp(line + j, " /tmp_bt tmpfs rw", 17u) == 0) { found = 1; break; }
                }
                lpos = 0;
            } else if (lpos + 1u < sizeof(line)) {
                line[lpos++] = c;
            }
        }
    }
    ml_close(fd);
    return found;
}

/* ---- Load & FNV-verify /setting/astra_core.bin into RWX mmap ---- */
static uint32_t a2_load_core(uint32_t *out_fnv, uint32_t *out_init_off) {
    int fd = ml_open(CORE_PATH, ML_O_RDONLY);
    if (fd < 0) return 0u;
    MlCoreHeader hdr;
    if (ml_read(fd, &hdr, sizeof(hdr)) != (int)sizeof(hdr) ||
        hdr.magic != MLV2_CORE_MAGIC || hdr.version != MLV2_CORE_VERSION ||
        !hdr.code_size || hdr.code_size > MLV2_CORE_MAX ||
        !(hdr.init_off & 1u) || hdr.init_off >= hdr.code_size) {
        ml_close(fd);
        return 0u;
    }
    uint32_t base = ml_mmap_rwx(hdr.code_size);
    if (!base) { ml_close(fd); return 0u; }
    uint32_t got = 0;
    while (got < hdr.code_size) {
        int r = ml_read(fd, (uint8_t *)base + got, hdr.code_size - got);
        if (r <= 0) { ml_close(fd); ml_munmap(base, (hdr.code_size + 0xfffu) & ~0xfffu); return 0u; }
        got += (uint32_t)r;
    }
    ml_close(fd);
    if (ml_fnv1a((const uint8_t *)base, hdr.code_size) != hdr.fnv1a_32) {
        ml_munmap(base, (hdr.code_size + 0xfffu) & ~0xfffu);
        return 0u;
    }
    ml_flush_all(base, base + hdr.code_size);
    *out_fnv = hdr.fnv1a_32;
    *out_init_off = hdr.init_off;
    return base;
}

/* ---- Verify exact FW 4.04 fingerprints & install in-process hooks (zero ptrace!) ---- */
static int a2_install_in_process(uint32_t view_base, uint32_t testcmd_base,
                                 uint32_t core_base, uint32_t core_fnv, uint32_t core_init_off,
                                 ShimState **out_shim, uint8_t **out_tramp_page) {
    static const uint8_t orig_set_root[16] = {
        0x04, 0x46, 0x00, 0xaf, 0x51, 0xb1, 0x00, 0xf5, 0xc0, 0x33, 0x03, 0xf5, 0xd6, 0x73, 0x19, 0x60};
    static const uint8_t orig_refresh[16] = {
        0x2d, 0xe9, 0xf0, 0x4f, 0x97, 0xb0, 0x04, 0xaf, 0x04, 0x46, 0x07, 0xf1, 0x18, 0x00, 0x4f, 0xf0};
    static const uint8_t orig_open_item[12] = {
        0x2d, 0xe9, 0xf0, 0x43, 0x0d, 0x46, 0x8b, 0xb0, 0x04, 0x46, 0x00, 0xaf};
    static const uint8_t orig_rect_prefix[48] = {
        0x11, 0x00, 0x00, 0x00, 0x5b, 0x00, 0x42, 0x00, 0x67, 0x00, 0x00, 0x00, 0x5b, 0x00, 0x42, 0x00,
        0xbd, 0x00, 0x00, 0x00, 0x5b, 0x00, 0x42, 0x00, 0x13, 0x01, 0x00, 0x00, 0x5b, 0x00, 0x42, 0x00,
        0x69, 0x01, 0x00, 0x00, 0x5b, 0x00, 0x42, 0x00, 0xbf, 0x01, 0x00, 0x00, 0x5b, 0x00, 0x42, 0x00};
    static const uint8_t orig_rect_zero[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t patch_rect[8]     = {0x15, 0x02, 0x00, 0x00, 0x5b, 0x00, 0x42, 0x00};

    uint32_t slot_va   = testcmd_base + (MLV2_REF_SHIM_ADDR - MLV2_REF_TESTCMD_BASE);
    uint32_t h_set     = view_base + VIEW_HOOK_SET_ROOT;
    uint32_t h_ref     = view_base + VIEW_HOOK_REFRESH;
    uint32_t h_open    = view_base + VIEW_HOOK_OPEN_ITEM;
    uint32_t rect1     = view_base + VIEW_RECT_TBL1_SLOT6;
    uint32_t rect2     = view_base + VIEW_RECT_TBL2_SLOT6;

    /* 1. Strict firmware fingerprint & clean-slot checks before touching a single byte! */
    if (*(const volatile uint32_t *)slot_va != 0u) return -10;
    if (ml_memcmp((const void *)h_set, orig_set_root, 16u) != 0) return -11;
    if (ml_memcmp((const void *)h_ref, orig_refresh, 16u) != 0) return -12;
    if (ml_memcmp((const void *)h_open, orig_open_item, 12u) != 0) return -13;
    if (ml_memcmp((const void *)(rect1 - 48u), orig_rect_prefix, 48u) != 0 ||
        ml_memcmp((const void *)rect1, orig_rect_zero, 8u) != 0) return -14;
    if (ml_memcmp((const void *)(rect2 - 48u), orig_rect_prefix, 48u) != 0 ||
        ml_memcmp((const void *)rect2, orig_rect_zero, 8u) != 0) return -15;

    /* 2. Allocate 4 KiB ShimState + 4 KiB Trampoline page */
    uint32_t shim_va = ml_mmap_rwx(4096u);
    uint32_t tramp_va = ml_mmap_rwx(4096u);
    if (!shim_va || !tramp_va) return -16;

    ShimState *s = (ShimState *)shim_va;
    ml_memset(s, 0, 4096u);
    s->magic = MLV2_SHIM_MAGIC;
    s->core_fnv = core_fnv;
    s->core_base = core_base;
    s->core_loads = 1u;
    s->layout_magic = MLV2_LAYOUT_MAGIC;
    s->view_bias = view_base - MLV2_REF_VIEW_BASE;
    s->testcmd_bias = testcmd_base - MLV2_REF_TESTCMD_BASE;

    /* 3. Publish ShimState* at libtestcmd.so + 0x2800 BEFORE core_init() so ctx_get() works immediately */
    if (ml_make_rwx(slot_va, 4u) != 0) return -17;
    *(volatile uint32_t *)slot_va = shim_va;
    __sync_synchronize();
    ml_flush_all(slot_va, slot_va + 4u);

    /* 4. Call astra_core.bin core_init(ShimState*) -> initializes 48-mod Ctx, MAPI, A2BT */
    typedef int (*core_init_fn)(ShimState *);
    int init_rc = ((core_init_fn)(core_base + core_init_off))(s);
    if (init_rc != 0) {
        *(volatile uint32_t *)slot_va = 0u;
        ml_flush_all(slot_va, slot_va + 4u);
        return -18;
    }

    /* 5. Build & flush native Thumb-2 trampolines */
    a2_build_trampolines((uint8_t *)tramp_va, tramp_va, view_base, shim_va);
    __sync_synchronize();
    ml_flush_all(tramp_va, tramp_va + 0x240u);

    /* 6. Make hook & rect pages RWX and patch atomically */
    if (ml_make_rwx(h_set, 16u) != 0 || ml_make_rwx(h_ref, 16u) != 0 ||
        ml_make_rwx(h_open, 12u) != 0 || ml_make_rwx(rect1, 8u) != 0 ||
        ml_make_rwx(rect2, 8u) != 0)
        return -19;

    /* Tab 7 hit-test rectangles */
    ml_memcpy((void *)rect1, patch_rect, 8u);
    ml_memcpy((void *)rect2, patch_rect, 8u);
    ml_flush_all(rect1, rect2 + 8u);

    /* Hook 1: HOOK_SET_ROOT (2 mod 4): NOP(00 bf) + ldr.w pc,[pc,#0](df f8 00 f0) + target */
    uint8_t p_set[10] = { 0x00, 0xbf, 0xdf, 0xf8, 0x00, 0xf0, 0, 0, 0, 0 };
    uint32_t t_set = (tramp_va + A2_TRAMP_SET_ROOT_OFF) | 1u;
    ml_memcpy(p_set + 6u, &t_set, 4u);
    ml_memcpy((void *)h_set, p_set, 10u);
    ml_flush_all(h_set, h_set + 10u);

    /* Hook 2: HOOK_REFRESH (0 mod 4): ldr.w pc,[pc,#0] + target */
    uint8_t p_ref[8] = { 0xdf, 0xf8, 0x00, 0xf0, 0, 0, 0, 0 };
    uint32_t t_ref = (tramp_va + A2_TRAMP_REFRESH_OFF) | 1u;
    ml_memcpy(p_ref + 4u, &t_ref, 4u);
    ml_memcpy((void *)h_ref, p_ref, 8u);
    ml_flush_all(h_ref, h_ref + 8u);

    /* Hook 3: HOOK_OPEN_ITEM (0 mod 4): ldr.w pc,[pc,#0] + target */
    uint8_t p_open[8] = { 0xdf, 0xf8, 0x00, 0xf0, 0, 0, 0, 0 };
    uint32_t t_open = (tramp_va + A2_TRAMP_OPEN_ITEM_OFF) | 1u;
    ml_memcpy(p_open + 4u, &t_open, 4u);
    ml_memcpy((void *)h_open, p_open, 8u);
    ml_flush_all(h_open, h_open + 8u);

    *out_shim = s;
    *out_tramp_page = (uint8_t *)tramp_va;
    return 0;
}

/* ---- Return 1 if /tmp_bt/astra/auto.cfg has at least one non-comment, non-blank entry ---- */
static int a2_auto_cfg_has_entries(void) {
    int fd = ml_open(ASTRA_AUTO_CFG_PATH, ML_O_RDONLY);
    if (fd < 0) return 0;
    char buf[1024];
    int rd = ml_read(fd, buf, sizeof(buf) - 1u);
    ml_close(fd);
    if (rd <= 0) return 0;
    buf[rd] = 0;
    int pos = 0;
    while (pos < rd) {
        while (pos < rd && (buf[pos] == ' ' || buf[pos] == '\t' || buf[pos] == '\r' || buf[pos] == '\n'))
            pos++;
        if (pos >= rd) break;
        if (buf[pos] == '#') {
            while (pos < rd && buf[pos] != '\n') pos++;
            continue;
        }
        return 1;
    }
    return 0;
}

/* ---- Schedule one-shot UI-thread auto-boot via PRH1 Slot 7 ---- */
static void a2_schedule_auto_boot(uint32_t libobj_base, ShimState *shim, uint8_t *tramp_page) {
    AstraBootApi *bapi = (AstraBootApi *)((uint8_t *)shim + MLV2_A2BT_OFF);
    if (bapi->magic != MLV2_A2BT_MAGIC || !bapi->auto_boot) return;

    typedef void *(*ge_inst_fn)(void);
    ge_inst_fn get_ge = (ge_inst_fn)(libobj_base + LIBOBJ_GE_INST_OFF + 1u);

    uint8_t *ge = 0;
    for (uint32_t tries = 0; tries < 150u; tries++) {
        ge = (uint8_t *)get_ge();
        if (ge && (uint32_t)ge >= 0x00010000u) break;
        a2_sleep_ms(200u);
    }
    if (!ge || (uint32_t)ge < 0x00010000u) {
        a2_log_kv("ASTRA_V2_GE_TIMEOUT", (uint32_t)(uintptr_t)ge);
        return;
    }
    a2_log_kv("ASTRA_V2_GE_PTR", (uint32_t)(uintptr_t)ge);

    /* Let live view finish bringing up its initial framebuffer before auto-enabling mods. */
    a2_sleep_ms(800u);

    volatile struct pr_hub *hub = pr_hub_get_or_create(ge);
    if (!hub) {
        a2_log_str("ASTRA_V2_PRH1_FAIL\n");
        return;
    }

    uint32_t slot7_ptr = (uint32_t)(uintptr_t)&hub->slots[7];
    a2_build_auto_boot_oneshot(tramp_page, slot7_ptr, (uint32_t)(uintptr_t)bapi->auto_boot);
    __sync_synchronize();
    ml_flush_all((uint32_t)(uintptr_t)tramp_page + A2_TRAMP_AUTO_BOOT_OFF,
                 (uint32_t)(uintptr_t)tramp_page + A2_TRAMP_AUTO_BOOT_OFF + 0x24u);

    uint32_t cb_thumb = ((uint32_t)(uintptr_t)tramp_page + A2_TRAMP_AUTO_BOOT_OFF) | 1u;
    pr_hub_register(ge, 7u, cb_thumb);
    a2_log_kv("ASTRA_V2_AUTOBOOT_ARMED", cb_thumb);
}

/* ---- Background worker thread inside im.elf ---- */
static void astra_worker_main(void *arg) {
    (void)arg;

    /* 1. Ensure RAM-only tmpfs (24 MiB max; sparse, uses RAM only for actual files) on /tmp_bt */
    if (!a2_is_tmp_bt_mounted()) {
        a2_sc5(NR_MOUNT, (long)"tmpfs", (long)TMP_ROOT, (long)"tmpfs", 0, (long)"size=24576k,mode=0700");
    }
    if (!a2_is_tmp_bt_mounted()) return;

    a2_sc2(NR_MKDIR, (long)STAGE_DIR, 0700);
    a2_sc2(NR_MKDIR, (long)MODS_DIR, 0700);
    a2_sc2(NR_MKDIR, (long)ASTRA_DIR, 0700);
    a2_sc2(NR_MKDIR, (long)LUTS_DIR, 0700);
    a2_sc2(NR_MKDIR, (long)PRESETS_DIR, 0700);
    a2_log_str("ASTRA_V2_START\n");

    /* 2. Wait for libtestcmd.so, viewUnified2.so, libObj.so in /proc/self/maps */
    uint32_t view_base = 0, testcmd_base = 0, libobj_base = 0;
    for (uint32_t tries = 0; tries < 600u; tries++) {
        if (a2_find_lib_bases(&view_base, &testcmd_base, &libobj_base)) break;
        a2_sleep_ms(250u);
    }
    if (!view_base || !testcmd_base || !libobj_base) {
        a2_log_str("ASTRA_V2_MAPS_TIMEOUT\n");
        return;
    }
    a2_log_kv("ASTRA_V2_VIEW_BASE", view_base);
    a2_log_kv("ASTRA_V2_OBJ_BASE", libobj_base);

    /* 3. Allocate SD scratch on mmap (keep thread stack tiny & safe) */
    uint32_t sc_va = ml_mmap_rwx(sizeof(struct asd_scratch));
    if (!sc_va) { a2_log_str("ASTRA_V2_OOM_SCRATCH\n"); return; }
    struct asd_scratch *sc = (struct asd_scratch *)sc_va;

    /* 4. Dual-slot SD staging: Slot 1 (/dev/mmcb1) first, then Slot 2 (/dev/mmca1) */
    struct asd_result sres;
    int sd_rc = ASD_RC_NOT_READY;
    for (uint32_t tries = 0; tries < 240u; tries++) {
        sd_rc = asd_stage_dual_slot_ext(SLOT1_DEV, SLOT2_DEV, MODS_DIR, ASTRA_AUTO_CFG_PATH,
                                        LUTS_DIR, PRESETS_DIR, sc, &sres);
        if (sd_rc == ASD_RC_OK || sd_rc == ASD_RC_DISABLED || sd_rc == ASD_RC_BAD_SHA) break;
        if (sd_rc == ASD_RC_NOMODS && tries >= 20u) break; /* waited 10s past ready with no mods */
        a2_sleep_ms(500u);
    }
    if (sd_rc != ASD_RC_OK) {
        a2_log_kv("ASTRA_V2_SD_SKIP", (uint32_t)sd_rc);
        ml_munmap(sc_va, (sizeof(struct asd_scratch) + 0xfffu) & ~0xfffu);
        return;
    }
    ml_munmap(sc_va, (sizeof(struct asd_scratch) + 0xfffu) & ~0xfffu);
    a2_log_kv("ASTRA_V2_SD_SLOT", (uint32_t)sres.slot_id);
    a2_log_kv("ASTRA_V2_SD_MODE", (uint32_t)sres.mode);
    a2_log_kv("ASTRA_V2_MODS_STAGED", sres.mods_staged);
    if (sres.luts_staged) a2_log_kv("ASTRA_V2_LUTS_STAGED", sres.luts_staged);
    if (sres.presets_staged) a2_log_kv("ASTRA_V2_PRESETS_STAGED", sres.presets_staged);

    /* Mark sd-managed so astra_core scans /tmp_bt/mods exclusively */
    {
        int mfd = ml_open(MLV2_SD_MANAGED, ML_O_WR_CREAT_TRUNC);
        if (mfd >= 0) ml_close(mfd);
    }

    /* 5. Load & verify /setting/astra_core.bin */
    uint32_t core_fnv = 0, core_init_off = 0;
    uint32_t core_base = a2_load_core(&core_fnv, &core_init_off);
    if (!core_base) {
        a2_log_str("ASTRA_V2_CORE_LOAD_FAIL\n");
        return;
    }

    /* 6. Install in-process ShimState + trampolines + viewUnified2.so hooks (zero ptrace!) */
    ShimState *shim = 0;
    uint8_t *tramp_page = 0;
    int irc = a2_install_in_process(view_base, testcmd_base, core_base, core_fnv, core_init_off,
                                    &shim, &tramp_page);
    if (irc != 0) {
        a2_log_kv("ASTRA_V2_INSTALL_ERR", (uint32_t)(-irc));
        return;
    }
    a2_log_kv("ASTRA_V2_INSTALLED", (uint32_t)(uintptr_t)shim);

    /* 7. If AUTO.CFG has uncommented entries, arm one-shot PRH1 Slot 7 auto-enable on UI thread */
    if (sres.has_auto_cfg && a2_auto_cfg_has_entries()) {
        a2_schedule_auto_boot(libobj_base, shim, tramp_page);
    }

    /* 8. Exit worker thread cleanly (SYS_exit): zero lingering threads and zero periodic raw
     *    /dev/mmcb1|/dev/mmca1 reads during shooting, video playback, USB, or mid-shoot card swaps! */
    a2_log_str("ASTRA_V2_READY_DONE\n");
}

/* ---- Raw ARM EABI thread spawner (child ALWAYS exits via SYS_exit, NEVER exit_group) ---- */
static long a2_spawn_thread(void (*entry)(void *), void *arg) {
    const uint32_t stack_sz = 65536u;
    uint32_t stk = ml_mmap_rwx(stack_sz);
    if (!stk) return -12;

    /* Prepare child stack top (8-byte aligned): [sp+0] = entry, [sp+4] = arg */
    uint32_t sp_top = (stk + stack_sz - 16u) & ~7u;
    ((uint32_t *)sp_top)[0] = (uint32_t)(uintptr_t)entry;
    ((uint32_t *)sp_top)[1] = (uint32_t)(uintptr_t)arg;

    uint64_t all_sigs = ~0ULL;
    uint64_t old_sigs = 0ULL;
    a2_sc4(NR_RT_SIGPROCMASK, SIG_BLOCK, (long)&all_sigs, (long)&old_sigs, 8);

    long tid;
    __asm__ volatile(
        "mov r0, %[flags]\n\t"
        "mov r1, %[sp]\n\t"
        "mov r2, #0\n\t"
        "mov r3, #0\n\t"
        "mov r4, #0\n\t"
        "mov r7, %[nr_clone]\n\t"
        "svc #0\n\t"
        "cmp r0, #0\n\t"
        "bne 1f\n\t"
        /* Child thread: pop entry & arg, call entry(arg), then SYS_exit(0) (NOT exit_group!) */
        "ldr r4, [sp, #0]\n\t"
        "ldr r0, [sp, #4]\n\t"
        "blx r4\n\t"
        "mov r0, #0\n\t"
        "mov r7, #1\n\t"
        "svc #0\n\t"
        "b .\n\t"
        "1:\n\t"
        "mov %[out], r0\n\t"
        : [out] "=r"(tid)
        : [flags] "r"(CLONE_FLAGS), [sp] "r"(sp_top), [nr_clone] "I"(NR_CLONE)
        : "r0", "r1", "r2", "r3", "r4", "r7", "lr", "memory", "cc"
    );

    a2_sc4(NR_RT_SIGPROCMASK, SIG_SETMASK, (long)&old_sigs, 0, 8);
    if (tid < 0) ml_munmap(stk, stack_sz);
    return tid;
}

static int a2_eq_n(const char *a, const char *b, long n) {
    for (long i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}

__attribute__((constructor)) static void astra_loader_init(void) {
    char exe[64];
    long n = a2_sc3(NR_READLINK, (long)"/proc/self/exe", (long)exe, (long)sizeof(exe));
    if (n != (long)(sizeof(TARGET_IM) - 1) ||
        !a2_eq_n(exe, TARGET_IM, n) ||
        a2_sc0(NR_GETUID32) != 0 ||
        a2_sc2(NR_ACCESS, (long)DISABLE_ASTRA, 0) == 0 ||
        a2_sc2(NR_ACCESS, (long)DISABLE_SDBOOT, 0) == 0 ||
        a2_sc2(NR_ACCESS, (long)CORE_PATH, 4 /* R_OK */) != 0)
        return;

    (void)a2_spawn_thread(astra_worker_main, 0);
}
