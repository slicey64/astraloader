/* rl_sd_presets.h: Freestanding, zero-float SD card custom photo presets loader
 * for RecipeLab.mod (Sony ILCE-7M3 FW 4.04).
 *
 * Scans /tmp_bt/presets (staged at boot from SD:/PRESETS or SD:/MODS/PRESETS by
 * AstraLoader v2, supporting Slot 1 & Slot 2, FAT32 & exFAT). Supports both
 * single-preset files (.preset/.cfg/.ini/.txt) and multi-[Section] INI files.
 * Also compiles on host with -DRL_HOST_TEST=1 for automated unit testing.
 *
 * Zero VFP/NEON instructions, zero libc dependencies, zero __aeabi_idiv calls.
 */
#ifndef RL_SD_PRESETS_H
#define RL_SD_PRESETS_H

#include <stdint.h>
#include "recipe_lab_data.h"

#define RL_MAX_SD_PRESETS      32u
#define RL_GROUP_CUSTOM        12u
#define RL_SD_PRESET_DIR       "/tmp_bt/presets"
#define RL_SD_MAX_PRESET_BYTES 32768u
#define RL_SD_ALLOC_BYTES      4096u /* 32 * 48 B = 1536 B, fits comfortably in 1 page */

/* ---------------- Platform OS primitives (freestanding ARM vs host test) ---------------- */
#ifdef RL_HOST_TEST
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>

static int rl_os_open_ro(const char *path) { return open(path, O_RDONLY); }
static long rl_os_read(int fd, void *buf, uint32_t n) { return (long)read(fd, buf, n); }
static void rl_os_close(int fd) { close(fd); }
static void *rl_os_alloc(uint32_t bytes) { return calloc(1u, bytes); }
static void rl_os_free(void *p, uint32_t bytes) { (void)bytes; free(p); }
#else
struct rl_dirent64 {
    uint64_t d_ino;
    int64_t  d_off;
    uint16_t d_reclen;
    uint8_t  d_type;
    char     d_name[];
};

static long rl_sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static long rl_sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}

static int rl_os_open_ro(const char *path) { return (int)rl_sc3(5, (long)path, 0, 0); }
static long rl_os_read(int fd, void *buf, uint32_t n) { return rl_sc3(3, fd, (long)buf, (long)n); }
static void rl_os_close(int fd) { rl_sc3(6, fd, 0, 0); }

static void *rl_os_alloc(uint32_t bytes) {
    uint32_t aligned = (bytes + 4095u) & ~4095u;
    if (!aligned) aligned = 4096u;
    long m = rl_sc6(192, 0, (long)aligned, 3, 0x22, -1, 0);
    if (m < 0 && m > -4096) return (void *)0;
    return (void *)(uintptr_t)m;
}

static void rl_os_free(void *p, uint32_t bytes) {
    if (!p) return;
    uint32_t aligned = (bytes + 4095u) & ~4095u;
    if (!aligned) aligned = 4096u;
    rl_sc3(91, (long)(uintptr_t)p, (long)aligned, 0);
}
#endif

/* ---------------- Pure string & integer helpers ---------------- */

static char rl_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int rl_streq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (rl_lower(*a) != rl_lower(*b)) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static int rl_strcmp_ci(const char *a, const char *b) {
    while (*a && *b) {
        char ca = rl_lower(*a), cb = rl_lower(*b);
        if (ca != cb) return (int)(unsigned char)ca - (int)(unsigned char)cb;
        a++; b++;
    }
    return (int)(unsigned char)rl_lower(*a) - (int)(unsigned char)rl_lower(*b);
}

static int rl_ends_ci(const char *s, const char *suf) {
    uint32_t sl = 0u, fl = 0u;
    while (s[sl]) sl++;
    while (suf[fl]) fl++;
    if (sl < fl) return 0;
    for (uint32_t i = 0u; i < fl; i++) {
        if (rl_lower(s[sl - fl + i]) != rl_lower(suf[i])) return 0;
    }
    return 1;
}

