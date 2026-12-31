/* fs3d_sd_lut.h: Freestanding, zero-float SD card 3D/1D LUT (.cube, .lut, .zplook)
 * loader & Sony A7 III 4-channel hardware converter for FilmSims3D.mod.
 *
 * Scans /tmp_bt/luts (staged at boot from SD:/LUTS or SD:/MODS/LUTS by AstraLoader v2,
 * supporting both Slot 1 & Slot 2, FAT32 & exFAT). Also supports compiling on host with
 * -DFS3D_HOST_TEST=1 for automated unit verification.
 *
 * Zero VFP/NEON instructions, zero libc dependencies, zero __aeabi_idiv calls.
 */
#ifndef FS3D_SD_LUT_H
#define FS3D_SD_LUT_H

#include <stdint.h>
#include "zvp_color_shm.h"

#define FS3D_MAX_SD_LUTS       16u
#define FS3D_SD_DIR            "/tmp_bt/luts"
#define FS3D_SD_MAX_CUBE_SIZE  65u
#define FS3D_SD_MAX_1D_SIZE    4096u
#define FS3D_SD_MAX_FILE_BYTES (2u * 1024u * 1024u)

typedef struct fs3d_sd_entry {
    char     name[32];
    uint32_t ch_mask;
    uint32_t flags;
    int16_t  photo_mat3x3[9];
    int16_t  live_mat3x3[9];
    int16_t  photo_coef8[8];
    int16_t  live_coef8[8];
    uint8_t  lut_blend_y;
    uint8_t  lut_blend_c;
    uint8_t  lut_mode_flag;
    uint8_t  pad0;
    uint32_t lut3d_hw[405];
    uint16_t ec_y0[96];
    uint16_t ec_y1[96];
    uint8_t  ec_exps0[9];
    uint8_t  ec_exps1[9];
    uint8_t  pad1[2];
} fs3d_sd_entry_t;

#define FS3D_SD_ALLOC_BYTES ((uint32_t)(((sizeof(fs3d_sd_entry_t) * FS3D_MAX_SD_LUTS) + 4095u) & ~4095u))

/* ---------------- Platform OS primitives (freestanding ARM vs host test) ---------------- */
#ifdef FS3D_HOST_TEST
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>

static int fs3d_os_open_ro(const char *path) { return open(path, O_RDONLY); }
static long fs3d_os_read(int fd, void *buf, uint32_t n) { return (long)read(fd, buf, n); }
static void fs3d_os_close(int fd) { close(fd); }
static void *fs3d_os_alloc(uint32_t bytes) { return calloc(1u, bytes); }
static void fs3d_os_free(void *p, uint32_t bytes) { (void)bytes; free(p); }
#else
struct fs3d_dirent64 {
    uint64_t d_ino;
    int64_t  d_off;
    uint16_t d_reclen;
    uint8_t  d_type;
    char     d_name[];
};

static long fs3d_sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static long fs3d_sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}

static int fs3d_os_open_ro(const char *path) { return (int)fs3d_sc3(5, (long)path, 0, 0); }
static long fs3d_os_read(int fd, void *buf, uint32_t n) { return fs3d_sc3(3, fd, (long)buf, (long)n); }
static void fs3d_os_close(int fd) { fs3d_sc3(6, fd, 0, 0); }

static void *fs3d_os_alloc(uint32_t bytes) {
    uint32_t aligned = (bytes + 4095u) & ~4095u;
    if (!aligned) aligned = 4096u;
    /* mmap2(NULL, aligned, PROT_READ|PROT_WRITE=3, MAP_PRIVATE|MAP_ANON=0x22, -1, 0) */
    long m = fs3d_sc6(192, 0, (long)aligned, 3, 0x22, -1, 0);
    if (m < 0 && m > -4096) return (void *)0;
    return (void *)(uintptr_t)m;
}

static void fs3d_os_free(void *p, uint32_t bytes) {
    if (!p) return;
    uint32_t aligned = (bytes + 4095u) & ~4095u;
    if (!aligned) aligned = 4096u;
    fs3d_sc3(91, (long)(uintptr_t)p, (long)aligned, 0);
}
#endif

/* ---------------- Pure integer helpers (zero __aeabi_idiv / libc) ---------------- */

static uint32_t fs3d_udiv32(uint32_t num, uint32_t den) {
    if (den == 0u) return 0u;
    uint32_t q = 0u, rem = 0u;
    for (int i = 31; i >= 0; i--) {
        rem = (rem << 1) | ((num >> i) & 1u);
        if (rem >= den) {
            rem -= den;
            q |= (1u << i);
        }
    }
    return q;
}

static int32_t fs3d_sdiv32(int32_t num, int32_t den) {
    if (den == 0) return 0;
    int neg = 0;
    uint32_t un, ud;
    if (num < 0) { neg ^= 1; un = (uint32_t)(-(num + 1)) + 1u; } else un = (uint32_t)num;
    if (den < 0) { neg ^= 1; ud = (uint32_t)(-(den + 1)) + 1u; } else ud = (uint32_t)den;
    uint32_t q = fs3d_udiv32(un, ud);
    return neg ? -(int32_t)q : (int32_t)q;
}

