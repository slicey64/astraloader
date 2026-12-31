/* SPDX-License-Identifier: GPL-3.0-only */
/* lab_kit.S - lifecycle entry and address table of the mods on lab_kit.h. The mods change no Sony code: no hooks. */
#include "lab_kit_table.h"
.syntax unified
.thumb
.section .text

/* SMOD v2 lifecycle (--on and --off): r0 = on, r4 = the loader's record of this mod. */
.balign 4
.global kit_life
.thumb_func
kit_life:
    mov r1, r4
    b.w kit_start

/* The compiler calls these by itself. */
.global memset
.hidden memset
.thumb_func
memset:
    mov r3, r0
    add r2, r3
1:  cmp r3, r2
    it eq
    bxeq lr
    strb r1, [r3], #1
    b 1b
.global memcpy
.hidden memcpy
.thumb_func
memcpy:
    push {r0, lr}
    add r2, r1
1:  cmp r1, r2
    it eq
    popeq {r0, pc}
    ldrb r3, [r1], #1
    strb r3, [r0], #1
    b 1b

.balign 4
.global kit_api
.hidden kit_api
kit_api:                        /* enum A_* in lab_kit.h: the same list */
#define W(name, at) .word at ;
    KIT_TABLE(W, W)

/* Ends the "$d" region so that the packer relocates every word above. */
.balign 4
.global kit_tramp_end
.hidden kit_tramp_end
.thumb_func
kit_tramp_end:
    bx lr
    .balign 4

.section .note.GNU-stack,"",%progbits
