/* SPDX-License-Identifier: GPL-3.0-only */
.syntax unified
.thumb
.section .text

/* Button mods, ILCE-7M3 FW 4.04. Library addresses are written for the reference bases of reference_layout_ilce7m3.txt; the loader
 * (RLC1) moves every .word to where the library is: libObj.so 0x062c0000, viewUnified2.so 0x1436c000.
 * No hooks: these mods change no Sony code. */

/* SMOD v2 lifecycle entry (--on and --off): r0 = on, r4 = the loader's record of this mod, r5 = the loader's interface for mods
 * that drive other mods (src/loader_big; the author's loader leaves something else in r5, so bk_start takes nothing on trust). */
.balign 4
.global bk_life
.thumb_func
bk_life:
    mov r1, r4
    mov r2, r5
    b.w bk_start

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
.global bk_api
.hidden bk_api
bk_api:                 /* enum A_* in button_keys.c, same order; functions first */
    .word 0x06b229dd    /* Event::Event(ulong id, uchar type, uchar dest) */
    .word 0x06b23f89    /* EventManager::push(Event*, bool) */
    .word 0x063c0a54    /* operator new */
    .word 0x063c430c    /* pthread_create */
    .word 0x063c1d7c    /* pthread_detach */
    .word 0x068a1079    /* GraphicsEngine::getInstance() */
    .word 0x068a1427    /* GraphicsEngine::postRender() (checked, never called) */
    .word 0x068cdfb1    /* current canvas */
    .word 0x068d1fb5    /* set scissor */
    .word 0x068d20e9    /* begin scene */
    .word 0x068d211f    /* end scene */
    .word 0x06ad2345    /* GraphicsContext3DOGL::fillRect */
    .word 0x068d4ca9    /* "is a full repaint wanted" (checked, never called) */
    .word 0x068d4cc1    /* "one full repaint done" (checked, never called) */
    .word 0x06b44341    /* inside InfraInput::GetEventStatus: how it looks a button up (checked, never called) */
    .word 0x1465efcd    /* CmnForUseMultipleViewStatus::getMenuExistenceStatus() (checked: it uses the word below) */
    .word 0x1474951d    /* CmnViewModelWrpStlRecCapture::captureStatus(): 0 = no photo is being taken */
    .word 0x1465be29    /* WrapperSettingUtil::getCustomKeyBackupVal(int photo setting, int movie setting) */
    .word 0x075e88b8    /* EventManager* */
    .word 0x075b3430    /* the counter of wanted full repaints, one byte */
    .word 0x075e8d04    /* InfraInput* */
    .word 0x14c54c88    /* pointer to Sony's word for what lies over the live view */

/* Ends the "$d" region so that the packer relocates every word above. */
.balign 4
.global bk_tramp_end
.hidden bk_tramp_end
.thumb_func
bk_tramp_end:
    bx lr
    .balign 4

.section .note.GNU-stack,"",%progbits
