/* Native Thumb-2 trampolines for ILCE-7M3 FW 4.04 viewUnified2.so + PRH1 one-shot auto-boot.
 *
 * Emitted directly into a dedicated 4 KiB RWX trampoline page inside im.elf by astra_loader.so.
 * Zero guard, zero mlv2.req, zero cave size limits, zero VFP/NEON.
 *
 * Verified against FW 4.04 viewUnified2.so (SHA-256 f561a1e5...):
 *   HOOK_SET_ROOT  = view_base + 0x5828ca  (2 mod 4; 10 B patched: NOP + ldr.w pc,[pc,#0] + addr)
 *   HOOK_REFRESH   = view_base + 0x582a20  (0 mod 4;  8 B patched: ldr.w pc,[pc,#0] + addr)
 *   HOOK_OPEN_ITEM = view_base + 0x582fd0  (0 mod 4;  8 B patched: ldr.w pc,[pc,#0] + addr)
 *
 * Layout inside the 4 KiB RWX trampoline page (base = T):
 *   T + 0x000: TrampData (word-aligned pointers patched by astra_loader.so before flush)
 *   T + 0x040: tramp_set_root   (Thumb-2, entry = (T + 0x040) | 1)
 *   T + 0x0c0: tramp_refresh    (Thumb-2, entry = (T + 0x0c0) | 1)
 *   T + 0x140: tramp_open_item  (Thumb-2, entry = (T + 0x140) | 1)
 *   T + 0x1c0: tramp_auto_boot  (Thumb-1, entry = (T + 0x1c0) | 1, one-shot PRH1 Slot 7 cb)
 */
#ifndef ASTRA_TRAMP_H
#define ASTRA_TRAMP_H

#include <stdint.h>
#include "mlv2.h"

#define A2_TRAMP_SET_ROOT_OFF   0x040u
#define A2_TRAMP_REFRESH_OFF    0x0c0u
#define A2_TRAMP_OPEN_ITEM_OFF  0x140u
#define A2_TRAMP_AUTO_BOOT_OFF  0x1c0u

/* Helper to emit exact little-endian 16-bit Thumb halfwords and 32-bit words cleanly. */
struct a2_emit {
    uint8_t *buf;
    uint32_t pos;
};

static inline void a2_h16(struct a2_emit *e, uint16_t h) {
    e->buf[e->pos++] = (uint8_t)(h & 0xffu);
    e->buf[e->pos++] = (uint8_t)(h >> 8);
}

static inline void a2_w32(struct a2_emit *e, uint32_t w) {
    e->buf[e->pos++] = (uint8_t)(w & 0xffu);
    e->buf[e->pos++] = (uint8_t)((w >> 8) & 0xffu);
    e->buf[e->pos++] = (uint8_t)((w >> 16) & 0xffu);
    e->buf[e->pos++] = (uint8_t)((w >> 24) & 0xffu);
}

/* Thumb-2 32-bit instruction emitted as (first_hw, second_hw). */
static inline void a2_t32(struct a2_emit *e, uint16_t hw1, uint16_t hw2) {
    a2_h16(e, hw1);
    a2_h16(e, hw2);
}

