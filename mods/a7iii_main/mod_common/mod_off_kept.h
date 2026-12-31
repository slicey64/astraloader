/*
 * mod_off_kept.h - let the MODS page tell the truth after a refused OFF (SMOD v2, ILCE-7M3 FW 4.04).
 *
 * The loader (components/core.bin) calls off(), ignores what it returns, takes the mod's hooks out and lists the mod as
 * OFF. A mod that could not take its values back (a movie view is running, a value it does not know) then reads OFF, is
 * still in the camera, and the next press is an ON.
 *
 * The loader has its own answer for "not taken out": toggle() +0x1adc runs restore() +0x17d8 over the record's hook list
 * after off(); a place that holds neither Sony's bytes nor the mod's is left alone, the page says ERR, the mod stays
 * listed as on and the next press is an OFF again. mod_off_kept(), called from a refused off(), makes the loader say
 * exactly that. It adds two entries of one byte to the hook list of the mod's own record, both in the loader's own RAM:
 *   record + 0x93  "off() was called": Sony 0, mod 1. restore() puts the 0 back, so the next press calls off() again.
 *   record + 0x8c  the kind, always 2: Sony 0, mod 1. Neither, so restore() answers "not done" and writes nothing.
 * The mod's name in the list and on its page becomes a line that says what to do (31 characters at most; the page shows
 * it the next time it is built: Back, or MENU). mod_off_again() at the start of every off() takes all of it out again.
 * mod_off_done() is for a mod that finishes the removal later by itself (a tick in the UI thread, no page open).
 *
 * As in mod_shown.h nothing is taken on trust: the record must be mapped (msync, reads nothing), hold this mod's name,
 * kind 2, enabled 1 and a code range with `here` in it, and have two free places. Another loader or another record
 * layout fails that, nothing is written, and the page shows what it did before. No camera address is written here.
 */
#ifndef MOD_OFF_KEPT_H
#define MOD_OFF_KEPT_H

#include "mod_shown.h"

/* More of the shipped core.bin's mod record, and of the one block (mmap2, 0x14000 bytes) that holds all records */
#define MOK_NHOOKS    0x90u
#define MOK_OFF_SAID  0x93u
#define MOK_HOOKS     0xb4u     /* per hook: address, length (u8), reloc (u8, 0xff none), Sony's bytes +8, the mod's +0x18 */
#define MOK_HOOK_SZ   0x28u
#define MOK_HOOK_MAX  8u
#define MOK_REC_SZ    0x644u          /* what both loaders' records have in common */
#define MOK_STATE_ID  0x58544332u     /* "2CTX", then the version and the number of records */
/* The two loaders that are known, by that version: first record, record size, most records, size of the block */
#define MOK_V4        4u              /* core.bin of the 2026-12-22 pack */
#define MOK_LAB       0x4c00007u      /* src/loader_big: 48 mods */
static inline uint32_t mok_v(uint32_t ver, uint32_t old, uint32_t lab) { return ver == MOK_V4 ? old : ver == MOK_LAB ? lab : 0u; }
#define MOK_REC0(v)     mok_v(v, 0x528u, 0xb84u)
#define MOK_REC_STEP(v) mok_v(v, 0x644u, 0x650u)
#define MOK_REC_MAX(v)  mok_v(v, 16u, 48u)
#define MOK_STATE_SZ(v) mok_v(v, 0x14000u, 0x3b000u)
#define MOK_MARK      0x304b464fu     /* "OFK0" behind the one compared byte: these two entries are ours */

#define MOK_U8(a)  (*(volatile uint8_t *)(uintptr_t)(a))
#define MOK_U32(a) (*(volatile uint32_t *)(uintptr_t)(a))

static int mok_ours(uint32_t rec, uint32_t here)
{
    if (!rec || (rec & 3u) || rec + MOK_REC_SZ < rec) return 0;
    uint32_t page = rec & ~0xfffu;
    if (msh_msync(page, rec + MOK_REC_SZ - page) != 0) return 0;
    uint32_t addr = MOK_U32(rec + MSH_ADDR), size = MOK_U32(rec + MSH_CODE_SZ);
    return MOK_U8(rec + MSH_KIND) == 2u && MOK_U8(rec + MSH_ENABLED) == 1u && MOK_U8(rec + MOK_NHOOKS) <= MOK_HOOK_MAX &&
           here >= addr && here - addr < size;
}

static uint32_t mok_hook(uint32_t rec, uint32_t i) { return rec + MOK_HOOKS + i * MOK_HOOK_SZ; }