static uint32_t rl_udiv32(uint32_t num, uint32_t den) {
    if (den == 0u) return 0u;
    uint32_t q = 0u, rem = 0u;
    for (int i = 31; i >= 0; i--) {
        rem = (rem << 1) | ((num >> i) & 1u);
        if (rem >= den) { rem -= den; q |= (1u << i); }
    }
    return q;
}

static int32_t rl_clamp(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static int rl_parse_int(const char *s, int32_t *out) {
    while (*s == ' ' || *s == '\t') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') { s++; }
    if (*s < '0' || *s > '9') return 0;
    int32_t v = 0;
    while (*s >= '0' && *s <= '9') {
        if (v < 100000) v = v * 10 + (*s - '0');
        s++;
    }
    *out = neg ? -v : v;
    return 1;
}

static void rl_copy_name(char *dst, uint32_t cap, const char *src, int strip_ext) {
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
        if (strip_ext && (c == '_' || c == '-')) c = ' ';
        if (c >= 32 && c <= 126) dst[o++] = c;
    }
    while (o > 0u && dst[o - 1u] == ' ') o--;
    if (o == 0u) {
        dst[0] = 'C'; dst[1] = 'u'; dst[2] = 's'; dst[3] = 't'; dst[4] = 'o'; dst[5] = 'm'; o = 6u;
    }
    dst[o] = '\0';
}

static void rl_preset_defaults(RecipeEntry *r, const char *default_name) {
    uint8_t *p = (uint8_t *)r;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(*r); i++) p[i] = 0u;
    r->group     = RL_GROUP_CUSTOM;
    r->style     = 1u;  /* Standard */
    r->wb_mode   = 1u;  /* AWB */
    r->dro       = 6u;  /* Auto */
    rl_copy_name(r->name, sizeof(r->name), default_name, 0);
}

/* Parse Creative Style name or ID (1..12, 14). */
static uint8_t rl_parse_style(const char *val) {
    int32_t n = 0;
    if (rl_parse_int(val, &n)) {
        if ((n >= 1 && n <= 12) || n == 14) return (uint8_t)n;
        return 1u;
    }
    if (rl_streq_ci(val, "st") || rl_streq_ci(val, "std") || rl_streq_ci(val, "standard")) return 1u;
    if (rl_streq_ci(val, "vv") || rl_streq_ci(val, "vivid")) return 2u;
    if (rl_streq_ci(val, "nt") || rl_streq_ci(val, "neutral")) return 3u;
    if (rl_streq_ci(val, "pt") || rl_streq_ci(val, "portrait")) return 4u;
    if (rl_streq_ci(val, "land") || rl_streq_ci(val, "landscape")) return 5u;
    if (rl_streq_ci(val, "bw") || rl_streq_ci(val, "b&w") || rl_streq_ci(val, "mono") || rl_streq_ci(val, "monochrome")) return 6u;
    if (rl_streq_ci(val, "clear")) return 7u;
    if (rl_streq_ci(val, "deep")) return 8u;
    if (rl_streq_ci(val, "light") || rl_streq_ci(val, "sh") || rl_streq_ci(val, "soft")) return 9u;
    if (rl_streq_ci(val, "sunset")) return 10u;
    if (rl_streq_ci(val, "night")) return 11u;
    if (rl_streq_ci(val, "autumn") || rl_streq_ci(val, "leaves")) return 12u;
    if (rl_streq_ci(val, "sepia") || rl_streq_ci(val, "se")) return 14u;
    return 1u;
}

/* Parse AB/GM value: supports signed integer (-7..+7) or shorthand like A3 / B2 / G1 / M4. */
static int8_t rl_parse_shift(const char *val, char pos_ch, char neg_ch) {
    char c = rl_lower(val[0]);
    int32_t n = 0;
    if (c == pos_ch) {
        if (rl_parse_int(val + 1, &n)) return (int8_t)rl_clamp(n, 0, 7);
        return 0;
    }
    if (c == neg_ch) {
        if (rl_parse_int(val + 1, &n)) return (int8_t)rl_clamp(-n, -7, 0);
        return 0;
    }
    if (rl_parse_int(val, &n)) return (int8_t)rl_clamp(n, -7, 7);
    return 0;
}