/* Emit all 4 native Thumb trampolines into the 4 KiB RWX page `page` (base VA = `page_va`). */
static void a2_build_trampolines(uint8_t *page, uint32_t page_va,
                                 uint32_t view_base, uint32_t shim_state_va) {
    (void)page_va;
    for (uint32_t i = 0; i < 0x240u; i++) page[i] = 0;

    /* -------------------------------------------------------------------------
     * 1. tramp_set_root @ +0x040 (replaces view_base + 0x5828ca..0x5828d9)
     *    Calls ShimState->before_set_root(r0=menu, r1=root) if r1 != 0,
     *    replaces r1 if return != 0, replays displaced 16-byte prologue, jumps back.
     *
     *   +0x00: cbz r1, +0x2a (null_root @ +0x2e)        -> 0xb1a9 (imm = (0x2e-0x04)/2 = 0x15 -> i=0,imm5=0x15 -> 0xb1a9)
     *   +0x02: push {r0, r1, r2, lr}                    -> 0xb507
     *   +0x04: ldr r3, [pc, #0x34]  (lit @ +0x3c: ShimState*) -> (0x3c - 0x08)/4 = 0x0d -> 0x4b0d
     *   +0x06: ldr r3, [r3, #20]    (before_set_root)   -> 0x695b
     *   +0x08: cbz r3, +0x02        (skip @ +0x0e)      -> (0x0e - 0x0c)/2 = 1 -> 0xb10b
     *   +0x0a: blx r3                                   -> 0x4798
     *   +0x0c: b +0x00              (have_r0 @ +0x10)   -> 0xe000
     *   +0x0e: movs r0, #0                              -> 0x2000
     *   +0x10: mov r3, r0                               -> 0x4603
     *   +0x12: pop {r0, r1, r2}                         -> 0xbc07
     *   +0x14: pop {r2}                                 -> 0xbc04  (wait: push {r0,r1,r2,lr} was 4 regs!)
     * Let's keep it even simpler with push {r0, r1, lr} (3 regs, exact match to proven shim!):
     *   +0x00: cbz r1, +0x2c (null_root @ +0x30)        -> (0x30 - 0x04)/2 = 0x16 -> 0xb1b1
     *   +0x02: push {r0, r1, lr}                        -> 0xb503
     *   +0x04: ldr r3, [pc, #0x38] (lit @ +0x40)        -> (0x40 - 0x08)/4 = 0x0e -> 0x4b0e
     *   +0x06: ldr r3, [r3, #20]   (ShimState->before_set_root) -> 0x695b
     *   +0x08: cbz r3, +0x02       (skip @ +0x0e)       -> (0x0e - 0x0c)/2 = 1 -> 0xb10b
     *   +0x0a: blx r3                                   -> 0x4798
     *   +0x0c: b   +0x00           (merge @ +0x10)      -> 0xe000
     *   +0x0e: movs r0, #0                              -> 0x2000
     *   +0x10: mov r3, r0                               -> 0x4603
     *   +0x12: pop {r0, r1, r2}                         -> 0xbc07
     *   +0x14: mov lr, r2                               -> 0x4696
     *   +0x16: cmp r3, #0                               -> 0x2b00
     *   +0x18: it ne                                    -> 0xbf18
     *   +0x1a: movne r1, r3                             -> 0x4619
     *   +0x1c: mov r4, r0                               -> 0x4604
     *   +0x1e: add r7, sp, #0                           -> 0xaf00
     *   +0x20: add.w r3, r0, #0x18000                   -> 0xf500, 0x33c0
     *   +0x24: add.w r3, r3, #0x1ac                     -> 0xf503, 0x73d6
     *   +0x28: str r1, [r3]                             -> 0x6019
     *   +0x2a: ldr r2, [pc, #0x18] (lit @ +0x44)        -> Align(0x2a+4=0x2e,4)=0x2c -> (0x44-0x2c)/4 = 6 -> 0x4a06
     *   +0x2c: bx r2                                    -> 0x4710
     *   +0x2e: nop                                      -> 0xbf00
     *   +0x30: mov r4, r0          (null_root)          -> 0x4604
     *   +0x32: add r7, sp, #0                           -> 0xaf00
     *   +0x34: ldr r2, [pc, #0x10] (lit @ +0x48)        -> Align(0x34+4=0x38,4)=0x38 -> (0x48-0x38)/4 = 4 -> 0x4a04
     *   +0x36: bx r2                                    -> 0x4710
     *   +0x38..+0x3e: nop padding
     *   +0x40: shim_state_va
     *   +0x44: (view_base + 0x5828da) | 1  (non-null resume)
     *   +0x48: (view_base + 0x5828e6) | 1  (null resume)
     * ------------------------------------------------------------------------- */
    {
        struct a2_emit e = { page, A2_TRAMP_SET_ROOT_OFF };
        a2_h16(&e, 0xb1b1u);          /* +00: cbz r1, +0x30 */
        a2_h16(&e, 0xb503u);          /* +02: push {r0, r1, lr} */
        a2_h16(&e, 0x4b0eu);          /* +04: ldr r3, [pc, #0x38] -> +0x40 */
        a2_h16(&e, 0x695bu);          /* +06: ldr r3, [r3, #20] */
        a2_h16(&e, 0xb10bu);          /* +08: cbz r3, +0x0e */
        a2_h16(&e, 0x4798u);          /* +0a: blx r3 */
        a2_h16(&e, 0xe000u);          /* +0c: b +0x10 */
        a2_h16(&e, 0x2000u);          /* +0e: movs r0, #0 */
        a2_h16(&e, 0x4603u);          /* +10: mov r3, r0 */
        a2_h16(&e, 0xbc07u);          /* +12: pop {r0, r1, r2} */
        a2_h16(&e, 0x4696u);          /* +14: mov lr, r2 */
        a2_h16(&e, 0x2b00u);          /* +16: cmp r3, #0 */
        a2_h16(&e, 0xbf18u);          /* +18: it ne */
        a2_h16(&e, 0x4619u);          /* +1a: movne r1, r3 */
        a2_h16(&e, 0x4604u);          /* +1c: mov r4, r0 */
        a2_h16(&e, 0xaf00u);          /* +1e: add r7, sp, #0 */
        a2_t32(&e, 0xf500u, 0x33c0u); /* +20: add.w r3, r0, #0x18000 */
        a2_t32(&e, 0xf503u, 0x73d6u); /* +24: add.w r3, r3, #0x1ac */
        a2_h16(&e, 0x6019u);          /* +28: str r1, [r3] */
        a2_h16(&e, 0x4a06u);          /* +2a: ldr r2, [pc, #0x18] -> +0x44 */
        a2_h16(&e, 0x4710u);          /* +2c: bx r2 */
        a2_h16(&e, 0xbf00u);          /* +2e: nop */
        a2_h16(&e, 0x4604u);          /* +30: mov r4, r0 */
        a2_h16(&e, 0xaf00u);          /* +32: add r7, sp, #0 */
        a2_h16(&e, 0x4a04u);          /* +34: ldr r2, [pc, #0x10] -> +0x48 */
        a2_h16(&e, 0x4710u);          /* +36: bx r2 */
        a2_h16(&e, 0xbf00u);          /* +38: nop */
        a2_h16(&e, 0xbf00u);          /* +3a: nop */
        a2_h16(&e, 0xbf00u);          /* +3c: nop */
        a2_h16(&e, 0xbf00u);          /* +3e: nop */
        a2_w32(&e, shim_state_va);                  /* +40: ShimState* */
        a2_w32(&e, (view_base + 0x5828dau) | 1u);   /* +44: resume non-null */
        a2_w32(&e, (view_base + 0x5828e6u) | 1u);   /* +48: resume null */
    }

    /* -------------------------------------------------------------------------
     * 2. tramp_refresh @ +0x0c0 (replaces view_base + 0x582a20..0x582a2d)
     *    Calls original refresh prologue+tail via `bl orig_refresh`, then calls
     *    ShimState->after_refresh(menu).
     *
     *   +0x00: push {r0, lr}                            -> 0xb501
     *   +0x02: bl   orig_refresh (+0x18)                -> PC=+0x06, diff=+0x12 (hw=+9) -> 0xf000, 0xf809
     *   +0x06: ldr  r0, [sp, #0]                        -> 0x9800
     *   +0x08: ldr  r3, [pc, #0x24] (lit @ +0x30)       -> Align(0x0c,4)=0x0c -> (0x30-0x0c)/4 = 9 -> 0x4b09
     *   +0x0a: ldr  r3, [r3, #24]   (after_refresh)     -> 0x699b
     *   +0x0c: cbz  r3, +0x02       (done @ +0x12)      -> (0x12-0x10)/2 = 1 -> 0xb10b
     *   +0x0e: blx  r3                                  -> 0x4798
     *   +0x10: nop                                      -> 0xbf00
     *   +0x12: add  sp, #4                              -> 0xb001
     *   +0x14: pop  {pc}                                -> 0xbd00
     *   +0x16: nop                                      -> 0xbf00
     *   orig_refresh @ +0x18:
     *   +0x18: push.w {r4, r5, r6, r7, r8, sb, sl, fp, lr} -> 0xe92d, 0x4ff0
     *   +0x1c: sub  sp, #0x5c                           -> 0xb097
     *   +0x1e: add  r7, sp, #0x10                       -> 0xaf04
     *   +0x20: mov  r4, r0                              -> 0x4604
     *   +0x22: add.w r0, r7, #0x18                      -> 0xf107, 0x0018
     *   +0x26: ldr  r2, [pc, #0x0c] (lit @ +0x34)       -> Align(0x2a,4)=0x28 -> (0x34-0x28)/4 = 3 -> 0x4a03
     *   +0x28: bx   r2                                  -> 0x4710
     *   +0x2a..+0x2e: nop
     *   +0x30: shim_state_va
     *   +0x34: (view_base + 0x582a2e) | 1
     * ------------------------------------------------------------------------- */
    {
        struct a2_emit e = { page, A2_TRAMP_REFRESH_OFF };
        a2_h16(&e, 0xb501u);          /* +00: push {r0, lr} */
        a2_t32(&e, 0xf000u, 0xf809u); /* +02: bl +0x18 */
        a2_h16(&e, 0x9800u);          /* +06: ldr r0, [sp, #0] */
        a2_h16(&e, 0x4b09u);          /* +08: ldr r3, [pc, #0x24] -> +0x30 */
        a2_h16(&e, 0x699bu);          /* +0a: ldr r3, [r3, #24] */
        a2_h16(&e, 0xb10bu);          /* +0c: cbz r3, +0x12 */
        a2_h16(&e, 0x4798u);          /* +0e: blx r3 */
        a2_h16(&e, 0xbf00u);          /* +10: nop */
        a2_h16(&e, 0xb001u);          /* +12: add sp, #4 */
        a2_h16(&e, 0xbd00u);          /* +14: pop {pc} */
        a2_h16(&e, 0xbf00u);          /* +16: nop */
        a2_t32(&e, 0xe92du, 0x4ff0u); /* +18: push.w {r4..fp, lr} */
        a2_h16(&e, 0xb097u);          /* +1c: sub sp, #0x5c */
        a2_h16(&e, 0xaf04u);          /* +1e: add r7, sp, #0x10 */
        a2_h16(&e, 0x4604u);          /* +20: mov r4, r0 */
        a2_t32(&e, 0xf107u, 0x0018u); /* +22: add.w r0, r7, #0x18 */
        a2_h16(&e, 0x4a03u);          /* +26: ldr r2, [pc, #0x0c] -> +0x34 */
        a2_h16(&e, 0x4710u);          /* +28: bx r2 */
        a2_h16(&e, 0xbf00u);          /* +2a: nop */
        a2_h16(&e, 0xbf00u);          /* +2c: nop */
        a2_h16(&e, 0xbf00u);          /* +2e: nop */
        a2_w32(&e, shim_state_va);                  /* +30: ShimState* */
        a2_w32(&e, (view_base + 0x582a2eu) | 1u);   /* +34: resume refresh */
    }

    /* -------------------------------------------------------------------------
     * 3. tramp_open_item @ +0x140 (replaces view_base + 0x582fd0..0x582fd7)
     *    Calls ShimState->before_enter(r0=menu, r1=leaf). If ret >= 0, returns
     *    immediately (Mods tab handled it). If ret < 0 (or null cb), restores
     *    registers, replays displaced 8 bytes, and jumps to view_base + 0x582fd8|1.
     *
     *   +0x00: push {r0, r1, r2, lr}                    -> 0xb507
     *   +0x02: ldr  r3, [pc, #0x28] (lit @ +0x2c)       -> Align(0x06,4)=0x04 -> (0x2c-0x04)/4 = 10 -> 0x4b0a
     *   +0x04: ldr  r3, [r3, #28]   (before_enter)      -> 0x69db
     *   +0x06: cbz  r3, +0x0a       (pass @ +0x14)      -> (0x14-0x0a)/2 = 5 -> 0xb12b
     *   +0x08: blx  r3                                  -> 0x4798
     *   +0x0a: cmp  r0, #0                              -> 0x2800
     *   +0x0c: blt  +0x04           (pass @ +0x14)      -> (0x14-0x10)/2 = 2 -> 0xdb02
     *   +0x0e: add  sp, #12                             -> 0xb003
     *   +0x10: pop  {pc}                                -> 0xbd00
     *   +0x12: nop                                      -> 0xbf00
     *   pass @ +0x14:
     *   +0x14: pop  {r0, r1, r2, r3}                    -> 0xbc0f
     *   +0x16: mov  lr, r3                              -> 0x469e
     *   +0x18: push.w {r4, r5, r6, r7, r8, sb, lr}      -> 0xe92d, 0x43f0
     *   +0x1c: mov  r5, r1                              -> 0x460d
     *   +0x1e: sub  sp, #0x2c                           -> 0xb08b
     *   +0x20: ldr.w ip, [pc, #0x0c] (lit @ +0x30)      -> Align(0x24,4)=0x24 -> 0x30-0x24 = 0x0c -> 0xf8df, 0xc00c
     *   +0x24: bx   ip                                  -> 0x4760
     *   +0x26..+0x2a: nop
     *   +0x2c: shim_state_va
     *   +0x30: (view_base + 0x582fd8) | 1
     * ------------------------------------------------------------------------- */
    {
        struct a2_emit e = { page, A2_TRAMP_OPEN_ITEM_OFF };
        a2_h16(&e, 0xb507u);          /* +00: push {r0, r1, r2, lr} */
        a2_h16(&e, 0x4b0au);          /* +02: ldr r3, [pc, #0x28] -> +0x2c */
        a2_h16(&e, 0x69dbu);          /* +04: ldr r3, [r3, #28] */
        a2_h16(&e, 0xb12bu);          /* +06: cbz r3, +0x14 */
        a2_h16(&e, 0x4798u);          /* +08: blx r3 */
        a2_h16(&e, 0x2800u);          /* +0a: cmp r0, #0 */
        a2_h16(&e, 0xdb02u);          /* +0c: blt +0x14 */
        a2_h16(&e, 0xb003u);          /* +0e: add sp, #12 */
        a2_h16(&e, 0xbd00u);          /* +10: pop {pc} */
        a2_h16(&e, 0xbf00u);          /* +12: nop */
        a2_h16(&e, 0xbc0fu);          /* +14: pop {r0, r1, r2, r3} */
        a2_h16(&e, 0x469eu);          /* +16: mov lr, r3 */
        a2_t32(&e, 0xe92du, 0x43f0u); /* +18: push.w {r4..r9, lr} */
        a2_h16(&e, 0x460du);          /* +1c: mov r5, r1 */
        a2_h16(&e, 0xb08bu);          /* +1e: sub sp, #0x2c */
        a2_t32(&e, 0xf8dfu, 0xc00cu); /* +20: ldr.w ip, [pc, #0x0c] -> +0x30 */
        a2_h16(&e, 0x4760u);          /* +24: bx ip */
        a2_h16(&e, 0xbf00u);          /* +26: nop */
        a2_h16(&e, 0xbf00u);          /* +28: nop */
        a2_h16(&e, 0xbf00u);          /* +2a: nop */
        a2_w32(&e, shim_state_va);                  /* +2c: ShimState* */
        a2_w32(&e, (view_base + 0x582fd8u) | 1u);   /* +30: resume open_item */
    }
}

