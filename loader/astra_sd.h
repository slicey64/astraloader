/* Dual-slot FAT32 + exFAT read-only SD mod stager for AstraLoader v2.
 *
 * Supports BOTH hardware-verified ILCE-7M3 FW 4.04 SD slots:
 *   - Slot 1 (bottom, UHS-II): /dev/mmcb1 (block major 250, minor 31 -> rdev 0xfa1f)
 *   - Slot 2 (top, UHS-I):     /dev/mmca1 (block major 250, minor 11 -> rdev 0xfa0b)
 *
 * Loading priority on each slot:
 *   1. Kill switches on card root (MODS.OFF / MLV2.OFF / disable_hook / disable.txt) -> DISABLED
 *   2. Loose /MODS/ folder (*.mod up to 48 files + optional /MODS/AUTO.CFG or root AUTO.CFG)
 *   3. Legacy fallback: MLV2.TAR (+ SHA-256 verification against MLV2.SHA if present)
 *
 * Compiles cleanly both as freestanding -nostdlib ARMv7 (raw Linux EABI syscalls)
 * and as a macOS/Linux host test library (-DASTRA_HOST_TEST=1).
 */
#ifndef ASTRA_SD_H
#define ASTRA_SD_H

#include <stdint.h>

#define ASD_SECTOR        512u
#define ASD_IO_CHUNK      4096u
#define ASD_MAX_MODS         48u
#define ASD_MAX_MOD_BYTES    (2u * 1024u * 1024u)
#define ASD_MAX_TAR_BYTES    (4u * 1024u * 1024u)
#define ASD_MAX_CFG_BYTES    4096u
#define ASD_MAX_LUTS         16u
#define ASD_MAX_LUT_BYTES    (2u * 1024u * 1024u)
#define ASD_MAX_PRESETS      16u
#define ASD_MAX_PRESET_BYTES (32u * 1024u)
#define ASD_FAT32_EOC     0x0ffffff8u
#define ASD_EXFAT_EOC     0xfffffff8u

#define ASD_RC_OK         0
#define ASD_RC_NOMODS     1
#define ASD_RC_DISABLED   2
#define ASD_RC_NOT_READY  3
#define ASD_RC_BAD_SHA    4
#define ASD_RC_IO_ERR     5

struct asd_fs {
    unsigned is_exfat;
    uint32_t total_sectors;
    uint32_t fat_lba;
    uint32_t fat_sectors;
    uint32_t data_lba;
    uint32_t spc;
    uint32_t max_cluster;
    uint32_t root_cluster;
};

struct asd_entry {
    uint32_t cluster;
    uint32_t bytes;
    unsigned directory;
    unsigned no_fat_chain;
};

struct asd_result {
    int      slot_id;        /* 1 = Slot 1 (/dev/mmcb1), 2 = Slot 2 (/dev/mmca1) */
    int      mode;           /* 1 = loose /MODS/, 2 = legacy MLV2.TAR */
    uint32_t mods_staged;
    int      has_auto_cfg;
    uint32_t luts_staged;
    uint32_t presets_staged;
};

struct asd_scratch {
    unsigned char io_buf[ASD_IO_CHUNK];
    unsigned char sec_buf[ASD_SECTOR];
    unsigned char fat_sec[ASD_SECTOR];
    unsigned char tar_hdr[ASD_SECTOR];
};

/* ---- Platform I/O bridge (raw ARM EABI syscalls vs host POSIX) ---- */
#ifdef ASTRA_HOST_TEST
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
static inline int asd_open_ro(const char *p) { return open(p, O_RDONLY | O_NONBLOCK); }
static inline int asd_open_wtrunc(const char *p) { return open(p, O_WRONLY | O_CREAT | O_TRUNC, 0600); }
static inline int asd_close(int fd) { return close(fd); }
static inline int asd_unlink(const char *p) { return unlink(p); }
static inline int asd_write(int fd, const void *b, unsigned n) { return (int)write(fd, b, n); }
static inline int asd_pread(int fd, void *b, uint64_t off, unsigned n) {
    return pread(fd, b, n, (off_t)off) == (ssize_t)n ? 0 : -1;
}
static inline int asd_check_blk_rdev(int fd, uint32_t expected_rdev) {
    (void)expected_rdev;
    struct stat st;
    return fstat(fd, &st) == 0 && (S_ISREG(st.st_mode) || S_ISBLK(st.st_mode));
}
#else
#define ASD_O_RDONLY    0
#define ASD_O_WRTRUNC   01101   /* O_WRONLY|O_CREAT|O_TRUNC */
#define ASD_O_NONBLOCK  04000
#define ASD_O_NOFOLLOW  0400000

static inline long asd_sc1(long n, long a) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7) : "memory", "cc");
    return r0;
}
static inline long asd_sc2(long n, long a, long b) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1) : "memory", "cc");
    return r0;
}
static inline long asd_sc3(long n, long a, long b, long c) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory", "cc");
    return r0;
}
static inline long asd_sc5(long n, long a, long b, long c, long d, long e) {
    register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c, r3 __asm__("r3") = d, r4 __asm__("r4") = e;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4) : "memory", "cc");
    return r0;
}
static inline int asd_open_ro(const char *p) { return (int)asd_sc3(5, (long)p, ASD_O_RDONLY | ASD_O_NOFOLLOW | ASD_O_NONBLOCK, 0); }
static inline int asd_open_wtrunc(const char *p) { return (int)asd_sc3(5, (long)p, ASD_O_WRTRUNC | ASD_O_NOFOLLOW, 0600); }
static inline int asd_close(int fd) { return (int)asd_sc1(6, fd); }
static inline int asd_unlink(const char *p) { return (int)asd_sc1(10, (long)p); }
static inline int asd_write(int fd, const void *b, unsigned n) { return (int)asd_sc3(4, fd, (long)b, (long)n); }
static inline int asd_pread(int fd, void *out, uint64_t off, unsigned size) {
    uint64_t res = 0;
    if (asd_sc5(140 /* _llseek */, fd, (long)(uint32_t)(off >> 32), (long)(uint32_t)off, (long)&res, 0) < 0)
        return -1;
    unsigned char *p = (unsigned char *)out;
    unsigned got = 0;
    while (got < size) {
        long r = asd_sc3(3 /* read */, fd, (long)(p + got), (long)(size - got));
        if (r <= 0) return -1;
        got += (unsigned)r;
    }
    return 0;
}
/* Linux ARM EABI struct stat64 layout (verified against kernel 3.0.27 arch/arm/include/asm/stat.h):
 *   +0x00 u64 st_dev
 *   +0x10 u32 st_mode
 *   +0x20 u64 st_rdev  (major<<8 | minor for minor<256: 250:11=0xfa0b, 250:31=0xfa1f)
 */
