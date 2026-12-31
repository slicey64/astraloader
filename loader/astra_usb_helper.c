/* AstraLoader v2 USB-C Jiritsu Helper (-nostdlib ARMv7 soft-float, DT_SONAME=libJit.so).
 *
 * Uploaded temporarily as /tmp/jiritsu/libJit.so over plain USB-C (Mass Storage -> Service Mode)
 * and immediately deleted by install_astra_loader_v2_usb.py — zero ESP32 multi-connector needed!
 *
 * Handshake (identical to hardware-proven run_a7m3_ram_test.py):
 *   1. DT_INIT_ARRAY constructor double-forks cleanly so dlopen() returns in <1ms.
 *   2. Detached grandchild mounts RAM tmpfs on /tmp_bt (if needed), creates /tmp_bt/al2_usb/,
 *      and polls up to 30s for /tmp_bt/al2_usb/usb_ready.
 *   3. Reads /tmp_bt/al2_usb/cmd.txt:
 *        STATUS        : inspect /setting + nflasha5 magic -> /tmp_bt/al2_usb/receipt.txt
 *        INSTALL       : SHA-256 verify chunks -> atomic /setting install + WBI1->WBI_ -> receipt
 *        INSTALL_NOWBI : SHA-256 verify chunks -> atomic /setting install (nflasha5 untouched)
 *        UNINSTALL     : remove all /setting files + restore stock WBI1 from backup -> receipt
 *
 * Zero libc imports, zero DT_NEEDED, zero /etc writes, zero VFP/NEON.
 */
#include <stdint.h>

#define TMP_ROOT       "/tmp_bt"
#define USB_DIR        "/tmp_bt/al2_usb"
#define CMD_PATH       "/tmp_bt/al2_usb/cmd.txt"
#define READY_PATH     "/tmp_bt/al2_usb/usb_ready"
#define RECEIPT_PATH   "/tmp_bt/al2_usb/receipt.txt"
#define RECEIPT_TMP    "/tmp_bt/al2_usb/receipt.tmp"
#define LOADER_SHA     "/tmp_bt/al2_usb/loader.sha"
#define CORE_SHA       "/tmp_bt/al2_usb/core.sha"

#define SETTING_DIR    "/setting"
#define MODE_DIR       "/setting/mode"
#define DMODE_PATH     "/setting/mode/dmode"
#define ENV_PATH       "/setting/env.txt"
#define ENV_NEW        "/setting/env.txt.new"
#define LOADER_DST     "/setting/astra_loader.so"
#define LOADER_NEW     "/setting/astra_loader.so.new"
#define CORE_DST       "/setting/astra_core.bin"
#define CORE_NEW       "/setting/astra_core.bin.new"
#define WBI_BAK        "/setting/nflasha5_hdr.bak"
#define WBI_BAK_NEW    "/setting/nflasha5_hdr.bak.new"
#define WBI_DEV        "/dev/nflasha5"

/* Linux ARM EABI syscall numbers */
#define NR_EXIT        1
#define NR_FORK        2
#define NR_READ        3
#define NR_WRITE       4
#define NR_OPEN        5
#define NR_CLOSE       6
#define NR_UNLINK      10
#define NR_CHMOD       15
#define NR_MOUNT       21
#define NR_ACCESS      33
#define NR_SYNC        36
#define NR_RENAME      38
#define NR_MKDIR       39
#define NR_DUP2        63
#define NR_SETSID      66
#define NR_WAIT4       114
#define NR_NANOSLEEP   162
#define NR_MMAP2       192
#define NR_MUNMAP      91
#define NR_FSTAT64     197

#define O_RDONLY       0
#define O_RDWR         2
#define O_WR_TRUNC     01101 /* O_WRONLY|O_CREAT|O_TRUNC */
#define O_WR_APP       02101 /* O_WRONLY|O_CREAT|O_APPEND */
#define O_NOFOLLOW     0100000 /* ARM Linux O_NOFOLLOW (0x8000) */