static int32_t fs3d_clamp(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static uint32_t fs3d_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int16_t fs3d_rd16s(const uint8_t *p) {
    return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static char fs3d_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int fs3d_ends_ci(const char *s, const char *suf) {
    uint32_t sl = 0u, fl = 0u;
    while (s[sl]) sl++;
    while (suf[fl]) fl++;
    if (sl < fl) return 0;
    for (uint32_t i = 0u; i < fl; i++) {
        if (fs3d_lower(s[sl - fl + i]) != fs3d_lower(suf[i])) return 0;
    }
    return 1;
}

static int fs3d_starts_ci(const char *s, const char *pre) {
    uint32_t i = 0u;
    while (pre[i]) {
        if (fs3d_lower(s[i]) != fs3d_lower(pre[i])) return 0;
        i++;
    }
    return 1;
}

static int fs3d_strcmp_ci(const char *a, const char *b) {
    while (*a && *b) {
        char ca = fs3d_lower(*a), cb = fs3d_lower(*b);
        if (ca != cb) return (int)(unsigned char)ca - (int)(unsigned char)cb;
        a++; b++;
    }
    return (int)(unsigned char)fs3d_lower(*a) - (int)(unsigned char)fs3d_lower(*b);
}

static void fs3d_copy_name(char *dst, uint32_t cap, const char *src, int strip_ext) {
    if (!cap) return;
    uint32_t len = 0u;
    while (src[len]) len++;
    if (strip_ext) {
        for (uint32_t i = len; i > 0u; i--) {
            if (src[i - 1u] == '.') { len = i - 1u; break; }
            if (src[i - 1u] == '/') break;
        }
    }
    uint32_t o = 0u;
    for (uint32_t i = 0u; i < len && o + 1u < cap; i++) {
        char c = src[i];
        if (c == '_' || c == '-') c = ' ';
        if (c >= 32 && c <= 126) dst[o++] = c;
    }
    while (o > 0u && dst[o - 1u] == ' ') o--;
    if (o == 0u) {
        dst[0] = 'L'; dst[1] = 'U'; dst[2] = 'T'; o = 3u;
    }
    dst[o] = '\0';
}

/* ---------------- Streaming text line reader ---------------- */

struct fs3d_reader {
    int      fd;
    uint32_t pos;
    uint32_t len;
    uint32_t total;
    int      eof;
    char     buf[4096];
};

static void fs3d_reader_init(struct fs3d_reader *r, int fd) {
    r->fd = fd;
    r->pos = 0u;
    r->len = 0u;
    r->total = 0u;
    r->eof = 0;
}

static int fs3d_reader_getc(struct fs3d_reader *r) {
    if (r->pos >= r->len) {
        if (r->eof || r->total >= FS3D_SD_MAX_FILE_BYTES) {
            r->eof = 1;
            return -1;
        }
        long n = fs3d_os_read(r->fd, r->buf, (uint32_t)sizeof(r->buf));
        if (n <= 0) {
            r->eof = 1;
            return -1;
        }
        r->pos = 0u;
        r->len = (uint32_t)n;
        r->total += (uint32_t)n;
    }
    return (unsigned char)r->buf[r->pos++];
}

static int fs3d_reader_getline(struct fs3d_reader *r, char *out, uint32_t cap) {
    uint32_t n = 0u;
    int got = 0;
    for (;;) {
        int c = fs3d_reader_getc(r);
        if (c < 0) break;
        got = 1;
        if (c == '\n') break;
        if (c == '\r') continue;
        if (n + 1u < cap) out[n++] = (char)c;
    }
    out[n] = '\0';
    return got;
}

/* Parse decimal float (including optional e/E exponent) directly into signed Q12 (4096 = 1.0). */
static int fs3d_parse_q12(const char **pp, int32_t *out) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) return 0;

    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') { p++; }

    uint32_t ipart = 0u;
    uint32_t fpart = 0u;
    uint32_t fscale = 1u;
    int digits = 0;

    while (*p >= '0' && *p <= '9') {
        if (ipart < 100000u) ipart = ipart * 10u + (uint32_t)(*p - '0');
        digits = 1;
        p++;
    }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') {
            if (fscale < 1000000u) {
                fpart = fpart * 10u + (uint32_t)(*p - '0');
                fscale *= 10u;
            }
            digits = 1;
            p++;
        }
    }
    if (!digits) return 0;

    int exp10 = 0;
    if (*p == 'e' || *p == 'E') {
        p++;
        int eneg = 0;
        if (*p == '-') { eneg = 1; p++; }
        else if (*p == '+') { p++; }
        int edig = 0;
        while (*p >= '0' && *p <= '9') {
            if (exp10 < 100) exp10 = exp10 * 10 + (*p - '0');
            edig = 1;
            p++;
        }
        if (!edig) return 0;
        if (eneg) exp10 = -exp10;
    }

    /* Value in Q12 before exponent: ipart * 4096 + round(fpart * 4096 / fscale) */
    uint32_t val = ipart * 4096u + fs3d_udiv32(fpart * 4096u + (fscale >> 1), fscale);
    while (exp10 > 0) {
        if (val > 200000000u) { val = 200000000u; break; }
        val *= 10u;
        exp10--;
    }
    while (exp10 < 0 && val > 0u) {
        val = fs3d_udiv32(val + 5u, 10u);
        exp10++;
    }

    int32_t sv = (val > 200000000u) ? 200000000 : (int32_t)val;
    *out = neg ? -sv : sv;
    *pp = p;
    return 1;
}

