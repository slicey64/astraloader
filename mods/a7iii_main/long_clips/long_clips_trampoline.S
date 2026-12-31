.syntax unified
.thumb
.section .text

/* Long Clips, ILCE-7M3 FW 4.04. libmpr.so at 0x075ef000 (reference_layout_ilce7m3.txt); the loader (RLC1) moves every .word.
 *
 * libmpr.so +0x504418, 12 bytes as in the 4.04 file:
 *   2d e9 f0 47  push.w {r4-r8, sb, sl, lr}
 *   4f f4 61 63  mov.w  r3, #0xe10
 *   5f fa 81 f8  uxtb.w r8, r1
 * r0 = the checker, r1 = hour | minute << 8 | second << 16 */
.balign 4
.global lc_hook
.hidden lc_hook
.thumb_func
lc_hook:
    push {r0, r2, r3, r4, r12, lr}
    mov r0, r1
    bl lc_swap
    mov r1, r0
    pop {r0, r2, r3, r4, r12, lr}
    push.w {r4-r8, sb, sl, lr}
    mov.w r3, #0xe10
    uxtb.w r8, r1
    ldr.w pc, lc_back
.balign 4
.global lc_back
.hidden lc_back
lc_back:
    .word 0x07af3425
.global lc_api
.hidden lc_api
lc_api:
    .word 0x07af3419    /* set_limit(checker, hour | minute << 8 | second << 16) */
    .word 0x07ff58a0    /* class table of MovieRecEtcRecLimitCheckMgr */
    .word 0x0825c3d4    /* pointer to the recorder that is made at start-up */

/* Ends the "$d" region so that the packer relocates every word above. */
.balign 4
.global lc_tramp_end
.hidden lc_tramp_end
.thumb_func
lc_tramp_end:
    bx lr
    .balign 4

.section .note.GNU-stack,"",%progbits