/* Emit one-shot PRH1 Slot 7 callback @ +0x1c0:
 * Clears hub->slots[7] (address stored at +0x18) immediately, then calls auto_boot_fn (+0x1c).
 *
 *   +0x00: push {r0, r1, r2, r3, r4, lr}            -> 0xb51f
 *   +0x02: ldr  r0, [pc, #0x14] (lit @ +0x18: &hub->slots[7]) -> Align(0x06,4)=0x04 -> (0x18-0x04)/4 = 5 -> 0x4805
 *   +0x04: movs r1, #0                              -> 0x2100
 *   +0x06: str  r1, [r0, #0]                        -> 0x6001
 *   +0x08: dmb  sy                                  -> 0xf3bf, 0x8f5f
 *   +0x0c: ldr  r3, [pc, #0x0c] (lit @ +0x1c: auto_boot_fn) -> Align(0x10,4)=0x10 -> (0x1c-0x10)/4 = 3 -> 0x4b03
 *   +0x0e: cbz  r3, +0x02       (done @ +0x14)      -> (0x14-0x12)/2 = 1 -> 0xb10b
 *   +0x10: blx  r3                                  -> 0x4798
 *   +0x12: nop                                      -> 0xbf00
 *   +0x14: pop  {r0, r1, r2, r3, r4, pc}            -> 0xbd1f
 *   +0x16: nop                                      -> 0xbf00
 *   +0x18: slot7_ptr_va
 *   +0x1c: auto_boot_fn (Thumb, bit 0 set)
 */