static int fs3d_parse_u32(const char *p, uint32_t *out) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p < '0' || *p > '9') return 0;
    uint32_t v = 0u;
    while (*p >= '0' && *p <= '9') {
        if (v > 1000000u) return 0;
        v = v * 10u + (uint32_t)(*p - '0');
        p++;
    }
    *out = v;
    return 1;
}

/* ---------------- Trilinear 3D / Linear 1D LUT Sampling (Q12) ---------------- */

static void fs3d_sample_3d(const uint16_t *grid, uint32_t n,
                           int32_t r12, int32_t g12, int32_t b12,
                           int32_t out[3]) {
    r12 = fs3d_clamp(r12, 0, 4096);
    g12 = fs3d_clamp(g12, 0, 4096);
    b12 = fs3d_clamp(b12, 0, 4096);

    uint32_t nm1 = n - 1u;
    uint32_t rx = (uint32_t)r12 * nm1;
    uint32_t gx = (uint32_t)g12 * nm1;
    uint32_t bx = (uint32_t)b12 * nm1;

    uint32_t r0 = rx >> 12, rf = rx & 4095u;
    uint32_t g0 = gx >> 12, gf = gx & 4095u;
    uint32_t b0 = bx >> 12, bf = bx & 4095u;
    uint32_t r1 = (r0 + 1u < n) ? r0 + 1u : nm1;
    uint32_t g1 = (g0 + 1u < n) ? g0 + 1u : nm1;
    uint32_t b1 = (b0 + 1u < n) ? b0 + 1u : nm1;

    const uint16_t *p000 = grid + ((b0 * n + g0) * n + r0) * 3u;
    const uint16_t *p100 = grid + ((b0 * n + g0) * n + r1) * 3u;
    const uint16_t *p010 = grid + ((b0 * n + g1) * n + r0) * 3u;
    const uint16_t *p110 = grid + ((b0 * n + g1) * n + r1) * 3u;
    const uint16_t *p001 = grid + ((b1 * n + g0) * n + r0) * 3u;
    const uint16_t *p101 = grid + ((b1 * n + g0) * n + r1) * 3u;
    const uint16_t *p011 = grid + ((b1 * n + g1) * n + r0) * 3u;
    const uint16_t *p111 = grid + ((b1 * n + g1) * n + r1) * 3u;

    for (uint32_t ch = 0u; ch < 3u; ch++) {
        int32_t c00 = (int32_t)p000[ch] + ((((int32_t)p100[ch] - (int32_t)p000[ch]) * (int32_t)rf + 2048) >> 12);
        int32_t c10 = (int32_t)p010[ch] + ((((int32_t)p110[ch] - (int32_t)p010[ch]) * (int32_t)rf + 2048) >> 12);
        int32_t c01 = (int32_t)p001[ch] + ((((int32_t)p101[ch] - (int32_t)p001[ch]) * (int32_t)rf + 2048) >> 12);
        int32_t c11 = (int32_t)p011[ch] + ((((int32_t)p111[ch] - (int32_t)p011[ch]) * (int32_t)rf + 2048) >> 12);
        int32_t c0  = c00 + (((c10 - c00) * (int32_t)gf + 2048) >> 12);
        int32_t c1  = c01 + (((c11 - c01) * (int32_t)gf + 2048) >> 12);
        out[ch] = fs3d_clamp(c0 + (((c1 - c0) * (int32_t)bf + 2048) >> 12), 0, 4096);
    }
}

static void fs3d_sample_1d(const uint16_t *tbl, uint32_t n,
                           int32_t r12, int32_t g12, int32_t b12,
                           int32_t out[3]) {
    int32_t in[3] = {
        fs3d_clamp(r12, 0, 4096),
        fs3d_clamp(g12, 0, 4096),
        fs3d_clamp(b12, 0, 4096)
    };
    uint32_t nm1 = n - 1u;
    for (uint32_t ch = 0u; ch < 3u; ch++) {
        uint32_t x = (uint32_t)in[ch] * nm1;
        uint32_t i0 = x >> 12, f = x & 4095u;
        uint32_t i1 = (i0 + 1u < n) ? i0 + 1u : nm1;
        int32_t v0 = (int32_t)tbl[i0 * 3u + ch];
        int32_t v1 = (int32_t)tbl[i1 * 3u + ch];
        out[ch] = fs3d_clamp(v0 + (((v1 - v0) * (int32_t)f + 2048) >> 12), 0, 4096);
    }
}