static inline long u_sc0(long n) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = 0;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7) : "memory", "cc");
    return r0;
}
static inline long u_sc1(long n, long a) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7) : "memory", "cc");
    return r0;
}
static inline long u_sc2(long n, long a, long b) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1) : "memory", "cc");
    return r0;
}
static inline long u_sc3(long n, long a, long b, long c) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory", "cc");
    return r0;
}
static inline long u_sc4(long n, long a, long b, long c, long d) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c, r3 __asm__("r3") = d;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3) : "memory", "cc");
    return r0;
}
static inline long u_sc5(long n, long a, long b, long c, long d, long e) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c, r3 __asm__("r3") = d, r4 __asm__("r4") = e;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4) : "memory", "cc");
    return r0;
}
static inline uint32_t u_mmap_rw(uint32_t len) {
    register long r0 __asm__("r0") = 0;
    register long r1 __asm__("r1") = (long)((len + 0xfffu) & ~0xfffu);
    register long r2 __asm__("r2") = 3;    /* PROT_READ|PROT_WRITE */
    register long r3 __asm__("r3") = 0x22; /* MAP_PRIVATE|MAP_ANONYMOUS */
    register long r4 __asm__("r4") = -1;
    register long r5 __asm__("r5") = 0;
    register long r7 __asm__("r7") = NR_MMAP2;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return (uint32_t)r0 >= 0xfffff000u ? 0u : (uint32_t)r0;
}

static void u_sleep_ms(uint32_t ms) {
    uint32_t sec = 0;
    while (ms >= 1000u) { ms -= 1000u; sec++; }
    long ts[2] = { (long)sec, (long)(ms * 1000000u) };
    u_sc2(NR_NANOSLEEP, (long)ts, 0);
}

static int u_eq(const void *a, const void *b, uint32_t n) {
    const uint8_t *pa = (const uint8_t *)a, *pb = (const uint8_t *)b;
    for (uint32_t i = 0; i < n; i++) if (pa[i] != pb[i]) return 0;
    return 1;
}

static char u_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static int u_write_all(int fd, const void *buf, uint32_t n) {
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t off = 0;
    while (off < n) {
        long w = u_sc3(NR_WRITE, fd, (long)(p + off), (long)(n - off));
        if (w <= 0) return -1;
        off += (uint32_t)w;
    }
    return 0;
}

static int u_read_full(int fd, void *buf, uint32_t n) {
    uint8_t *p = (uint8_t *)buf;
    uint32_t off = 0;
    while (off < n) {
        long r = u_sc3(NR_READ, fd, (long)(p + off), (long)(n - off));
        if (r <= 0) return -1;
        off += (uint32_t)r;
    }
    return 0;
}

static void u_rcpt(const char *s) {
    int fd = (int)u_sc3(NR_OPEN, (long)RECEIPT_TMP, O_WR_APP, 0600);
    if (fd < 0) return;
    uint32_t n = 0;
    while (s[n]) n++;
    u_write_all(fd, s, n);
    u_sc1(NR_CLOSE, fd);
}

/* ---- Built-in pure-C SHA-256 ---- */
struct u_sha256 {
    uint32_t h[8];
    uint64_t bits;
    uint8_t buf[64];
    uint32_t idx;
};
static uint32_t u_rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