static void a2_build_auto_boot_oneshot(uint8_t *page, uint32_t slot7_ptr_va, uint32_t auto_boot_fn) {
    struct a2_emit e = { page, A2_TRAMP_AUTO_BOOT_OFF };
    a2_h16(&e, 0xb51fu);          /* +00: push {r0..r4, lr} */
    a2_h16(&e, 0x4805u);          /* +02: ldr r0, [pc, #0x14] -> +0x18 */
    a2_h16(&e, 0x2100u);          /* +04: movs r1, #0 */
    a2_h16(&e, 0x6001u);          /* +06: str r1, [r0, #0] */
    a2_t32(&e, 0xf3bfu, 0x8f5fu); /* +08: dmb sy */
    a2_h16(&e, 0x4b03u);          /* +0c: ldr r3, [pc, #0x0c] -> +0x1c */
    a2_h16(&e, 0xb10bu);          /* +0e: cbz r3, +0x14 */
    a2_h16(&e, 0x4798u);          /* +10: blx r3 */
    a2_h16(&e, 0xbf00u);          /* +12: nop */
    a2_h16(&e, 0xbd1fu);          /* +14: pop {r0..r4, pc} */
    a2_h16(&e, 0xbf00u);          /* +16: nop */
    a2_w32(&e, slot7_ptr_va);     /* +18: &hub->slots[7] */
    a2_w32(&e, auto_boot_fn);     /* +1c: AstraBootApi::auto_boot */
}

#endif /* ASTRA_TRAMP_H */
