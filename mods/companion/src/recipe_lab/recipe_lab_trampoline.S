.syntax unified
.thumb
.section .text

/* ILCE-7M3 (FW 4.04) libObj.so EventManager::push trampoline.
 * Reference base of libObj.so in reference_layout_ilce7m3.txt: 0x062c0000
 * EventManager::push offset: +0x00863f88 -> ref VA 0x06b23f88
 * First 12 bytes (verified in ILCE-7M3 4.04 libObj.so):
 *   2d e9 f0 41  push.w {r4, r5, r6, r7, r8, lr}
 *   84 b0        sub    sp, #16
 *   04 46        mov    r4, r0
 *   02 af        add    r7, sp, #8
 *   08 46        mov    r0, r1
 * Resume at +12 | 1 = 0x06b23f95 (relocated by RLC1 against libObj.so).
 */
.balign 4
.global rl_original_event_push
.hidden rl_original_event_push
.thumb_func
rl_original_event_push:
    push.w {r4, r5, r6, r7, r8, lr}
    sub sp, #16
    mov r4, r0
    add r7, sp, #8
    mov r0, r1
    ldr.w pc, [pc, #0]
.global rl_resume_event_push
.hidden rl_resume_event_push
rl_resume_event_push:
    .word 0x06b23f95

/* viewUnified2.so (ref base 0x1436c000) API table, relocated by RLC1 at load time. */
.balign 4
.global rl_vu_api
.hidden rl_vu_api
rl_vu_api:
    .word 0x144c467c    /* +0x15867c ARM PLT _Znwj */
    .word 0x144c9230    /* +0x15d230 ARM PLT ParamList::ParamList(int) */
    .word 0x144c87b8    /* +0x15c7b8 ARM PLT ParamList::add(ulong, ParamBase*) */
    .word 0x144c6a58    /* +0x15aa58 ARM PLT CmnViewModelIfWrapper::requestModelExecute */
    .word 0x144cd7cd    /* +0x1617cd Thumb   ParamInt::ParamInt(int) */
    .word 0x144cd951    /* +0x161951 Thumb   getModelSingleton() */
    .word 0x149abc55    /* +0x63fc55 rodata  "@M00B" */

/* libObj.so (ILCE-7M3 4.04, ref base 0x062c0000) GPU / GraphicsEngine API table, relocated by RLC1. */
.balign 4
.global rl_obj_api
.hidden rl_obj_api
rl_obj_api:
    .word 0x068a1079
    .word 0x068a1427
    .word 0x068cdfb1
    .word 0x068d1fb5
    .word 0x068d20e9
    .word 0x068d211f
    .word 0x06ad2345

    .word 0x068d4ca9    /* verified pending redraw */
    .word 0x06b25225    /* verified UI pipe wake */
    .word 0x1465b585    /* isPlaybackOpen, viewUnified2 */
    .word 0x06bb9053    /* UpmWrapper::GenerateId */
    .word 0x06bb903d    /* ReleaseId */
    .word 0x06bb9011    /* SetDisableAutoPowerOff */
    .word 0x06bb8fe5    /* ClearDisableAutoPowerOff */
    .word 0x1465efcd    /* stock Menu existence */

/* Ends the literal's "$d" mapping-symbol region so RLC1 relocates all 8 words above. */
.balign 4
.global rl_trampoline_end
.hidden rl_trampoline_end
.thumb_func
rl_trampoline_end:
    bx lr
    .balign 4

.section .note.GNU-stack,"",%progbits