static uint8_t rl_parse_dro(const char *val) {
    if (rl_streq_ci(val, "off")) return 0u;
    if (rl_streq_ci(val, "auto")) return 6u;
    if ((val[0] == 'l' || val[0] == 'L') && (val[1] == 'v' || val[1] == 'V')) {
        int32_t n = 0;
        if (rl_parse_int(val + 2, &n)) return (uint8_t)rl_clamp(n, 1, 5);
    }
    int32_t n = 0;
    if (rl_parse_int(val, &n)) return (uint8_t)rl_clamp(n, 0, 6);
    return 6u;
}

static int rl_apply_kv(RecipeEntry *r, const char *key, const char *val) {
    int32_t n = 0;
    if (rl_streq_ci(key, "name") || rl_streq_ci(key, "title")) {
        rl_copy_name(r->name, sizeof(r->name), val, 0);
        return 1;
    }
    if (rl_streq_ci(key, "style") || rl_streq_ci(key, "creative_style")) {
        r->style = rl_parse_style(val);
        return 1;
    }
    if (rl_streq_ci(key, "con") || rl_streq_ci(key, "contrast")) {
        if (rl_parse_int(val, &n)) { r->con = (int8_t)rl_clamp(n, -3, 3); return 1; }
        return 0;
    }
    if (rl_streq_ci(key, "sat") || rl_streq_ci(key, "saturation")) {
        if (rl_parse_int(val, &n)) { r->sat = (int8_t)rl_clamp(n, -3, 3); return 1; }
        return 0;
    }
    if (rl_streq_ci(key, "sharp") || rl_streq_ci(key, "sharpness")) {
        if (rl_parse_int(val, &n)) { r->sharp = (int8_t)rl_clamp(n, -3, 3); return 1; }
        return 0;
    }
    if (rl_streq_ci(key, "wb") || rl_streq_ci(key, "wb_mode") || rl_streq_ci(key, "white_balance")) {
        if (rl_streq_ci(val, "keep") || rl_streq_ci(val, "none")) { r->wb_mode = 0u; r->kelvin100 = 0u; return 1; }
        if (rl_streq_ci(val, "awb") || rl_streq_ci(val, "auto"))  { r->wb_mode = 1u; r->kelvin100 = 0u; return 1; }
        if (rl_streq_ci(val, "kelvin") || rl_streq_ci(val, "ctemp") || rl_streq_ci(val, "k")) {
            r->wb_mode = 14u;
            if (r->kelvin100 < 25u || r->kelvin100 > 99u) r->kelvin100 = 55u;
            return 1;
        }
        if (rl_streq_ci(val, "daylight") || rl_streq_ci(val, "flash")) { r->wb_mode = 14u; r->kelvin100 = 55u; return 1; }
        if (rl_streq_ci(val, "cloudy"))   { r->wb_mode = 14u; r->kelvin100 = 60u; return 1; }
        if (rl_streq_ci(val, "shade"))    { r->wb_mode = 14u; r->kelvin100 = 75u; return 1; }
        if (rl_streq_ci(val, "tungsten")) { r->wb_mode = 14u; r->kelvin100 = 32u; return 1; }
        if (rl_parse_int(val, &n)) {
            if (n >= 2500 && n <= 9900) {
                r->wb_mode = 14u;
                r->kelvin100 = (uint8_t)rl_clamp((int32_t)rl_udiv32((uint32_t)n + 50u, 100u), 25, 99);
                return 1;
            }
            if (n == 0 || n == 1 || n == 14) {
                r->wb_mode = (uint8_t)n;
                if (n == 14 && (r->kelvin100 < 25u || r->kelvin100 > 99u)) r->kelvin100 = 55u;
                return 1;
            }
        }
        return 0;
    }
    if (rl_streq_ci(key, "kelvin") || rl_streq_ci(key, "temp") || rl_streq_ci(key, "k")) {
        if (rl_parse_int(val, &n)) {
            if (n >= 2500) n = (int32_t)rl_udiv32((uint32_t)n + 50u, 100u);
            r->wb_mode = 14u;
            r->kelvin100 = (uint8_t)rl_clamp(n, 25, 99);
            return 1;
        }
        return 0;
    }
    if (rl_streq_ci(key, "ab") || rl_streq_ci(key, "wb_ab") || rl_streq_ci(key, "amber_blue")) {
        r->ab = rl_parse_shift(val, 'a', 'b');
        return 1;
    }
    if (rl_streq_ci(key, "gm") || rl_streq_ci(key, "wb_gm") || rl_streq_ci(key, "green_magenta")) {
        r->gm = rl_parse_shift(val, 'g', 'm');
        return 1;
    }
    if (rl_streq_ci(key, "dro")) {
        r->dro = rl_parse_dro(val);
        return 1;
    }
    if (rl_streq_ci(key, "ev")) {
        if (rl_parse_int(val, &n)) { r->ev = (int8_t)rl_clamp(n, -9, 9); return 1; }
        return 0;
    }
    if (rl_streq_ci(key, "pe") || rl_streq_ci(key, "picture_effect")) {
        if (rl_streq_ci(val, "off")) { r->pe = 0u; return 1; }
        if (rl_parse_int(val, &n)) { r->pe = (uint8_t)rl_clamp(n, 0, 13); return 1; }
        return 0;
    }
    return 0;
}