static void u_sha_blk(struct u_sha256 *c, const uint8_t blk[64]) {
    static const uint32_t k[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t w[64];
    for (uint32_t i = 0; i < 16u; i++) {
        w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
               ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
    }
    for (uint32_t i = 16u; i < 64u; i++) {
        uint32_t s0 = u_rotr(w[i - 15], 7) ^ u_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = u_rotr(w[i - 2], 17) ^ u_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    uint32_t e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (uint32_t i = 0; i < 64u; i++) {
        uint32_t S1 = u_rotr(e, 6) ^ u_rotr(e, 11) ^ u_rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = u_rotr(a, 2) ^ u_rotr(a, 13) ^ u_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

static void u_sha_init(struct u_sha256 *c) {
    c->h[0] = 0x6a09e667u; c->h[1] = 0xbb67ae85u; c->h[2] = 0x3c6ef372u; c->h[3] = 0xa54ff53au;
    c->h[4] = 0x510e527fu; c->h[5] = 0x9b05688cu; c->h[6] = 0x1f83d9abu; c->h[7] = 0x5be0cd19u;
    c->bits = 0; c->idx = 0;
}

static void u_sha_upd(struct u_sha256 *c, const uint8_t *d, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        c->buf[c->idx++] = d[i];
        c->bits += 8u;
        if (c->idx == 64u) { u_sha_blk(c, c->buf); c->idx = 0; }
    }
}

static void u_sha_hex(struct u_sha256 *c, char out[65]) {
    uint64_t tb = c->bits;
    uint8_t pad = 0x80u;
    u_sha_upd(c, &pad, 1);
    pad = 0;
    while (c->idx != 56u) u_sha_upd(c, &pad, 1);
    uint8_t be[8];
    for (uint32_t i = 0; i < 8u; i++) be[7 - i] = (uint8_t)((tb >> (i * 8u)) & 0xffu);
    u_sha_upd(c, be, 8);
    static const char hx[] = "0123456789abcdef";
    for (uint32_t i = 0; i < 8u; i++)
        for (uint32_t j = 0; j < 8u; j++)
            out[i * 8u + j] = hx[(c->h[i] >> ((7u - j) * 4u)) & 0xfu];
    out[64] = 0;
}

static int u_read_sha_file(const char *path, char out[65]) {
    int fd = (int)u_sc3(NR_OPEN, (long)path, O_RDONLY, 0);
    if (fd < 0) return -1;
    char raw[128];
    long rd = u_sc3(NR_READ, fd, (long)raw, sizeof(raw));
    u_sc1(NR_CLOSE, fd);
    if (rd < 64) return -1;
    for (uint32_t i = 0; i < 64u; i++) {
        char c = raw[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return -1;
        out[i] = u_lower(c);
    }
    out[64] = 0;
    return 0;
}

static void u_chunk_path(char out[64], char prefix, uint32_t idx) {
    const char *dir = USB_DIR "/";
    uint32_t n = 0;
    while (dir[n]) { out[n] = dir[n]; n++; }
    out[n++] = prefix;
    uint32_t d100 = 0, d10 = 0;
    while (idx >= 100u) { idx -= 100u; d100++; }
    while (idx >= 10u)  { idx -= 10u;  d10++; }
    out[n++] = (char)('0' + d100);
    out[n++] = (char)('0' + d10);
    out[n++] = (char)('0' + idx);
    out[n] = 0;
}

static int u_install_chunked_file(char prefix, const char *sha_path, const char *tmp_dst, const char *final_dst) {
    char want[65], got[65];
    if (u_read_sha_file(sha_path, want) != 0) return -1;

    uint32_t buf_va = u_mmap_rw(131072u); /* 128 KiB assembly buffer */
    if (!buf_va) return -2;
    uint8_t *buf = (uint8_t *)buf_va;
    uint32_t total = 0;

    for (uint32_t idx = 0; idx < 16u; idx++) {
        char cp[64];
        u_chunk_path(cp, prefix, idx);
        int fd = (int)u_sc3(NR_OPEN, (long)cp, O_RDONLY, 0);
        if (fd < 0) break;
        while (total < 131072u) {
            long r = u_sc3(NR_READ, fd, (long)(buf + total), (long)(131072u - total));
            if (r <= 0) break;
            total += (uint32_t)r;
        }
        u_sc1(NR_CLOSE, fd);
        u_sc1(NR_UNLINK, (long)cp);
    }
    if (!total) { u_sc2(NR_MUNMAP, (long)buf_va, 131072); return -3; }

    struct u_sha256 sha;
    u_sha_init(&sha);
    u_sha_upd(&sha, buf, total);
    u_sha_hex(&sha, got);
    if (!u_eq(want, got, 64)) { u_sc2(NR_MUNMAP, (long)buf_va, 131072); return -4; }

    /* Write atomic .new on /setting, read back & verify SHA-256, chmod 755, rename */
    int out = (int)u_sc3(NR_OPEN, (long)tmp_dst, O_WR_TRUNC | O_NOFOLLOW, 0755);
    if (out < 0) { u_sc2(NR_MUNMAP, (long)buf_va, 131072); return -5; }
    int wrc = u_write_all(out, buf, total);
    u_sc1(NR_CLOSE, out);
    if (wrc != 0) { u_sc1(NR_UNLINK, (long)tmp_dst); u_sc2(NR_MUNMAP, (long)buf_va, 131072); return -6; }

    /* Readback verify */
    int vfd = (int)u_sc3(NR_OPEN, (long)tmp_dst, O_RDONLY, 0);
    if (vfd < 0) { u_sc1(NR_UNLINK, (long)tmp_dst); u_sc2(NR_MUNMAP, (long)buf_va, 131072); return -7; }
    u_sha_init(&sha);
    uint8_t rbuf[512];
    uint32_t vtot = 0;
    while (1) {
        long r = u_sc3(NR_READ, vfd, (long)rbuf, sizeof(rbuf));
        if (r <= 0) break;
        u_sha_upd(&sha, rbuf, (uint32_t)r);
        vtot += (uint32_t)r;
    }
    u_sc1(NR_CLOSE, vfd);
    u_sha_hex(&sha, got);
    u_sc2(NR_MUNMAP, (long)buf_va, 131072);
    if (vtot != total || !u_eq(want, got, 64)) {
        u_sc1(NR_UNLINK, (long)tmp_dst);
        return -8;
    }

    u_sc2(NR_CHMOD, (long)tmp_dst, 0755);
    if (u_sc2(NR_RENAME, (long)tmp_dst, (long)final_dst) != 0) {
        u_sc1(NR_UNLINK, (long)tmp_dst);
        return -9;
    }
    return 0;
}

static int u_is_blk_dev(int fd) {
    uint8_t st[128];
    for (uint32_t i = 0; i < sizeof(st); i++) st[i] = 0;
    if (u_sc2(NR_FSTAT64, fd, (long)st) != 0) return 0;
    uint32_t mode = (uint32_t)st[0x10] | ((uint32_t)st[0x11] << 8) | ((uint32_t)st[0x12] << 16) | ((uint32_t)st[0x13] << 24);
    return (mode & 0170000u) == 0060000u;
}

static int u_wbi_disable(void) {
    int fd = (int)u_sc3(NR_OPEN, (long)WBI_DEV, O_RDWR, 0);
    if (fd < 0) return -1;
    if (!u_is_blk_dev(fd)) { u_sc1(NR_CLOSE, fd); return -2; }
    uint8_t sec0[512], patched[512], verify[512];
    if (u_read_full(fd, sec0, 512) != 0) { u_sc1(NR_CLOSE, fd); return -3; }
    u_sc1(NR_CLOSE, fd);

    if (u_eq(sec0, "WBI_", 4)) return 0; /* already disabled */
    if (!u_eq(sec0, "WBI1", 4)) return -4;

    /* Save verified 512-byte backup if not already present */
    if (u_sc2(NR_ACCESS, (long)WBI_BAK, 0) != 0) {
        int bfd = (int)u_sc3(NR_OPEN, (long)WBI_BAK_NEW, O_WR_TRUNC | O_NOFOLLOW, 0600);
        if (bfd < 0) return -5;
        int wrc = u_write_all(bfd, sec0, 512);
        u_sc1(NR_CLOSE, bfd);
        if (wrc != 0) { u_sc1(NR_UNLINK, (long)WBI_BAK_NEW); return -6; }
        int vfd = (int)u_sc3(NR_OPEN, (long)WBI_BAK_NEW, O_RDONLY, 0);
        if (vfd < 0 || u_read_full(vfd, verify, 512) != 0 || !u_eq(sec0, verify, 512)) {
            if (vfd >= 0) u_sc1(NR_CLOSE, vfd);
            u_sc1(NR_UNLINK, (long)WBI_BAK_NEW);
            return -7;
        }
        u_sc1(NR_CLOSE, vfd);
        if (u_sc2(NR_RENAME, (long)WBI_BAK_NEW, (long)WBI_BAK) != 0) return -8;
        u_sc0(NR_SYNC);
    }

    /* Patch ONLY byte 3: '1' -> '_' (NEVER '0'!) */
    for (uint32_t i = 0; i < 512u; i++) patched[i] = sec0[i];
    patched[3] = '_';

    fd = (int)u_sc3(NR_OPEN, (long)WBI_DEV, O_RDWR, 0);
    if (fd < 0) return -9;
    int wrc = u_write_all(fd, patched, 512);
    u_sc1(NR_CLOSE, fd);
    u_sc0(NR_SYNC);
    if (wrc != 0) return -10;

    fd = (int)u_sc3(NR_OPEN, (long)WBI_DEV, O_RDONLY, 0);
    if (fd < 0 || u_read_full(fd, verify, 512) != 0 || !u_eq(patched, verify, 512)) {
        if (fd >= 0) u_sc1(NR_CLOSE, fd);
        return -11;
    }
    u_sc1(NR_CLOSE, fd);
    return 0;
}

static int u_wbi_restore(void) {
    uint8_t bak[512], verify[512];
    int has_bak = (u_sc2(NR_ACCESS, (long)WBI_BAK, 0) == 0);
    if (has_bak) {
        int bfd = (int)u_sc3(NR_OPEN, (long)WBI_BAK, O_RDONLY, 0);
        if (bfd < 0 || u_read_full(bfd, bak, 512) != 0 || !u_eq(bak, "WBI1", 4)) {
            if (bfd >= 0) u_sc1(NR_CLOSE, bfd);
            return -1;
        }
        u_sc1(NR_CLOSE, bfd);
    } else {
        int rfd = (int)u_sc3(NR_OPEN, (long)WBI_DEV, O_RDONLY, 0);
        if (rfd < 0) return -2;
        if (u_read_full(rfd, bak, 512) != 0) { u_sc1(NR_CLOSE, rfd); return -3; }
        u_sc1(NR_CLOSE, rfd);
        if (u_eq(bak, "WBI1", 4)) return 0; /* already stock WBI1 */
        if (!u_eq(bak, "WBI_", 4)) return 0; /* unknown header: leave untouched */
        bak[3] = '1'; /* exact inverse of u_wbi_disable() */
    }

    int fd = (int)u_sc3(NR_OPEN, (long)WBI_DEV, O_RDWR, 0);
    if (fd < 0 || !u_is_blk_dev(fd)) { if (fd >= 0) u_sc1(NR_CLOSE, fd); return -2; }
    int wrc = u_write_all(fd, bak, 512);
    u_sc1(NR_CLOSE, fd);
    u_sc0(NR_SYNC);
    if (wrc != 0) return -3;

    fd = (int)u_sc3(NR_OPEN, (long)WBI_DEV, O_RDONLY, 0);
    if (fd < 0 || u_read_full(fd, verify, 512) != 0 || !u_eq(bak, verify, 512)) {
        if (fd >= 0) u_sc1(NR_CLOSE, fd);
        return -4;
    }
    u_sc1(NR_CLOSE, fd);
    if (has_bak) u_sc1(NR_UNLINK, (long)WBI_BAK);
    return 0;
}

static void u_emit_status(void) {
    static const char files[7][32] = {
        DMODE_PATH, ENV_PATH, LOADER_DST, CORE_DST,
        WBI_BAK, "/setting/disable_astra_loader", "/etc/ld.so.preload"
    };
    for (uint32_t i = 0; i < 7u; i++) {
        u_rcpt(u_sc2(NR_ACCESS, (long)files[i], 0) == 0 ? "PRESENT: " : "absent : ");
        u_rcpt(files[i]);
        u_rcpt("\n");
    }
    uint8_t sec0[512];
    int fd = (int)u_sc3(NR_OPEN, (long)WBI_DEV, O_RDONLY, 0);
    if (fd >= 0 && u_read_full(fd, sec0, 512) == 0) {
        u_sc1(NR_CLOSE, fd);
        u_rcpt("nflasha5: ");
        if (u_eq(sec0, "WBI1", 4)) u_rcpt("WBI1\n");
        else if (u_eq(sec0, "WBI_", 4)) u_rcpt("WBI_\n");
        else if (u_eq(sec0, "WBI0", 4)) u_rcpt("WBI0\n");
        else u_rcpt("OTHER\n");
    } else {
        if (fd >= 0) u_sc1(NR_CLOSE, fd);
        u_rcpt("nflasha5: READ_ERR\n");
    }
}

static int u_tmp_bt_mounted(void) {
    int fd = (int)u_sc3(NR_OPEN, (long)"/proc/mounts", O_RDONLY, 0);
    if (fd < 0) return 0;
    uint32_t buf_va = u_mmap_rw(16384u);
    if (!buf_va) { u_sc1(NR_CLOSE, fd); return 0; }
    char *buf = (char *)buf_va;
    uint32_t total = 0;
    while (total < 16384u) {
        long n = u_sc3(NR_READ, fd, (long)(buf + total), (long)(16384u - total));
        if (n <= 0) break;
        total += (uint32_t)n;
    }
    u_sc1(NR_CLOSE, fd);
    int found = 0;
    for (uint32_t i = 0; i + 9u <= total; i++) {
        if (u_eq(buf + i, " /tmp_bt ", 9u)) { found = 1; break; }
    }
    u_sc2(NR_MUNMAP, (long)buf_va, 16384);
    return found;
}

static void u_worker(void) {
    if (!u_tmp_bt_mounted()) {
        u_sc5(NR_MOUNT, (long)"tmpfs", (long)TMP_ROOT, (long)"tmpfs", 6 /* MS_NOSUID|MS_NODEV */, (long)"size=4096k,mode=0700");
    }
    u_sc2(NR_MKDIR, (long)USB_DIR, 0700);
    u_sc1(NR_UNLINK, (long)RECEIPT_PATH);
    u_sc1(NR_UNLINK, (long)RECEIPT_TMP);

    /* Wait up to 30s for host to finish uploading cmd + chunks + usb_ready */
    int ready = 0;
    for (uint32_t i = 0; i < 150u; i++) {
        if (u_sc2(NR_ACCESS, (long)READY_PATH, 0) == 0) { ready = 1; break; }
        u_sleep_ms(200u);
    }
    if (!ready) u_sc1(NR_EXIT, 0);
    char cmd[32];
    for (uint32_t i = 0; i < sizeof(cmd); i++) cmd[i] = 0;
    int cfd = (int)u_sc3(NR_OPEN, (long)CMD_PATH, O_RDONLY, 0);
    if (cfd >= 0) {
        u_sc3(NR_READ, cfd, (long)cmd, sizeof(cmd) - 1u);
        u_sc1(NR_CLOSE, cfd);
    }

    if (u_eq(cmd, "STATUS", 6)) {
        u_emit_status();
        u_rcpt("AL2_USB_RESULT=OK\n");
    } else if (u_eq(cmd, "INSTALL", 7)) {
        int no_wbi = u_eq(cmd, "INSTALL_NOWBI", 13);
        if (u_install_chunked_file('l', LOADER_SHA, LOADER_NEW, LOADER_DST) != 0) {
            u_rcpt("AL2_USB_ERR=LOADER_FAIL\n");
        } else if (u_install_chunked_file('c', CORE_SHA, CORE_NEW, CORE_DST) != 0) {
            u_rcpt("AL2_USB_ERR=CORE_FAIL\n");
        } else {
            /* Clean legacy sd_boot files */
            u_sc1(NR_UNLINK, (long)"/setting/mlv2_sd_boot_hook.so");
            u_sc1(NR_UNLINK, (long)"/setting/mlv2_card_read.elf");
            u_sc1(NR_UNLINK, (long)"/setting/mlv2_sd_boot.sh");

            /* Atomic /setting/env.txt + 0-byte /setting/mode/dmode */
            const char *env_line = "LD_PRELOAD=/setting/astra_loader.so\n";
            int efd = (int)u_sc3(NR_OPEN, (long)ENV_NEW, O_WR_TRUNC | O_NOFOLLOW, 0644);
            if (efd < 0 || u_write_all(efd, env_line, 36u) != 0) {
                if (efd >= 0) u_sc1(NR_CLOSE, efd);
                u_rcpt("AL2_USB_ERR=ENV_FAIL\n");
            } else {
                u_sc1(NR_CLOSE, efd);
                u_sc2(NR_RENAME, (long)ENV_NEW, (long)ENV_PATH);
                u_sc2(NR_MKDIR, (long)MODE_DIR, 0755);
                int dfd = (int)u_sc3(NR_OPEN, (long)DMODE_PATH, O_WR_TRUNC | O_NOFOLLOW, 0644);
                if (dfd >= 0) u_sc1(NR_CLOSE, dfd);
                u_sc0(NR_SYNC);

                int wrc = no_wbi ? 0 : u_wbi_disable();
                if (wrc != 0) {
                    u_rcpt("AL2_USB_ERR=WBI_DISABLE_FAIL\n");
                } else {
                    u_emit_status();
                    u_rcpt("AL2_USB_RESULT=OK\n");
                }
            }
        }
    } else if (u_eq(cmd, "UNINSTALL", 9)) {
        u_sc1(NR_UNLINK, (long)DMODE_PATH);
        u_sc1(NR_UNLINK, (long)ENV_PATH);
        u_sc1(NR_UNLINK, (long)LOADER_DST);
        u_sc1(NR_UNLINK, (long)CORE_DST);
        u_sc1(NR_UNLINK, (long)"/setting/disable_astra_loader");
        u_sc1(NR_UNLINK, (long)"/setting/disable_sd_boot");
        u_sc1(NR_UNLINK, (long)"/setting/mlv2_sd_boot_hook.so");
        u_sc1(NR_UNLINK, (long)"/setting/mlv2_card_read.elf");
        u_sc1(NR_UNLINK, (long)"/setting/mlv2_sd_boot.sh");
        int wrc = u_wbi_restore();
        u_sc0(NR_SYNC);
        if (wrc != 0) {
            u_rcpt("AL2_USB_ERR=WBI_RESTORE_FAIL\n");
        } else {
            u_emit_status();
            u_rcpt("AL2_USB_RESULT=OK\n");
        }
    } else {
        u_rcpt("AL2_USB_ERR=BAD_CMD\n");
    }

    u_sc2(NR_RENAME, (long)RECEIPT_TMP, (long)RECEIPT_PATH);
    u_sc1(NR_UNLINK, (long)READY_PATH);
    u_sc1(NR_UNLINK, (long)CMD_PATH);
    u_sc1(NR_UNLINK, (long)LOADER_SHA);
    u_sc1(NR_UNLINK, (long)CORE_SHA);
    u_sc1(NR_EXIT, 0);
}

__attribute__((constructor)) static void astra_usb_entry(void) {
    long child = u_sc0(NR_FORK);
    if (child < 0) return;
    if (child > 0) {
        while (u_sc4(NR_WAIT4, child, 0, 0, 0) == -4 /* -EINTR */) {}
        return;
    }
    if (u_sc0(NR_FORK) != 0) u_sc1(NR_EXIT, 0);
    (void)u_sc0(NR_SETSID);
    for (long fd = 0; fd < 256; fd++) u_sc1(NR_CLOSE, fd);
    (void)u_sc3(NR_OPEN, (long)"/dev/null", O_RDONLY, 0);
    (void)u_sc3(NR_OPEN, (long)"/dev/null", 1, 0);
    (void)u_sc2(NR_DUP2, 1, 2);
    u_worker();
}