static int32_t fs3d_eval_tone17(const int32_t neut_y[17], int32_t u12) {
    u12 = fs3d_clamp(u12, 0, 4096);
    uint32_t idx = (uint32_t)u12 >> 8;
    uint32_t frac = (uint32_t)u12 & 255u;
    if (idx >= 16u) return neut_y[16];
    return neut_y[idx] + (((neut_y[idx + 1u] - neut_y[idx]) * (int32_t)frac + 128) >> 8);
}

/* Convert parsed 3D or 1D Q12 LUT table into Sony A7 III 4-channel hardware entry. */
static void fs3d_convert_lut_to_entry(fs3d_sd_entry_t *out,
                                      const char *display_name,
                                      const uint16_t *grid,
                                      uint32_t lut_size,
                                      int is_3d,
                                      const uint8_t *base_zplook_entry) {
    uint8_t *op = (uint8_t *)out;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(*out); i++) op[i] = 0u;

    fs3d_copy_name(out->name, sizeof(out->name), display_name, 0);

    /* Base EC gamma (M2_ST from built-in ZPLOOK01 blob) */
    uint16_t base_y0[96], base_y1[96];
    if (base_zplook_entry) {
        for (uint32_t i = 0u; i < 96u; i++) {
            uint32_t y0 = fs3d_rd32(base_zplook_entry + 1812u + i * 4u);
            uint32_t y1 = fs3d_rd32(base_zplook_entry + 2196u + i * 4u);
            base_y0[i] = (uint16_t)(y0 > 65500u ? 65500u : y0);
            base_y1[i] = (uint16_t)(y1 > 65500u ? 65500u : y1);
        }
        for (uint32_t i = 0u; i < 9u; i++) {
            out->ec_exps0[i] = base_zplook_entry[2580u + i];
            out->ec_exps1[i] = base_zplook_entry[2589u + i];
        }
    } else {
        static const uint8_t def_exps[9] = { 2u, 2u, 3u, 4u, 4u, 4u, 4u, 3u, 3u };
        for (uint32_t i = 0u; i < 96u; i++) {
            uint32_t y = (i >= 88u) ? 65500u : fs3d_udiv32(i * 65500u, 88u);
            base_y0[i] = (uint16_t)y;
            base_y1[i] = (uint16_t)y;
        }
        for (uint32_t i = 0u; i < 9u; i++) {
            out->ec_exps0[i] = def_exps[i];
            out->ec_exps1[i] = def_exps[i];
        }
    }

    /* Stage 1: 96-knot neutral tone curve (ZVP_COLOR_CH_GAMMA96) */
    int32_t neut_y[17];
    for (uint32_t i = 0u; i < 17u; i++) {
        int32_t u = (int32_t)(i << 8);
        int32_t rgb[3];
        if (is_3d) fs3d_sample_3d(grid, lut_size, u, u, u, rgb);
        else       fs3d_sample_1d(grid, lut_size, u, u, u, rgb);
        neut_y[i] = fs3d_clamp((871 * rgb[0] + 2929 * rgb[1] + 296 * rgb[2] + 2048) >> 12, 0, 4096);
    }

    for (uint32_t k = 0u; k < 96u; k++) {
        int32_t u0 = (int32_t)fs3d_udiv32((uint32_t)base_y0[k] * 4096u + 32750u, 65500u);
        int32_t u1 = (int32_t)fs3d_udiv32((uint32_t)base_y1[k] * 4096u + 32750u, 65500u);
        int32_t rgb0[3], rgb1[3];
        if (is_3d) {
            fs3d_sample_3d(grid, lut_size, u0, u0, u0, rgb0);
            fs3d_sample_3d(grid, lut_size, u1, u1, u1, rgb1);
        } else {
            fs3d_sample_1d(grid, lut_size, u0, u0, u0, rgb0);
            fs3d_sample_1d(grid, lut_size, u1, u1, u1, rgb1);
        }
        int32_t yl0 = fs3d_clamp((871 * rgb0[0] + 2929 * rgb0[1] + 296 * rgb0[2] + 2048) >> 12, 0, 4096);
        int32_t yl1 = fs3d_clamp((871 * rgb1[0] + 2929 * rgb1[1] + 296 * rgb1[2] + 2048) >> 12, 0, 4096);
        uint32_t y0 = ((uint32_t)yl0 * 65500u + 2048u) >> 12;
        uint32_t y1 = ((uint32_t)yl1 * 65500u + 2048u) >> 12;
        if (y0 > 65500u) y0 = 65500u;
        if (y1 > 65500u) y1 = 65500u;
        if (k > 0u && y0 < out->ec_y0[k - 1u]) y0 = out->ec_y0[k - 1u];
        if (k > 0u && y1 < out->ec_y1[k - 1u]) y1 = out->ec_y1[k - 1u];
        out->ec_y0[k] = (uint16_t)y0;
        out->ec_y1[k] = (uint16_t)y1;
    }

    /* Stage 2: 3x3 chromatic color matrix (Q10, 1024 = 1.0) normalized by mid-gray tone slope */
    int32_t mat[9];
    {
        const int32_t mid = 2048;
        const int32_t d = 1280;
        int32_t s_neut = fs3d_eval_tone17(neut_y, mid + d) - fs3d_eval_tone17(neut_y, mid - d);
        if (s_neut < 640) s_neut = 640;

        int32_t p_hi[3], p_lo[3];
        for (uint32_t col = 0u; col < 3u; col++) {
            int32_t hi[3] = { mid, mid, mid };
            int32_t lo[3] = { mid, mid, mid };
            hi[col] = mid + d;
            lo[col] = mid - d;
            if (is_3d) {
                fs3d_sample_3d(grid, lut_size, hi[0], hi[1], hi[2], p_hi);
                fs3d_sample_3d(grid, lut_size, lo[0], lo[1], lo[2], p_lo);
            } else {
                fs3d_sample_1d(grid, lut_size, hi[0], hi[1], hi[2], p_hi);
                fs3d_sample_1d(grid, lut_size, lo[0], lo[1], lo[2], p_lo);
            }
            for (uint32_t row = 0u; row < 3u; row++) {
                int32_t diff = p_hi[row] - p_lo[row];
                int32_t q10 = fs3d_sdiv32(diff * 1024 + (diff >= 0 ? (s_neut >> 1) : -(s_neut >> 1)), s_neut);
                mat[row * 3u + col] = fs3d_clamp(q10, -2048, 2048);
            }
        }
        /* Normalize each row sum to 1024 (white-preserving chromatic matrix, matching Sony ZPLOOK01)
         * so neutral-axis tints and luma-dependent split-tones stay cleanly in lut3d_hw[405]. */
        for (uint32_t row = 0u; row < 3u; row++) {
            int32_t rsum = mat[row * 3u + 0u] + mat[row * 3u + 1u] + mat[row * 3u + 2u];
            if (rsum >= 256) {
                for (uint32_t col = 0u; col < 3u; col++) {
                    int32_t v = mat[row * 3u + col];
                    int32_t nv = fs3d_sdiv32(v * 1024 + (v >= 0 ? (rsum >> 1) : -(rsum >> 1)), rsum);
                    mat[row * 3u + col] = fs3d_clamp(nv, -2048, 2048);
                }
            }
            for (uint32_t col = 0u; col < 3u; col++) {
                out->photo_mat3x3[row * 3u + col] = (int16_t)mat[row * 3u + col];
                out->live_mat3x3[row * 3u + col]  = (int16_t)mat[row * 3u + col];
            }
        }
    }

    /* Stage 3: 5x9x9 Y-Cb-Cr 8-bank interleaved residual hardware 3D LUT (lut3d_hw[405])
     * Verified against built-in ZPLOOK01 looks:
     *   bank = ((iy & 1) << 2) | ((ic1 & 1) << 1) | (ic0 & 1)
     *   ic0 = Cr axis (0..8 -> -0.5..+0.5), ic1 = Cb axis (0..8 -> -0.5..+0.5), iy = Y (0..4 -> 0..1)
     *   bits 0..6 = dCr (s7), bits 8..14 = dCb (s7), bits 16..22 = dY (s7), 1 LSB = 1/256.
     */
    uint32_t bank_pos[8] = { 0u, 75u, 135u, 195u, 243u, 293u, 333u, 373u };
    for (uint32_t iy = 0u; iy < 5u; iy++) {
        int32_t Y_in = (int32_t)(iy * 1024u);
        for (uint32_t ic1 = 0u; ic1 < 9u; ic1++) {
            int32_t Cb_in = ((int32_t)ic1 - 4) * 512;
            for (uint32_t ic0 = 0u; ic0 < 9u; ic0++) {
                int32_t Cr_in = ((int32_t)ic0 - 4) * 512;

                /* BT.709 YCbCr -> RGB (Q12) */
                int32_t R = fs3d_clamp(Y_in + ((6450 * Cr_in + 2048) >> 12), 0, 4096);
                int32_t G = fs3d_clamp(Y_in - ((767 * Cb_in + 1917 * Cr_in + 2048) >> 12), 0, 4096);
                int32_t B = fs3d_clamp(Y_in + ((7601 * Cb_in + 2048) >> 12), 0, 4096);

                /* Target RGB from .cube/.lut */
                int32_t tgt[3];
                if (is_3d) fs3d_sample_3d(grid, lut_size, R, G, B, tgt);
                else       fs3d_sample_1d(grid, lut_size, R, G, B, tgt);

                /* Predicted RGB from Stage 2 (matrix) + Stage 1 (tone curve) */
                int32_t pred[3];
                for (uint32_t row = 0u; row < 3u; row++) {
                    int32_t m = (mat[row * 3u + 0u] * R +
                                 mat[row * 3u + 1u] * G +
                                 mat[row * 3u + 2u] * B + 512) >> 10;
                    pred[row] = fs3d_eval_tone17(neut_y, m);
                }

                /* Convert target & predicted RGB -> BT.709 YCbCr (Q12) */
                int32_t Y_t  = (871 * tgt[0] + 2929 * tgt[1] + 296 * tgt[2] + 2048) >> 12;
                int32_t Cb_t = (-470 * tgt[0] - 1578 * tgt[1] + 2048 * tgt[2]) >> 12;
                int32_t Cr_t = (2048 * tgt[0] - 1860 * tgt[1] - 188 * tgt[2]) >> 12;

                int32_t Y_p  = (871 * pred[0] + 2929 * pred[1] + 296 * pred[2] + 2048) >> 12;
                int32_t Cb_p = (-470 * pred[0] - 1578 * pred[1] + 2048 * pred[2]) >> 12;
                int32_t Cr_p = (2048 * pred[0] - 1860 * pred[1] - 188 * pred[2]) >> 12;

                int32_t dCr = Cr_t - Cr_p;
                int32_t dCb = Cb_t - Cb_p;
                int32_t dY  = Y_t  - Y_p;

                dCr = fs3d_clamp((dCr + (dCr >= 0 ? 8 : -8)) >> 4, -63, 63);
                dCb = fs3d_clamp((dCb + (dCb >= 0 ? 8 : -8)) >> 4, -63, 63);
                dY  = fs3d_clamp((dY  + (dY  >= 0 ? 8 : -8)) >> 4, -63, 63);

                uint32_t w = ((uint32_t)(dCr & 0x7f)) |
                             (((uint32_t)(dCb & 0x7f)) << 8) |
                             (((uint32_t)(dY  & 0x7f)) << 16);

                uint32_t bank = ((iy & 1u) << 2) | ((ic1 & 1u) << 1) | (ic0 & 1u);
                uint32_t dst_idx = bank_pos[bank]++;
                if (dst_idx < 405u) out->lut3d_hw[dst_idx] = w;
            }
        }
    }

    out->ch_mask       = ZVP_COLOR_CH_MATRIX | ZVP_COLOR_CH_GAMMA96 | ZVP_COLOR_CH_LUT3D;
    out->flags         = ZVP_COLOR_FLAG_MATRIX_MUL | ZVP_COLOR_FLAG_FORCE_LUT_WRITE;
    out->lut_blend_y   = 32u;
    out->lut_blend_c   = 32u;
    out->lut_mode_flag = 1u;
}