static void rl_copy_entry(RecipeEntry *dst, const RecipeEntry *src) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(RecipeEntry); i++) d[i] = s[i];
}

static uint32_t rl_parse_preset_buf(const char *buf,
                                    uint32_t len,
                                    const char *filename,
                                    RecipeEntry *out_arr,
                                    uint32_t cur_cnt,
                                    uint32_t max_cnt) {
    char stem[36];
    rl_copy_name(stem, sizeof(stem), filename, 1);

    RecipeEntry cur;
    rl_preset_defaults(&cur, stem);
    int has_fields = 0;
    int in_section = 0;
    uint32_t added = 0u;

    uint32_t pos = 0u;
    while (pos < len) {
        char line[160];
        uint32_t l = 0u;
        while (pos < len && buf[pos] != '\n') {
            char c = buf[pos++];
            if (c == '\r') continue;
            if (l + 1u < sizeof(line)) line[l++] = c;
        }
        if (pos < len && buf[pos] == '\n') pos++;
        line[l] = '\0';

        /* Strip leading whitespace */
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#' || *p == ';' || (p[0] == '/' && p[1] == '/')) continue;

        /* Strip trailing inline comments (# or ;) */
        for (char *q = p; *q; q++) {
            if (*q == '#' || *q == ';') { *q = '\0'; break; }
        }
        /* Trim trailing whitespace */
        uint32_t plen = 0u;
        while (p[plen]) plen++;
        while (plen > 0u && (p[plen - 1u] == ' ' || p[plen - 1u] == '\t')) p[--plen] = '\0';
        if (plen == 0u) continue;

        /* [Section Header] starts a new preset */
        if (p[0] == '[' && p[plen - 1u] == ']') {
            if (has_fields && (cur_cnt + added) < max_cnt) {
                rl_copy_entry(&out_arr[cur_cnt + added], &cur);
                added++;
            }
            p[plen - 1u] = '\0';
            char *sname = p + 1;
            while (*sname == ' ' || *sname == '\t') sname++;
            rl_preset_defaults(&cur, *sname ? sname : stem);
            has_fields = 0;
            in_section = 1;
            continue;
        }

        /* Find '=' or ':' separator */
        char *sep = (char *)0;
        for (char *q = p; *q; q++) {
            if (*q == '=' || *q == ':') { sep = q; break; }
        }
        if (!sep) continue;
        *sep = '\0';
        char *key = p;
        char *val = sep + 1;

        /* Trim key trailing spaces and val leading/trailing spaces & quotes */
        uint32_t klen = 0u;
        while (key[klen]) klen++;
        while (klen > 0u && (key[klen - 1u] == ' ' || key[klen - 1u] == '\t')) key[--klen] = '\0';

        while (*val == ' ' || *val == '\t') val++;
        uint32_t vlen = 0u;
        while (val[vlen]) vlen++;
        while (vlen > 0u && (val[vlen - 1u] == ' ' || val[vlen - 1u] == '\t')) val[--vlen] = '\0';
        if (vlen >= 2u && val[0] == '"' && val[vlen - 1u] == '"') {
            val[vlen - 1u] = '\0';
            val++;
        }

        if (klen > 0u && *val) {
            if (rl_apply_kv(&cur, key, val)) has_fields = 1;
        }
    }

    if ((has_fields || in_section) && has_fields && (cur_cnt + added) < max_cnt) {
        rl_copy_entry(&out_arr[cur_cnt + added], &cur);
        added++;
    }
    return added;
}