static void mok_name(uint32_t rec, const char *s)
{
    uint32_t i = 0;
    for (; i < 31u && s[i]; i++) MOK_U8(rec + i) = (uint8_t)s[i];
    for (; i < 32u; i++) MOK_U8(rec + i) = 0u;
}

/* At the start of every off(): takes the two entries out and puts the name back. 1 = they were there. */
static int mod_off_again(uint32_t rec, const char *name, uint32_t here)
{
    if (!mok_ours(rec, here)) return 0;
    uint32_t n = MOK_U8(rec + MOK_NHOOKS);
    if (n < 2u || MOK_U32(mok_hook(rec, n - 2u) + 12u) != MOK_MARK || MOK_U32(mok_hook(rec, n - 1u) + 12u) != MOK_MARK)
        return 0;
    MOK_U8(rec + MOK_NHOOKS) = (uint8_t)(n - 2u);
    for (uint32_t i = 0; i < 2u * MOK_HOOK_SZ; i++) MOK_U8(mok_hook(rec, n - 2u) + i) = 0u;
    mok_name(rec, name);
    return 1;
}

/* From a refused off(): 1 = the page will say ERR, `words` is the name, the next press calls off() again.
 * 0 = not the known record, nothing written. */
static int mod_off_kept(uint32_t rec, const char *name, const char *words, uint32_t here)
{
    mod_off_again(rec, name, here);
    if (!mok_ours(rec, here)) return 0;
    for (uint32_t i = 0;; i++) {
        if (i == 32u || MOK_U8(rec + i) != (uint8_t)name[i]) return 0;
        if (!name[i]) break;
    }
    uint32_t n = MOK_U8(rec + MOK_NHOOKS);
    if (n + 2u > MOK_HOOK_MAX) return 0;
    for (uint32_t k = 0; k < 2u; k++) {
        uint32_t h = mok_hook(rec, n + k);
        for (uint32_t i = 0; i < MOK_HOOK_SZ; i++) MOK_U8(h + i) = 0u;
        MOK_U32(h) = rec + (k ? MSH_KIND : MOK_OFF_SAID);
        MOK_U8(h + 4u) = 1u;
        MOK_U8(h + 5u) = 0xffu;
        MOK_U32(h + 12u) = MOK_MARK;
        MOK_U8(h + 0x18u) = 1u;
    }
    mok_name(rec, words);
    MOK_U8(rec + MOK_NHOOKS) = (uint8_t)(n + 2u);
    return 1;
}

/* Later, outside the loader's calls: where is our record now? The list is built again at every opening of the MODS
 * tab, so it can have moved. rec = its address at the refused OFF. 0 = not found. */
static __attribute__((unused)) uint32_t mod_rec_now(uint32_t rec, uint32_t here)
{
    for (uint32_t w = 0; w < 2u; w++) {
        uint32_t v = w ? MOK_LAB : MOK_V4, size = MOK_REC_STEP(v), first = MOK_REC0(v), max = MOK_REC_MAX(v);
        for (uint32_t i = 0; i < max; i++) {
            uint32_t st = rec - first - i * size;
            if ((st & 0xfffu) || st > rec || msh_msync(st, MOK_STATE_SZ(v)) != 0) continue;
            uint32_t n = MOK_U32(st + 8u);
            if (MOK_U32(st) != MOK_STATE_ID || MOK_U32(st + 4u) != v || n > max) continue;
            for (uint32_t k = 0; k < n; k++)
                if (mok_ours(st + first + k * size, here)) return st + first + k * size;
            return 0;
        }
    }
    return 0;
}

/* Everything is out now, done later by the mod itself. The loader took the hooks out at the refused OFF; if one of them
 * does not hold Sony's bytes, ERR stays and the next press asks again. 1 = the page reads OFF from now on. */
static __attribute__((unused)) int mod_off_done(uint32_t rec, const char *name, uint32_t here)
{
    if (!mod_off_again(rec, name, here)) return 0;
    for (uint32_t k = 0; k < MOK_U8(rec + MOK_NHOOKS); k++) {
        uint32_t h = mok_hook(rec, k), at = MOK_U32(h);
        for (uint32_t i = 0; i < MOK_U8(h + 4u) && i < 16u; i++)
            if (MOK_U8(at + i) != MOK_U8(h + 8u + i)) return 0;
    }
    MOK_U8(rec + MSH_INVALID) = 0u;
    MOK_U8(rec + MSH_ENABLED) = 0u;
    return 1;
}

#endif /* MOD_OFF_KEPT_H */