/* ---------------- Parsers: .zplook and .cube / .lut ---------------- */

static uint32_t fs3d_load_zplook_file(const char *path,
                                      fs3d_sd_entry_t *out_arr,
                                      uint32_t cur_cnt,
                                      uint32_t max_cnt) {
    int fd = fs3d_os_open_ro(path);
    if (fd < 0) return 0u;

    uint8_t hdr[24];
    long r = fs3d_os_read(fd, hdr, 24u);
    if (r != 24) { fs3d_os_close(fd); return 0u; }
    if (hdr[0] != 'Z' || hdr[1] != 'P' || hdr[2] != 'L' || hdr[3] != 'O' ||
        hdr[4] != 'O' || hdr[5] != 'K' || hdr[6] != '0' || hdr[7] != '1') {
        fs3d_os_close(fd);
        return 0u;
    }
    uint32_t count = fs3d_rd32(hdr + 12u);
    uint32_t esize = fs3d_rd32(hdr + 16u);
    if (count == 0u || count > 64u || esize != 2604u) {
        fs3d_os_close(fd);
        return 0u;
    }

    uint8_t *raw = (uint8_t *)fs3d_os_alloc(4096u);
    if (!raw) { fs3d_os_close(fd); return 0u; }

    uint32_t added = 0u;
    for (uint32_t i = 0u; i < count && (cur_cnt + added) < max_cnt; i++) {
        uint32_t got = 0u;
        while (got < 2604u) {
            long n = fs3d_os_read(fd, raw + got, 2604u - got);
            if (n <= 0) break;
            got += (uint32_t)n;
        }
        if (got != 2604u) break;

        fs3d_sd_entry_t *dst = &out_arr[cur_cnt + added];
        uint8_t *dp = (uint8_t *)dst;
        for (uint32_t z = 0u; z < (uint32_t)sizeof(*dst); z++) dp[z] = 0u;

        char nm[32];
        for (uint32_t j = 0u; j < 31u; j++) nm[j] = (char)raw[32u + j];
        nm[31] = '\0';
        fs3d_copy_name(dst->name, sizeof(dst->name), nm, 0);

        dst->ch_mask = fs3d_rd32(raw + 112u);
        dst->flags   = (fs3d_rd32(raw + 116u) & ~ZVP_COLOR_FLAG_DYN_CHROMA) | ZVP_COLOR_FLAG_FORCE_LUT_WRITE;
        for (uint32_t j = 0u; j < 9u; j++) {
            dst->photo_mat3x3[j] = fs3d_rd16s(raw + 120u + j * 2u);
            dst->live_mat3x3[j]  = fs3d_rd16s(raw + 138u + j * 2u);
        }
        for (uint32_t j = 0u; j < 8u; j++) {
            dst->photo_coef8[j] = fs3d_rd16s(raw + 156u + j * 2u);
            dst->live_coef8[j]  = fs3d_rd16s(raw + 172u + j * 2u);
        }
        dst->lut_blend_y   = raw[188];
        dst->lut_blend_c   = raw[189];
        dst->lut_mode_flag = raw[190];
        for (uint32_t j = 0u; j < 405u; j++) dst->lut3d_hw[j] = fs3d_rd32(raw + 192u + j * 4u);
        for (uint32_t j = 0u; j < 96u; j++) {
            uint32_t y0 = fs3d_rd32(raw + 1812u + j * 4u);
            uint32_t y1 = fs3d_rd32(raw + 2196u + j * 4u);
            dst->ec_y0[j] = (uint16_t)(y0 > 65535u ? 65535u : y0);
            dst->ec_y1[j] = (uint16_t)(y1 > 65535u ? 65535u : y1);
        }
        for (uint32_t j = 0u; j < 9u; j++) {
            dst->ec_exps0[j] = raw[2580u + j];
            dst->ec_exps1[j] = raw[2589u + j];
        }
        added++;
    }

    fs3d_os_free(raw, 4096u);
    fs3d_os_close(fd);
    return added;
}

