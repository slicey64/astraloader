/*
 * mod_shown.h - let the MODS page tell the truth after a refused ON (SMOD v2, ILCE-7M3 FW 4.04).
 *
 * The loader (components/core.bin) marks a mod enabled, calls its on() and ignores what on() returns, so a mod that
 * refused is still listed as ON / Active. Its own word for "not running" is the record's invalid byte: state_text()
 * answers ERR for it, and the next press takes the normal OFF path, which clears it (after that, ON tries again).
 * on() is entered with r0 = r1 = 1 and r4 = the loader's record of this mod; the mod's entry stub hands r4 to
 * mod_show_err().
 *
 * r4 is not part of any interface, so nothing is taken on trust: the record must be mapped (msync, reads nothing) and
 * must hold this mod's name, kind 2, enabled 1, invalid 0 and a code range with `here` (an address inside this mod)
 * in it. Another loader or another record layout fails that and nothing is written: the page then shows what it did
 * before. One byte of the loader's own RAM is written, never a camera address.
 */
#ifndef MOD_SHOWN_H
#define MOD_SHOWN_H

#include <stdint.h>

/* Mod record of the shipped core.bin (10684 B, sha256 3795031f...): enable_loaded +0x1a16, state_text +0x866 */
#define MSH_KIND    0x8cu
#define MSH_ENABLED 0x8du
#define MSH_INVALID 0x8eu
#define MSH_CODE_SZ 0x94u
#define MSH_ADDR    0x9cu
#define MSH_END     0xa0u

static inline long msh_msync(uint32_t page, uint32_t len)
{
    register long r7 __asm__("r7") = 144;
    register long r0 __asm__("r0") = (long)page;
    register long r1 __asm__("r1") = (long)len;
    register long r2 __asm__("r2") = 1;             /* MS_ASYNC: only asks whether the range is mapped */
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

/* 1 = the MODS page now shows ERR for this mod; 0 = the record is not the known one, nothing written. */
static int mod_show_err(uint32_t rec, const char *name, uint32_t here)
{
    if (!rec || (rec & 3u) || rec + MSH_END < rec) return 0;
    uint32_t page = rec & ~0xfffu;
    if (msh_msync(page, rec + MSH_END - page) != 0) return 0;
    volatile uint8_t *r = (volatile uint8_t *)(uintptr_t)rec;
    for (uint32_t i = 0;; i++) {
        if (i == 32u || r[i] != (uint8_t)name[i]) return 0;
        if (!name[i]) break;
    }
    uint32_t addr = *(volatile uint32_t *)(r + MSH_ADDR), size = *(volatile uint32_t *)(r + MSH_CODE_SZ);
    if (r[MSH_KIND] != 2u || r[MSH_ENABLED] != 1u || r[MSH_INVALID] != 0u) return 0;
    if (here < addr || here - addr >= size) return 0;
    r[MSH_INVALID] = 1u;
    return r[MSH_INVALID] == 1u;
}

#endif /* MOD_SHOWN_H */