static inline int asd_check_blk_rdev(int fd, uint32_t expected_rdev) {
    unsigned char st[128];
    for (unsigned i = 0; i < sizeof(st); i++) st[i] = 0;
    if (asd_sc2(197 /* fstat64 */, fd, (long)st) != 0) return 0;
    uint32_t mode = (uint32_t)st[0x10] | ((uint32_t)st[0x11] << 8) | ((uint32_t)st[0x12] << 16) | ((uint32_t)st[0x13] << 24);
    uint32_t rdev = (uint32_t)st[0x20] | ((uint32_t)st[0x21] << 8) | ((uint32_t)st[0x22] << 16) | ((uint32_t)st[0x23] << 24);
    return ((mode & 0170000u) == 0060000u) && (rdev == expected_rdev);
}
#endif

/* ---- Tiny freestanding helpers ---- */
static void asd_zero(void *p, unsigned n) {
    unsigned char *b = (unsigned char *)p;
    for (unsigned i = 0; i < n; i++) b[i] = 0;
}
static int asd_eq(const void *a, const void *b, unsigned n) {
    const unsigned char *pa = (const unsigned char *)a, *pb = (const unsigned char *)b;
    for (unsigned i = 0; i < n; i++) if (pa[i] != pb[i]) return 0;
    return 1;
}
static char asd_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int asd_streq_ci(const char *a, const char *b) {
    while (*a && *b) { if (asd_lower(*a) != asd_lower(*b)) return 0; a++; b++; }
    return *a == 0 && *b == 0;
}
static int asd_ends_mod(const char *s) {
    unsigned n = 0;
    while (s[n]) n++;
    return n > 4u && s[n - 4] == '.' && asd_lower(s[n - 3]) == 'm' &&
           asd_lower(s[n - 2]) == 'o' && asd_lower(s[n - 1]) == 'd';
}
static int asd_safe_plain_name(const char *s) {
    if (!s[0] || s[0] == '.') return 0;
    unsigned n = 0;
    for (; s[n]; n++) {
        char c = s[n];
        if (c == '/' || c == '\\' || c < 0x20 || c > 0x7e) return 0;
    }
    return n < 64u;
}
static void asd_join(char *out, unsigned cap, const char *dir, const char *name) {
    unsigned i = 0;
    while (*dir && i + 2u < cap) out[i++] = *dir++;
    if (i && out[i - 1] != '/' && i + 2u < cap) out[i++] = '/';
    while (*name && i + 1u < cap) out[i++] = *name++;
    out[i] = 0;
}
static int asd_write_all(int fd, const unsigned char *buf, unsigned len) {
    unsigned off = 0;
    while (off < len) {
        int w = asd_write(fd, buf + off, len - off);
        if (w <= 0) return -1;
        off += (unsigned)w;
    }
    return 0;
}
static uint32_t asd_le16(const unsigned char *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t asd_le32(const unsigned char *p) { return asd_le16(p) | (asd_le16(p + 2) << 16); }
static uint64_t asd_le64(const unsigned char *p) { return (uint64_t)asd_le32(p) | ((uint64_t)asd_le32(p + 4) << 32); }

/* ---- Compact pure-C SHA-256 (for legacy MLV2.TAR + MLV2.SHA verification) ---- */
struct asd_sha256 {
    uint32_t h[8];
    uint64_t bits;
    unsigned char buf[64];
    unsigned idx;
};

static uint32_t asd_rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static void asd_sha256_block(struct asd_sha256 *ctx, const unsigned char blk[64]) {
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
    for (unsigned i = 0; i < 16u; i++) {
        w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
               ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
    }
    for (unsigned i = 16u; i < 64u; i++) {
        uint32_t s0 = asd_rotr(w[i - 15], 7) ^ asd_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = asd_rotr(w[i - 2], 17) ^ asd_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint32_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];
    for (unsigned i = 0; i < 64u; i++) {
        uint32_t S1 = asd_rotr(e, 6) ^ asd_rotr(e, 11) ^ asd_rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = asd_rotr(a, 2) ^ asd_rotr(a, 13) ^ asd_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

static void asd_sha256_init(struct asd_sha256 *ctx) {
    ctx->h[0] = 0x6a09e667u; ctx->h[1] = 0xbb67ae85u; ctx->h[2] = 0x3c6ef372u; ctx->h[3] = 0xa54ff53au;
    ctx->h[4] = 0x510e527fu; ctx->h[5] = 0x9b05688cu; ctx->h[6] = 0x1f83d9abu; ctx->h[7] = 0x5be0cd19u;
    ctx->bits = 0;
    ctx->idx = 0;
}

static void asd_sha256_update(struct asd_sha256 *ctx, const unsigned char *data, unsigned len) {
    for (unsigned i = 0; i < len; i++) {
        ctx->buf[ctx->idx++] = data[i];
        ctx->bits += 8u;
        if (ctx->idx == 64u) {
            asd_sha256_block(ctx, ctx->buf);
            ctx->idx = 0;
        }
    }
}

static void asd_sha256_hex(struct asd_sha256 *ctx, char out_hex[65]) {
    uint64_t total_bits = ctx->bits;
    unsigned char pad = 0x80u;
    asd_sha256_update(ctx, &pad, 1);
    pad = 0;
    while (ctx->idx != 56u) asd_sha256_update(ctx, &pad, 1);
    unsigned char len_be[8];
    for (unsigned i = 0; i < 8u; i++) len_be[7 - i] = (unsigned char)((total_bits >> (i * 8u)) & 0xffu);
    asd_sha256_update(ctx, len_be, 8);
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < 8u; i++) {
        for (unsigned j = 0; j < 8u; j++) {
            out_hex[i * 8u + j] = hex[(ctx->h[i] >> ((7u - j) * 4u)) & 0xfu];
        }
    }
    out_hex[64] = 0;
}

/* ---- FAT32 / exFAT core ---- */
static int asd_read_secs(int fd, void *out, uint32_t lba, uint32_t secs, uint32_t limit) {
    if (!secs || secs > (ASD_IO_CHUNK / ASD_SECTOR)) return -1;
    if (limit && (lba >= limit || secs > limit - lba)) return -1;
    return asd_pread(fd, out, (uint64_t)lba * ASD_SECTOR, secs * ASD_SECTOR);
}
static int asd_valid_clu(const struct asd_fs *fs, uint32_t c) { return c >= 2u && c <= fs->max_cluster; }
static uint32_t asd_clu_lba(const struct asd_fs *fs, uint32_t c) { return fs->data_lba + (c - 2u) * fs->spc; }

static int asd_next_clu(int fd, const struct asd_fs *fs, struct asd_scratch *sc, uint32_t *clu) {
    uint32_t sec_idx = (*clu) >> 7;
    uint32_t ent_off = ((*clu) & 127u) * 4u;
    if (sec_idx >= fs->fat_sectors) return -1;
    if (asd_read_secs(fd, sc->fat_sec, fs->fat_lba + sec_idx, 1, fs->total_sectors)) return -1;
    uint32_t v = asd_le32(sc->fat_sec + ent_off);
    *clu = fs->is_exfat ? v : (v & 0x0fffffffu);
    return 0;
}

static int asd_parse_fs(int fd, struct asd_fs *fs, struct asd_scratch *sc) {
    asd_zero(fs, sizeof(*fs));
    if (asd_read_secs(fd, sc->sec_buf, 0, 1, 0) || asd_le16(sc->sec_buf + 510) != 0xaa55u) return -1;

    if (asd_eq(sc->sec_buf + 3, "EXFAT   ", 8)) {
        unsigned bps_s = sc->sec_buf[108], spc_s = sc->sec_buf[109], nfats = sc->sec_buf[110];
        uint64_t vol_len = asd_le64(sc->sec_buf + 72);
        uint32_t fat_off = asd_le32(sc->sec_buf + 80), fat_len = asd_le32(sc->sec_buf + 84);
        uint32_t heap_off = asd_le32(sc->sec_buf + 88), clu_cnt = asd_le32(sc->sec_buf + 92), root_clu = asd_le32(sc->sec_buf + 96);
        if (bps_s != 9u || spc_s > 12u || (nfats != 1u && nfats != 2u)) return -1;
        if (fat_off < 24u || !fat_len || !clu_cnt || root_clu < 2u || root_clu > clu_cnt + 1u) return -1;
        uint32_t spc = 1u << spc_s;
        uint64_t min_heap = (uint64_t)fat_off + (uint64_t)nfats * fat_len;
        uint64_t end_lba = (uint64_t)heap_off + (uint64_t)clu_cnt * spc;
        if (heap_off < min_heap || end_lba > 0xffffffffULL || (vol_len && end_lba > vol_len)) return -1;
        fs->is_exfat = 1;
        fs->total_sectors = vol_len && vol_len <= 0xffffffffULL ? (uint32_t)vol_len : (uint32_t)end_lba;
        fs->fat_lba = fat_off;
        fs->fat_sectors = fat_len;
        fs->data_lba = heap_off;
        fs->spc = spc;
        fs->max_cluster = clu_cnt + 1u;
        fs->root_cluster = root_clu;
        return 0;
    }

    uint32_t bps = asd_le16(sc->sec_buf + 11), spc = sc->sec_buf[13], rsvd = asd_le16(sc->sec_buf + 14);
    uint32_t nfats = sc->sec_buf[16], root_ent = asd_le16(sc->sec_buf + 17), tot16 = asd_le16(sc->sec_buf + 19);
    uint32_t fatsz16 = asd_le16(sc->sec_buf + 22), tot32 = asd_le32(sc->sec_buf + 32);
    uint32_t tot_sec = tot32 ? tot32 : tot16;
    uint32_t fatsz32 = asd_le32(sc->sec_buf + 36), root_clu = asd_le32(sc->sec_buf + 44);
    if (bps != ASD_SECTOR || !spc || (spc & (spc - 1u)) || spc > 128u) return -1;
    if (!rsvd || (nfats != 1u && nfats != 2u) || root_ent != 0u || (tot16 && tot32) || fatsz16 != 0u) return -1;
    if (tot_sec < 2048u || !fatsz32 || root_clu < 2u) return -1;
    uint64_t data_lba = (uint64_t)rsvd + (uint64_t)nfats * fatsz32;
    if (data_lba >= tot_sec) return -1;
    uint32_t data_secs = tot_sec - (uint32_t)data_lba;
    for (uint32_t s = spc; s > 1u; s >>= 1) data_secs >>= 1;
    if (data_secs < 1u || root_clu > data_secs + 1u) return -1;
    fs->is_exfat = 0;
    fs->total_sectors = tot_sec;
    fs->fat_lba = rsvd;
    fs->fat_sectors = fatsz32;
    fs->data_lba = (uint32_t)data_lba;
    fs->spc = spc;
    fs->max_cluster = data_secs + 1u;
    fs->root_cluster = root_clu;
    return 0;
}

/* Directory walker callback: return 1 to stop early, 0 to continue, <0 on error. */
typedef int (*asd_dir_cb)(const char *name, const struct asd_entry *ent, void *ctx);

static int asd_walk_fat32(int fd, const struct asd_fs *fs, struct asd_scratch *sc,
                          uint32_t start_clu, asd_dir_cb cb, void *ctx) {
    char lfn[66];
    asd_zero(lfn, sizeof(lfn));
    unsigned remaining = 0, sequence = 0;
    unsigned char checksum = 0;
    static const unsigned offsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    uint32_t cluster = start_clu;
    unsigned secs_seen = 0;
    while (cluster < ASD_FAT32_EOC && secs_seen < 256u) {
        if (!asd_valid_clu(fs, cluster)) return -1;
        uint32_t base_lba = asd_clu_lba(fs, cluster);
        for (uint32_t s = 0; s < fs->spc && secs_seen < 256u; s++, secs_seen++) {
            if (asd_read_secs(fd, sc->sec_buf, base_lba + s, 1, fs->total_sectors)) return -1;
            for (unsigned off = 0; off < ASD_SECTOR; off += 32u) {
                const unsigned char *e = sc->sec_buf + off;
                if (!e[0]) return 0;
                if (e[0] == 0xe5u) { sequence = 0; continue; }
                if (e[11] == 15u) {
                    unsigned order = e[0] & 31u;
                    if (e[0] & 64u) {
                        sequence = remaining = order <= 5u ? order : 0u;
                        checksum = e[13];
                        asd_zero(lfn, sizeof(lfn));
                    }
                    if (!order || order != remaining || e[13] != checksum) { sequence = 0; continue; }
                    for (unsigned i = 0; i < 13u; i++) {
                        uint32_t c = asd_le16(e + offsets[i]);
                        lfn[(order - 1u) * 13u + i] = c == 0xffffu ? 0 : (c <= 127u ? (char)c : '?');
                    }
                    remaining--;
                    continue;
                }
                unsigned char actual = 0;
                for (unsigned i = 0; i < 11u; i++)
                    actual = (unsigned char)(((actual & 1u ? 128u : 0u) | (actual >> 1)) + e[i]);
                char short_name[13];
                unsigned n = 0;
                for (unsigned i = 0; i < 8u && e[i] != ' '; i++) short_name[n++] = (char)e[i];
                if (e[8] != ' ') {
                    short_name[n++] = '.';
                    for (unsigned i = 8u; i < 11u && e[i] != ' '; i++) short_name[n++] = (char)e[i];
                }
                short_name[n] = 0;
                const char *name = (sequence && !remaining && actual == checksum) ? lfn : short_name;
                sequence = 0;
                if (e[11] & 8u) continue; /* volume label */
                struct asd_entry ent;
                ent.cluster = (asd_le16(e + 20) << 16) | asd_le16(e + 26);
                ent.bytes = asd_le32(e + 28);
                ent.directory = !!(e[11] & 16u);
                ent.no_fat_chain = 0;
                int r = cb(name, &ent, ctx);
                if (r != 0) return r;
            }
        }
        if (asd_next_clu(fd, fs, sc, &cluster)) return -1;
    }
    return cluster >= ASD_FAT32_EOC ? 0 : -1;
}

static int asd_walk_exfat(int fd, const struct asd_fs *fs, struct asd_scratch *sc,
                          uint32_t start_clu, unsigned dir_no_chain, uint32_t dir_bytes,
                          asd_dir_cb cb, void *ctx) {
    uint32_t cluster = start_clu;
    unsigned secs_seen = 0;
    uint32_t clu_limit = 256u;
    if (dir_no_chain && dir_bytes) {
        uint32_t clu_bytes = fs->spc << 9;
        uint32_t tmp = (dir_bytes + clu_bytes - 1u) >> 9;
        for (uint32_t s = fs->spc; s > 1u; s >>= 1) tmp >>= 1;
        clu_limit = tmp ? tmp : 1u;
    }
    uint32_t clu_idx = 0;
    unsigned state = 0, sec_rem = 0, name_rem = 0, name_pos = 0, is_dir = 0, no_chain = 0;
    uint32_t first_clu = 0;
    uint64_t valid_len = 0, data_len = 0;
    char name_buf[66];
    asd_zero(name_buf, sizeof(name_buf));

    while (cluster < ASD_EXFAT_EOC && secs_seen < 256u && clu_idx < clu_limit) {
        if (!asd_valid_clu(fs, cluster)) return -1;
        uint32_t base_lba = asd_clu_lba(fs, cluster);
        for (uint32_t s = 0; s < fs->spc && secs_seen < 256u; s++, secs_seen++) {
            if (asd_read_secs(fd, sc->sec_buf, base_lba + s, 1, fs->total_sectors)) return -1;
            for (unsigned off = 0; off < ASD_SECTOR; off += 32u) {
                const unsigned char *e = sc->sec_buf + off;
                if (!e[0]) return 0;
                if (!(e[0] & 0x80u)) { state = 0; continue; }
                if (e[0] == 0x85u) {
                    sec_rem = e[1];
                    is_dir = !!(asd_le16(e + 4) & 0x10u);
                    state = sec_rem >= 2u ? 1u : 0u;
                    asd_zero(name_buf, sizeof(name_buf));
                    name_pos = 0;
                } else if (state == 1u && e[0] == 0xc0u) {
                    no_chain = !!(e[1] & 2u);
                    name_rem = e[3];
                    valid_len = asd_le64(e + 8);
                    first_clu = asd_le32(e + 20);
                    data_len = asd_le64(e + 24);
                    sec_rem--;
                    state = (name_rem > 0u && name_rem <= 64u && sec_rem > 0u) ? 2u : 0u;
                } else if (state == 2u && e[0] == 0xc1u) {
                    for (unsigned i = 0; i < 15u && name_rem > 0u; i++, name_rem--) {
                        uint32_t ch = asd_le16(e + 2u + i * 2u);
                        if (name_pos < 64u) name_buf[name_pos++] = (ch > 0u && ch <= 127u) ? (char)ch : '?';
                    }
                    sec_rem--;
                    if (name_rem == 0u) {
                        name_buf[name_pos] = 0;
                        state = 0;
                        if (valid_len <= data_len && valid_len <= 0xffffffffULL) {
                            struct asd_entry ent;
                            ent.cluster = first_clu;
                            ent.bytes = (uint32_t)valid_len;
                            ent.directory = is_dir;
                            ent.no_fat_chain = no_chain;
                            int r = cb(name_buf, &ent, ctx);
                            if (r != 0) return r;
                        }
                    } else if (sec_rem == 0u) {
                        state = 0;
                    }
                } else {
                    state = 0;
                }
            }
        }
        clu_idx++;
        if (dir_no_chain) {
            cluster++;
        } else if (asd_next_clu(fd, fs, sc, &cluster)) {
            return -1;
        }
    }
    return 0;
}

static int asd_walk_dir(int fd, const struct asd_fs *fs, struct asd_scratch *sc,
                        const struct asd_entry *dir_ent, asd_dir_cb cb, void *ctx) {
    if (!dir_ent) {
        return fs->is_exfat ? asd_walk_exfat(fd, fs, sc, fs->root_cluster, 0, 0, cb, ctx)
                            : asd_walk_fat32(fd, fs, sc, fs->root_cluster, cb, ctx);
    }
    return fs->is_exfat ? asd_walk_exfat(fd, fs, sc, dir_ent->cluster, dir_ent->no_fat_chain, dir_ent->bytes, cb, ctx)
                        : asd_walk_fat32(fd, fs, sc, dir_ent->cluster, cb, ctx);
}

struct asd_find_ctx {
    const char *wanted;
    struct asd_entry *out;
    int found;
};
static int asd_find_cb(const char *name, const struct asd_entry *ent, void *v) {
    struct asd_find_ctx *fc = (struct asd_find_ctx *)v;
    if (asd_streq_ci(name, fc->wanted)) {
        *fc->out = *ent;
        fc->found = 1;
        return 1;
    }
    return 0;
}
static int asd_find(int fd, const struct asd_fs *fs, struct asd_scratch *sc,
                    const struct asd_entry *dir_ent, const char *wanted, struct asd_entry *out) {
    struct asd_find_ctx fc;
    fc.wanted = wanted;
    fc.out = out;
    fc.found = 0;
    int r = asd_walk_dir(fd, fs, sc, dir_ent, asd_find_cb, &fc);
    if (r < 0) return -1;
    return fc.found ? 1 : 0;
}

static int asd_extract_file(int fd, const struct asd_fs *fs, struct asd_scratch *sc,
                            struct asd_entry item, const char *out_path,
                            uint32_t max_bytes, int require_smod, struct asd_sha256 *sha) {
    if (item.directory || !item.bytes || item.bytes > max_bytes) return -1;
    int out = out_path ? asd_open_wtrunc(out_path) : -1;
    if (out_path && out < 0) return -1;
    int rc = 0;
    unsigned clusters = 0;
    int first_chunk = 1;
    while (item.bytes) {
        if (!asd_valid_clu(fs, item.cluster) || ++clusters > 2048u) { rc = -1; break; }
        uint32_t cur_lba = asd_clu_lba(fs, item.cluster);
        uint32_t sec_left = fs->spc;
        while (sec_left && item.bytes) {
            uint32_t chunk_secs = sec_left < (ASD_IO_CHUNK / ASD_SECTOR) ? sec_left : (ASD_IO_CHUNK / ASD_SECTOR);
            uint32_t chunk_bytes = chunk_secs * ASD_SECTOR;
            if (asd_read_secs(fd, sc->io_buf, cur_lba, chunk_secs, fs->total_sectors)) { rc = -1; break; }
            unsigned to_write = item.bytes < chunk_bytes ? item.bytes : chunk_bytes;
            if (first_chunk) {
                first_chunk = 0;
                if (require_smod) {
                    if (to_write < 16u || !asd_eq(sc->io_buf, "SMOD", 4)) { rc = -1; break; }
                    uint32_t ver = asd_le32(sc->io_buf + 4);
                    if (ver != 1u && ver != 2u) { rc = -1; break; }
                }
            }
            if (sha) asd_sha256_update(sha, sc->io_buf, to_write);
            if (out >= 0 && asd_write_all(out, sc->io_buf, to_write)) { rc = -1; break; }
            item.bytes -= to_write;
            cur_lba += chunk_secs;
            sec_left -= chunk_secs;
        }
        if (rc || !item.bytes) break;
        if (item.no_fat_chain) item.cluster++;
        else if (asd_next_clu(fd, fs, sc, &item.cluster)) { rc = -1; break; }
    }
    if (out >= 0) {
        if (asd_close(out)) rc = -1;
        if (rc && out_path) asd_unlink(out_path);
    }
    return rc;
}

static int asd_read_small(int fd, const struct asd_fs *fs, struct asd_scratch *sc,
                          struct asd_entry item, unsigned char *buf, unsigned max_len) {
    if (item.directory || !item.bytes || item.bytes > max_len) return -1;
    unsigned got = 0;
    unsigned clusters = 0;
    while (got < item.bytes) {
        if (!asd_valid_clu(fs, item.cluster) || ++clusters > 16u) return -1;
        uint32_t base_lba = asd_clu_lba(fs, item.cluster);
        for (uint32_t s = 0; s < fs->spc && got < item.bytes; s++) {
            if (asd_read_secs(fd, sc->io_buf, base_lba + s, 1, fs->total_sectors)) return -1;
            unsigned rem = item.bytes - got;
            unsigned cp = rem < ASD_SECTOR ? rem : ASD_SECTOR;
            for (unsigned i = 0; i < cp; i++) buf[got + i] = sc->io_buf[i];
            got += cp;
        }
        if (got >= item.bytes) break;
        if (item.no_fat_chain) item.cluster++;
        else if (asd_next_clu(fd, fs, sc, &item.cluster)) return -1;
    }
    return (int)got;
}

/* ---- Stage loose MODS folder (.mod + AUTO.CFG) ---- */
struct asd_mods_ctx {
    int fd;
    const struct asd_fs *fs;
    struct asd_scratch *sc;
    const char *mods_dir;
    const char *auto_cfg_out;
    uint32_t staged;
    int has_auto_cfg;
};

static int asd_stage_mod_cb(const char *name, const struct asd_entry *ent, void *v) {
    struct asd_mods_ctx *mc = (struct asd_mods_ctx *)v;
    if (ent->directory) return 0;
    if (asd_streq_ci(name, "AUTO.CFG") && mc->auto_cfg_out) {
        if (ent->bytes > 0u && ent->bytes <= ASD_MAX_CFG_BYTES) {
            if (asd_extract_file(mc->fd, mc->fs, mc->sc, *ent, mc->auto_cfg_out, ASD_MAX_CFG_BYTES, 0, 0) == 0)
                mc->has_auto_cfg = 1;
        }
        return 0;
    }
    if (!asd_ends_mod(name) || !asd_safe_plain_name(name)) return 0;
    if (mc->staged >= ASD_MAX_MODS) return 0;
    char out_path[160];
    asd_join(out_path, sizeof(out_path), mc->mods_dir, name);
    if (asd_extract_file(mc->fd, mc->fs, mc->sc, *ent, out_path, ASD_MAX_MOD_BYTES, 1, 0) == 0) {
        mc->staged++;
    }
    return 0;
}

/* ---- Legacy MLV2.TAR (+ optional MLV2.SHA) extractor in pure C ---- */
static uint32_t asd_parse_octal(const unsigned char *p, unsigned n) {
    uint32_t v = 0;
    unsigned i = 0;
    while (i < n && (p[i] == ' ' || p[i] == 0)) i++;
    while (i < n && p[i] >= '0' && p[i] <= '7') {
        v = (v << 3) | (uint32_t)(p[i] - '0');
        i++;
    }
    return v;
}

static int asd_parse_sha_file(const unsigned char *raw, int len, char out_hex[65]) {
    if (len < 64) return -1;
    for (unsigned i = 0; i < 64u; i++) {
        unsigned char c = raw[i];
        int ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) return -1;
        out_hex[i] = asd_lower((char)c);
    }
    if (len > 64) {
        unsigned char c = raw[64];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') return -1;
    }
    out_hex[64] = 0;
    return 0;
}

static int asd_stage_tar(int fd, const struct asd_fs *fs, struct asd_scratch *sc,
                         struct asd_entry tar_ent, const struct asd_entry *sha_ent,
                         const char *mods_dir, uint32_t *out_count) {
    if (tar_ent.directory || tar_ent.bytes < 1024u || tar_ent.bytes > ASD_MAX_TAR_BYTES) return ASD_RC_NOMODS;

    if (sha_ent) {
        unsigned char raw_sha[512];
        char want_hex[65], got_hex[65];
        int got = asd_read_small(fd, fs, sc, *sha_ent, raw_sha, sizeof(raw_sha));
        if (got < 64 || asd_parse_sha_file(raw_sha, got, want_hex) != 0) return ASD_RC_BAD_SHA;
        struct asd_sha256 sha;
        asd_sha256_init(&sha);
        if (asd_extract_file(fd, fs, sc, tar_ent, 0, ASD_MAX_TAR_BYTES, 0, &sha) != 0) return ASD_RC_IO_ERR;
        asd_sha256_hex(&sha, got_hex);
        if (!asd_eq(want_hex, got_hex, 64)) return ASD_RC_BAD_SHA;
    }

    /* Stream 512-byte ustar blocks directly from tar_ent and extract plain *.mod files. */
    uint32_t clu = tar_ent.cluster;
    uint32_t rem = tar_ent.bytes;
    uint32_t s_in_clu = 0;
    unsigned clusters = 0;
    uint32_t staged = 0;
    int cur_fd = -1;
    char cur_path[160];
    uint32_t cur_rem = 0;
    int cur_first = 0;
    int cur_bad = 0;

    while (rem >= ASD_SECTOR) {
        if (s_in_clu == 0u) {
            if (!asd_valid_clu(fs, clu) || ++clusters > 2048u) { if (cur_fd >= 0) { asd_close(cur_fd); asd_unlink(cur_path); } return ASD_RC_IO_ERR; }
        }
        uint32_t lba = asd_clu_lba(fs, clu) + s_in_clu;
        if (asd_read_secs(fd, sc->tar_hdr, lba, 1, fs->total_sectors)) {
            if (cur_fd >= 0) { asd_close(cur_fd); asd_unlink(cur_path); }
            return ASD_RC_IO_ERR;
        }
        rem -= ASD_SECTOR;
        s_in_clu++;
        if (s_in_clu >= fs->spc) {
            s_in_clu = 0;
            if (rem) {
                if (tar_ent.no_fat_chain) clu++;
                else if (asd_next_clu(fd, fs, sc, &clu)) {
                    if (cur_fd >= 0) { asd_close(cur_fd); asd_unlink(cur_path); }
                    return ASD_RC_IO_ERR;
                }
            }
        }

        if (cur_rem > 0u) {
            unsigned chunk = cur_rem < ASD_SECTOR ? cur_rem : ASD_SECTOR;
            if (cur_fd >= 0 && !cur_bad) {
                if (cur_first) {
                    cur_first = 0;
                    if (chunk < 16u || !asd_eq(sc->tar_hdr, "SMOD", 4)) cur_bad = 1;
                }
                if (!cur_bad && asd_write_all(cur_fd, sc->tar_hdr, chunk) != 0) cur_bad = 1;
            }
            cur_rem -= chunk;
            if (cur_rem == 0u && cur_fd >= 0) {
                asd_close(cur_fd);
                cur_fd = -1;
                if (cur_bad) asd_unlink(cur_path);
                else staged++;
            }
            continue;
        }

        /* New tar header block */
        int all_zero = 1;
        for (unsigned i = 0; i < ASD_SECTOR; i++) if (sc->tar_hdr[i]) { all_zero = 0; break; }
        if (all_zero) break;

        char name[101];
        for (unsigned i = 0; i < 100u; i++) name[i] = (char)sc->tar_hdr[i];
        name[100] = 0;
        uint32_t fsz = asd_parse_octal(sc->tar_hdr + 124, 12);
        unsigned char tflag = sc->tar_hdr[156];
        cur_rem = fsz;
        cur_fd = -1;
        cur_bad = 0;
        cur_first = 1;
        if ((tflag == 0 || tflag == '0') && fsz >= 68u && fsz <= ASD_MAX_MOD_BYTES &&
            staged < ASD_MAX_MODS && asd_ends_mod(name) && asd_safe_plain_name(name)) {
            asd_join(cur_path, sizeof(cur_path), mods_dir, name);
            cur_fd = asd_open_wtrunc(cur_path);
            if (cur_fd < 0) cur_bad = 1;
        }
    }
    if (cur_fd >= 0) { asd_close(cur_fd); asd_unlink(cur_path); }
    *out_count = staged;
    return staged > 0u ? ASD_RC_OK : ASD_RC_NOMODS;
}

/* ---- Kill-switch check ---- */
static int asd_is_disabled(int fd, const struct asd_fs *fs, struct asd_scratch *sc) {
    struct asd_entry hit;
    if (asd_find(fd, fs, sc, 0, "MODS.OFF", &hit) != 0 ||
        asd_find(fd, fs, sc, 0, "MLV2.OFF", &hit) != 0 ||
        asd_find(fd, fs, sc, 0, "disable_hook", &hit) != 0 ||
        asd_find(fd, fs, sc, 0, "disable.txt", &hit) != 0)
        return 1;
    return 0;
}

/* ---- Stage auxiliary user folders: SD:/LUTS/ (.cube/.lut/.zplook) and SD:/PRESETS/ (.preset/.cfg/.ini/.txt) ---- */
static int asd_ends_ci(const char *s, const char *suf) {
    unsigned sl = 0, fl = 0;
    while (s[sl]) sl++;
    while (suf[fl]) fl++;
    if (sl <= fl) return 0;
    for (unsigned i = 0; i < fl; i++) {
        if (asd_lower(s[sl - fl + i]) != asd_lower(suf[i])) return 0;
    }
    return 1;
}

struct asd_aux_ctx {
    int fd;
    const struct asd_fs *fs;
    struct asd_scratch *sc;
    const char *out_dir;
    uint32_t staged;
    uint32_t max_files;
    uint32_t max_bytes;
    int kind; /* 1 = LUTS, 2 = PRESETS */
};

static int asd_stage_aux_cb(const char *name, const struct asd_entry *ent, void *v) {
    struct asd_aux_ctx *ac = (struct asd_aux_ctx *)v;
    if (ent->directory || !ent->bytes || ent->bytes > ac->max_bytes) return 0;
    if (!asd_safe_plain_name(name) || ac->staged >= ac->max_files) return 0;
    int match = 0;
    if (ac->kind == 1) {
        match = asd_ends_ci(name, ".cube") || asd_ends_ci(name, ".lut") || asd_ends_ci(name, ".zplook");
    } else {
        match = asd_ends_ci(name, ".preset") || asd_ends_ci(name, ".cfg") ||
                asd_ends_ci(name, ".ini") || asd_ends_ci(name, ".txt");
    }
    if (!match) return 0;
    char out_path[160];
    asd_join(out_path, sizeof(out_path), ac->out_dir, name);
    if (asd_extract_file(ac->fd, ac->fs, ac->sc, *ent, out_path, ac->max_bytes, 0, 0) == 0) {
        ac->staged++;
    }
    return 0;
}

static uint32_t asd_stage_aux_folder(int fd, const struct asd_fs *fs, struct asd_scratch *sc,
                                     const struct asd_entry *mods_ent, const char *folder_name,
                                     const char *out_dir, uint32_t max_files, uint32_t max_bytes, int kind) {
    if (!out_dir) return 0u;
    struct asd_entry dir_ent;
    int found = (asd_find(fd, fs, sc, 0, folder_name, &dir_ent) == 1 && dir_ent.directory);
    if (!found && mods_ent && mods_ent->directory) {
        found = (asd_find(fd, fs, sc, mods_ent, folder_name, &dir_ent) == 1 && dir_ent.directory);
    }
    if (!found) return 0u;
    struct asd_aux_ctx ac;
    ac.fd = fd;
    ac.fs = fs;
    ac.sc = sc;
    ac.out_dir = out_dir;
    ac.staged = 0u;
    ac.max_files = max_files;
    ac.max_bytes = max_bytes;
    ac.kind = kind;
    (void)asd_walk_dir(fd, fs, sc, &dir_ent, asd_stage_aux_cb, &ac);
    return ac.staged;
}

/* ---- Stage from a single block device ---- */
static int asd_stage_device_ext(const char *dev_path, uint32_t expected_rdev, int slot_id,
                                const char *mods_dir, const char *auto_cfg_out,
                                const char *luts_dir, const char *presets_dir,
                                struct asd_scratch *sc, struct asd_result *res) {
    int fd = asd_open_ro(dev_path);
    if (fd < 0) return ASD_RC_NOT_READY;
    if (!asd_check_blk_rdev(fd, expected_rdev)) { asd_close(fd); return ASD_RC_NOMODS; }

    struct asd_fs fs;
    if (asd_parse_fs(fd, &fs, sc) != 0) { asd_close(fd); return ASD_RC_NOMODS; }
    if (asd_is_disabled(fd, &fs, sc)) { asd_close(fd); return ASD_RC_DISABLED; }

    /* Mode 1: Loose /MODS/ folder */
    struct asd_entry mods_ent;
    if (asd_find(fd, &fs, sc, 0, "MODS", &mods_ent) == 1 && mods_ent.directory) {
        struct asd_mods_ctx mc;
        mc.fd = fd;
        mc.fs = &fs;
        mc.sc = sc;
        mc.mods_dir = mods_dir;
        mc.auto_cfg_out = auto_cfg_out;
        mc.staged = 0;
        mc.has_auto_cfg = 0;
        if (asd_walk_dir(fd, &fs, sc, &mods_ent, asd_stage_mod_cb, &mc) >= 0 && mc.staged > 0u) {
            if (!mc.has_auto_cfg && auto_cfg_out) {
                struct asd_entry root_cfg;
                if (asd_find(fd, &fs, sc, 0, "AUTO.CFG", &root_cfg) == 1 && !root_cfg.directory &&
                    root_cfg.bytes > 0u && root_cfg.bytes <= ASD_MAX_CFG_BYTES) {
                    if (asd_extract_file(fd, &fs, sc, root_cfg, auto_cfg_out, ASD_MAX_CFG_BYTES, 0, 0) == 0)
                        mc.has_auto_cfg = 1;
                }
            }
            res->luts_staged = asd_stage_aux_folder(fd, &fs, sc, &mods_ent, "LUTS", luts_dir,
                                                    ASD_MAX_LUTS, ASD_MAX_LUT_BYTES, 1);
            res->presets_staged = asd_stage_aux_folder(fd, &fs, sc, &mods_ent, "PRESETS", presets_dir,
                                                       ASD_MAX_PRESETS, ASD_MAX_PRESET_BYTES, 2);
            asd_close(fd);
            res->slot_id = slot_id;
            res->mode = 1;
            res->mods_staged = mc.staged;
            res->has_auto_cfg = mc.has_auto_cfg;
            return ASD_RC_OK;
        }
    }

    /* Mode 2: Legacy MLV2.TAR (+ optional MLV2.SHA) + optional root AUTO.CFG */
    struct asd_entry tar_ent, sha_ent;
    if (asd_find(fd, &fs, sc, 0, "MLV2.TAR", &tar_ent) == 1 && !tar_ent.directory) {
        int has_sha = (asd_find(fd, &fs, sc, 0, "MLV2.SHA", &sha_ent) == 1);
        uint32_t staged = 0;
        int trc = asd_stage_tar(fd, &fs, sc, tar_ent, has_sha ? &sha_ent : 0, mods_dir, &staged);
        if (trc == ASD_RC_OK) {
            int has_cfg = 0;
            struct asd_entry root_cfg;
            if (auto_cfg_out && asd_find(fd, &fs, sc, 0, "AUTO.CFG", &root_cfg) == 1 &&
                !root_cfg.directory && root_cfg.bytes > 0u && root_cfg.bytes <= ASD_MAX_CFG_BYTES) {
                if (asd_extract_file(fd, &fs, sc, root_cfg, auto_cfg_out, ASD_MAX_CFG_BYTES, 0, 0) == 0)
                    has_cfg = 1;
            }
            res->luts_staged = asd_stage_aux_folder(fd, &fs, sc, 0, "LUTS", luts_dir,
                                                    ASD_MAX_LUTS, ASD_MAX_LUT_BYTES, 1);
            res->presets_staged = asd_stage_aux_folder(fd, &fs, sc, 0, "PRESETS", presets_dir,
                                                       ASD_MAX_PRESETS, ASD_MAX_PRESET_BYTES, 2);
            asd_close(fd);
            res->slot_id = slot_id;
            res->mode = 2;
            res->mods_staged = staged;
            res->has_auto_cfg = has_cfg;
            return ASD_RC_OK;
        }
        asd_close(fd);
        return trc;
    }

    asd_close(fd);
    return ASD_RC_NOMODS;
}

__attribute__((unused)) static int asd_stage_device(const char *dev_path, uint32_t expected_rdev, int slot_id,
                            const char *mods_dir, const char *auto_cfg_out,
                            struct asd_scratch *sc, struct asd_result *res) {
    return asd_stage_device_ext(dev_path, expected_rdev, slot_id, mods_dir, auto_cfg_out, 0, 0, sc, res);
}

/* ---- Presence check on the active slot (for optional hot-eject check / host tests) ---- */
static inline int asd_check_present(const char *dev_path, uint32_t expected_rdev, int active_mode, struct asd_scratch *sc) {
    int fd = asd_open_ro(dev_path);
    if (fd < 0) return 0;
    if (!asd_check_blk_rdev(fd, expected_rdev)) { asd_close(fd); return 0; }
    struct asd_fs fs;
    int ok = 0;
    if (asd_parse_fs(fd, &fs, sc) == 0 && !asd_is_disabled(fd, &fs, sc)) {
        struct asd_entry hit;
        if (active_mode == 1) {
            ok = (asd_find(fd, &fs, sc, 0, "MODS", &hit) == 1 && hit.directory);
        } else {
            ok = (asd_find(fd, &fs, sc, 0, "MLV2.TAR", &hit) == 1 && !hit.directory);
        }
    }
    asd_close(fd);
    return ok;
}

/* ---- Dual-slot probe: Slot 1 (/dev/mmcb1, 250:31) first, then Slot 2 (/dev/mmca1, 250:11) ---- */
static int asd_stage_dual_slot_ext(const char *slot1_dev, const char *slot2_dev,
                                   const char *mods_dir, const char *auto_cfg_out,
                                   const char *luts_dir, const char *presets_dir,
                                   struct asd_scratch *sc, struct asd_result *res) {
    asd_zero(res, sizeof(*res));
    int r1 = asd_stage_device_ext(slot1_dev, 0xfa1fu /* 250:31 Slot 1 */, 1,
                                  mods_dir, auto_cfg_out, luts_dir, presets_dir, sc, res);
    if (r1 == ASD_RC_OK || r1 == ASD_RC_DISABLED || r1 == ASD_RC_BAD_SHA) return r1;
    int r2 = asd_stage_device_ext(slot2_dev, 0xfa0bu /* 250:11 Slot 2 */, 2,
                                  mods_dir, auto_cfg_out, luts_dir, presets_dir, sc, res);
    if (r2 == ASD_RC_OK || r2 == ASD_RC_DISABLED || r2 == ASD_RC_BAD_SHA) return r2;
    /* If either slot returned NOT_READY (ENXIO), keep polling */
    if (r1 == ASD_RC_NOT_READY || r2 == ASD_RC_NOT_READY) return ASD_RC_NOT_READY;
    return ASD_RC_NOMODS;
}

__attribute__((unused)) static int asd_stage_dual_slot(const char *slot1_dev, const char *slot2_dev,
                               const char *mods_dir, const char *auto_cfg_out,
                               struct asd_scratch *sc, struct asd_result *res) {
    return asd_stage_dual_slot_ext(slot1_dev, slot2_dev, mods_dir, auto_cfg_out, 0, 0, sc, res);
}

#endif /* ASTRA_SD_H */