static int fs3d_load_cube_file(const char *path,
                               const char *filename,
                               fs3d_sd_entry_t *out,
                               const uint8_t *base_zplook_entry) {
    int fd = fs3d_os_open_ro(path);
    if (fd < 0) return 0;

    struct fs3d_reader *rd = (struct fs3d_reader *)fs3d_os_alloc((uint32_t)sizeof(*rd));
    if (!rd) { fs3d_os_close(fd); return 0; }
    fs3d_reader_init(rd, fd);

    char title[32];
    fs3d_copy_name(title, sizeof(title), filename, 1);

    uint32_t size_3d = 0u, size_1d = 0u;
    int32_t dmin[3] = { 0, 0, 0 };
    int32_t dmax[3] = { 4096, 4096, 4096 };
    uint16_t *grid = (uint16_t *)0;
    uint32_t grid_bytes = 0u;
    uint32_t expected = 0u;
    uint32_t count = 0u;
    int is_3d = 1;
    int ok = 0;

    char line[256];
    while (fs3d_reader_getline(rd, line, sizeof(line))) {
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#') continue;

        if (fs3d_starts_ci(p, "TITLE")) {
            p += 5;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '"') {
                p++;
                char tmp[64];
                uint32_t k = 0u;
                while (*p && *p != '"' && k + 1u < sizeof(tmp)) tmp[k++] = *p++;
                tmp[k] = '\0';
                if (k > 0u) fs3d_copy_name(title, sizeof(title), tmp, 0);
            } else if (*p) {
                fs3d_copy_name(title, sizeof(title), p, 0);
            }
            continue;
        }
        if (fs3d_starts_ci(p, "LUT_3D_SIZE")) {
            uint32_t n = 0u;
            if (fs3d_parse_u32(p + 11, &n) && n >= 2u && n <= FS3D_SD_MAX_CUBE_SIZE && !grid) {
                size_3d = n;
                is_3d = 1;
                expected = n * n * n;
                grid_bytes = expected * 6u;
                grid = (uint16_t *)fs3d_os_alloc(grid_bytes);
                if (!grid) break;
            }
            continue;
        }
        if (fs3d_starts_ci(p, "LUT_1D_SIZE")) {
            uint32_t n = 0u;
            if (fs3d_parse_u32(p + 11, &n) && n >= 2u && n <= FS3D_SD_MAX_1D_SIZE && !grid) {
                size_1d = n;
                is_3d = 0;
                expected = n;
                grid_bytes = expected * 6u;
                grid = (uint16_t *)fs3d_os_alloc(grid_bytes);
                if (!grid) break;
            }
            continue;
        }
        if (fs3d_starts_ci(p, "DOMAIN_MIN")) {
            const char *q = p + 10;
            int32_t a, b, c;
            if (fs3d_parse_q12(&q, &a) && fs3d_parse_q12(&q, &b) && fs3d_parse_q12(&q, &c)) {
                dmin[0] = a; dmin[1] = b; dmin[2] = c;
            }
            continue;
        }
        if (fs3d_starts_ci(p, "DOMAIN_MAX")) {
            const char *q = p + 10;
            int32_t a, b, c;
            if (fs3d_parse_q12(&q, &a) && fs3d_parse_q12(&q, &b) && fs3d_parse_q12(&q, &c)) {
                dmax[0] = a; dmax[1] = b; dmax[2] = c;
            }
            continue;
        }
        /* Ignore other header keywords (LUT_3D_INPUT_RANGE, 3DMESH, etc.) */
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) continue;

        /* Data triplet: R G B */
        if (grid && count < expected) {
            const char *q = p;
            int32_t v[3];
            if (fs3d_parse_q12(&q, &v[0]) && fs3d_parse_q12(&q, &v[1]) && fs3d_parse_q12(&q, &v[2])) {
                for (uint32_t ch = 0u; ch < 3u; ch++) {
                    int32_t span = dmax[ch] - dmin[ch];
                    int32_t norm = v[ch];
                    if (span != 4096 && span > 0) {
                        norm = fs3d_sdiv32((v[ch] - dmin[ch]) * 4096, span);
                    }
                    grid[count * 3u + ch] = (uint16_t)fs3d_clamp(norm, 0, 4096);
                }
                count++;
                if (count == expected) break;
            }
        }
    }

    if (grid && expected > 0u && count == expected) {
        fs3d_convert_lut_to_entry(out, title, grid, is_3d ? size_3d : size_1d, is_3d, base_zplook_entry);
        ok = 1;
    }

    if (grid) fs3d_os_free(grid, grid_bytes);
    fs3d_os_free(rd, (uint32_t)sizeof(*rd));
    fs3d_os_close(fd);
    return ok;
}