static uint32_t rl_scan_presets_dir(const char *dir_path,
                                    RecipeEntry *out_arr,
                                    uint32_t max_cnt) {
    char names[RL_MAX_SD_PRESETS][64];
    uint32_t nfiles = 0u;

#ifdef RL_HOST_TEST
    DIR *dp = opendir(dir_path);
    if (!dp) return 0u;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL && nfiles < RL_MAX_SD_PRESETS) {
        const char *nm = de->d_name;
        if (nm[0] == '.') continue;
        if (!rl_ends_ci(nm, ".preset") && !rl_ends_ci(nm, ".cfg") &&
            !rl_ends_ci(nm, ".ini") && !rl_ends_ci(nm, ".txt"))
            continue;
        uint32_t j = 0u;
        while (nm[j] && j < 63u) { names[nfiles][j] = nm[j]; j++; }
        names[nfiles][j] = '\0';
        nfiles++;
    }
    closedir(dp);
#else
    int dfd = (int)rl_sc3(5, (long)dir_path, 0x20000 /* O_RDONLY|O_DIRECTORY */, 0);
    if (dfd < 0) return 0u;
    uint8_t *dbuf = (uint8_t *)rl_os_alloc(4096u);
    if (!dbuf) { rl_os_close(dfd); return 0u; }
    for (;;) {
        long n = rl_sc3(217 /* SYS_getdents64 */, dfd, (long)dbuf, 4096);
        if (n <= 0) break;
        long off = 0;
        while (off < n && nfiles < RL_MAX_SD_PRESETS) {
            const struct rl_dirent64 *de = (const struct rl_dirent64 *)(dbuf + off);
            if (de->d_reclen == 0u) break;
            const char *nm = de->d_name;
            if (nm[0] != '.' &&
                (rl_ends_ci(nm, ".preset") || rl_ends_ci(nm, ".cfg") ||
                 rl_ends_ci(nm, ".ini") || rl_ends_ci(nm, ".txt"))) {
                uint32_t j = 0u;
                while (nm[j] && j < 63u) { names[nfiles][j] = nm[j]; j++; }
                names[nfiles][j] = '\0';
                nfiles++;
            }
            off += de->d_reclen;
        }
    }
    rl_os_free(dbuf, 4096u);
    rl_os_close(dfd);
#endif

    /* Deterministic alphabetical sort */
    for (uint32_t i = 1u; i < nfiles; i++) {
        char key[64];
        for (uint32_t k = 0u; k < 64u; k++) key[k] = names[i][k];
        uint32_t j = i;
        while (j > 0u && rl_strcmp_ci(names[j - 1u], key) > 0) {
            for (uint32_t k = 0u; k < 64u; k++) names[j][k] = names[j - 1u][k];
            j--;
        }
        for (uint32_t k = 0u; k < 64u; k++) names[j][k] = key[k];
    }

    char *fbuf = (char *)rl_os_alloc(RL_SD_MAX_PRESET_BYTES);
    if (!fbuf) return 0u;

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

        int fd = rl_os_open_ro(path);
        if (fd < 0) continue;
        uint32_t got = 0u;
        while (got < RL_SD_MAX_PRESET_BYTES) {
            long r = rl_os_read(fd, fbuf + got, RL_SD_MAX_PRESET_BYTES - got);
            if (r <= 0) break;
            got += (uint32_t)r;
        }
        rl_os_close(fd);
        if (got > 0u) {
            loaded += rl_parse_preset_buf(fbuf, got, names[i], out_arr, loaded, max_cnt);
        }
    }

    rl_os_free(fbuf, RL_SD_MAX_PRESET_BYTES);
    return loaded;
}

#endif /* RL_SD_PRESETS_H */
