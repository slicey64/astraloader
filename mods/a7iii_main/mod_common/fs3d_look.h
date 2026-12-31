/*
 * fs3d_look.h - is a Film Sims 3D look on the picture right now? (SMOD v2, ILCE-7M3 FW 4.04). Only reads.
 *
 * One colour mod at a time: a camera restarted with Arri Curves, Recipe Lab and Film Sims 3D on together (issue #4).
 * Film Sims 3D refuses while one of the other two is on; with this they refuse while a look is live.
 *
 * Live = its shared block at PA 0x04860000 says ACTIVE and av-cam's colour table A at PA 0x04725618 points into its code
 * window. Both are needed: the block outlives the camera's power switch, the table is stock again after it.
 */
#ifndef FS3D_LOOK_H
#define FS3D_LOOK_H

#include <stdint.h>

#define FSL_SHM_PA    0x04860000u
#define FSL_MAGIC     0x5A50434Cu     /* "ZPCL" */
#define FSL_ACTIVE    1u
#define FSL_VT_PA     0x04725618u
#define FSL_CODE_LO   0x64864000u
#define FSL_CODE_HI   0x64868000u

static inline long fsl_sc6(long nr, long a, long b, long c, long d, long e, long f)
{
    register long r0 __asm__("r0") = a;
    register long r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c;
    register long r3 __asm__("r3") = d;
    register long r4 __asm__("r4") = e;
    register long r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = nr;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}

/* n words from physical memory (inside one page) through a read-only map; 0 = could not be read. */
static int fsl_read(int fd, uint32_t pa, uint32_t *out, uint32_t n)
{
    long m = fsl_sc6(192 /* mmap2 */, 0, 0x1000, 1 /* PROT_READ */, 1 /* MAP_SHARED */, fd, (long)(pa >> 12));
    if (!m || (m < 0 && m > -4096)) return 0;
    const volatile uint32_t *w = (const volatile uint32_t *)(uintptr_t)((uint32_t)m + (pa & 0xfffu));
    for (uint32_t i = 0; i < n; i++) out[i] = w[i];
    fsl_sc6(91 /* munmap */, m, 0x1000, 0, 0, 0, 0);
    return 1;
}

/* 1 = a look is live. 0 = none (or /dev/mem cannot be read: then nothing is known, as before this check). */
static int fs3d_look_live(void)
{
    uint32_t shm[3], a0 = 0;
    int live = 0;
    int fd = (int)fsl_sc6(5 /* open */, (long)"/dev/mem", 0x101000 /* O_RDONLY|O_SYNC */, 0, 0, 0, 0);
    if (fd < 0) return 0;
    if (fsl_read(fd, FSL_SHM_PA, shm, 3u) && shm[0] == FSL_MAGIC && shm[2] == FSL_ACTIVE)
        live = fsl_read(fd, FSL_VT_PA, &a0, 1u) && a0 >= FSL_CODE_LO && a0 < FSL_CODE_HI;
    fsl_sc6(6 /* close */, fd, 0, 0, 0, 0, 0);
    return live;
}

#endif /* FS3D_LOOK_H */