/* ---------------- Directory scanner (sorted, deterministic slot order) ---------------- */

static uint32_t fs3d_scan_dir(const char *dir_path,
                              fs3d_sd_entry_t *out_arr,
                              uint32_t max_cnt,
                              const uint8_t *base_zplook_entry) {
    char names[FS3D_MAX_SD_LUTS][64];
    uint32_t nfiles = 0u;

#ifdef FS3D_HOST_TEST
    DIR *dp = opendir(dir_path);
    if (!dp) return 0u;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL && nfiles < FS3D_MAX_SD_LUTS) {
        const char *nm = de->d_name;
        if (nm[0] == '.') continue;
        if (!fs3d_ends_ci(nm, ".cube") && !fs3d_ends_ci(nm, ".lut") && !fs3d_ends_ci(nm, ".zplook"))
            continue;
        uint32_t j = 0u;
        while (nm[j] && j < 63u) { names[nfiles][j] = nm[j]; j++; }
        names[nfiles][j] = '\0';
        nfiles++;
    }
    closedir(dp);
#else
    int dfd = (int)fs3d_sc3(5, (long)dir_path, 0x20000 /* O_RDONLY|O_DIRECTORY */, 0);
    if (dfd < 0) return 0u;
    uint8_t *dbuf = (uint8_t *)fs3d_os_alloc(4096u);
    if (!dbuf) { fs3d_os_close(dfd); return 0u; }
    for (;;) {
        long n = fs3d_sc3(217 /* SYS_getdents64 */, dfd, (long)dbuf, 4096);
        if (n <= 0) break;
        long off = 0;
        while (off < n && nfiles < FS3D_MAX_SD_LUTS) {
            const struct fs3d_dirent64 *de = (const struct fs3d_dirent64 *)(dbuf + off);
            if (de->d_reclen == 0u) break;
            const char *nm = de->d_name;
            if (nm[0] != '.' &&
                (fs3d_ends_ci(nm, ".cube") || fs3d_ends_ci(nm, ".lut") || fs3d_ends_ci(nm, ".zplook"))) {
                uint32_t j = 0u;
                while (nm[j] && j < 63u) { names[nfiles][j] = nm[j]; j++; }
                names[nfiles][j] = '\0';
                nfiles++;
            }
            off += de->d_reclen;
        }
    }
    fs3d_os_free(dbuf, 4096u);
    fs3d_os_close(dfd);
#endif

    /* Simple insertion sort for deterministic alphabetical order */
    for (uint32_t i = 1u; i < nfiles; i++) {
        char key[64];
        for (uint32_t k = 0u; k < 64u; k++) key[k] = names[i][k];
        uint32_t j = i;
        while (j > 0u && fs3d_strcmp_ci(names[j - 1u], key) > 0) {
            for (uint32_t k = 0u; k < 64u; k++) names[j][k] = names[j - 1u][k];
            j--;
        }
        for (uint32_t k = 0u; k < 64u; k++) names[j][k] = key[k];
    }

    uint32_t loaded = 0u;
    for (uint32_t i = 0u; i < nfiles && loaded < max_cnt; i++) {
        char path[160];
        uint32_t p = 0u;
        const char *d = dir_path;
        while (*d && p < 90u) path[p++] = *d++;
        if (p > 0u && path[p - 1u] != '/') path[p++] = '/';
        const char *nm = names[i];
        while (*nm && p < 158u) path[p++] = *nm++;
        path[p] = '\0';

        if (fs3d_ends_ci(names[i], ".zplook")) {
            loaded += fs3d_load_zplook_file(path, out_arr, loaded, max_cnt);
        } else {
            if (fs3d_load_cube_file(path, names[i], &out_arr[loaded], base_zplook_entry)) {
                loaded++;
            }
        }
    }
    return loaded;
}

#endif /* FS3D_SD_LUT_H */
