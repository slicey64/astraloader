.syntax unified
.thumb
.section .text
.balign 4

/* Save the interrupted call's arguments, scratch registers and flags before
 * consulting the gate. The loader has replaced exactly 12 bytes here. */
.global astra_input_entry
.hidden astra_input_entry
.type astra_input_entry,%function
.thumb_func
astra_input_entry:
    push.w {r0-r12,lr}
    mrs r12, apsr
    push.w {r3,r12}
    bl astra_input
    cmp r0,#0
    beq 1f
    pop.w {r3,r12}
    msr APSR_nzcvqg,r12
    pop.w {r0-r12,lr}
4:
    push {r4,r5,r7,lr}
    sub sp,#16
    mov r5,r1
    add r7,sp,#16
    mov r4,r2
    ldr r1,[r1,#32]
    .balign 4
    ldr.w pc,[pc,#0]
.global astra_input_resume
.hidden astra_input_resume
astra_input_resume:
    .word 0x06b43c89
1:
    pop.w {r3,r12}
    msr APSR_nzcvqg,r12
    pop.w {r0-r12,lr}
    bx lr
.size astra_input_entry,.-astra_input_entry
.global astra_input_original
.hidden astra_input_original
.type astra_input_original,%function
.thumb_func
astra_input_original:
    b.w 4b
.size astra_input_original,.-astra_input_original

/* WidgetSystem::render at +0x805842 is halfword aligned. The SMOD
 * record uses a #8 PC-relative load with a word at target+10. On the skip
 * path, build the original stack frame before entering +0x805886. */
.balign 4
.global astra_widget_entry
.hidden astra_widget_entry
.type astra_widget_entry,%function
.thumb_func
astra_widget_entry:
    push.w {r0-r12,lr}
    mrs r12,apsr
    push.w {r3,r12}
    bl astra_should_skip
    cmp r0,#0
    bne 2f
    pop.w {r3,r12}
    msr APSR_nzcvqg,r12
    pop.w {r0-r12,lr}
    push {r4,r5,r7,lr}
    sub sp,#8
    add r7,sp,#0
    mov r4,r0
    mov r1,r7
    add.w r0,r0,#0x20
    .balign 4
    ldr.w pc,[pc,#0]
.global astra_widget_resume
.hidden astra_widget_resume
astra_widget_resume:
3:
    .word 0x06ac5851
    .word 0x06ac5887
2:
    pop.w {r3,r12}
    msr APSR_nzcvqg,r12
    pop.w {r0-r12,lr}
    push {r4,r5,r7,lr}
    sub sp,#8
    add r7,sp,#0
    mov r4,r0
    mov.w r5,#0
    .balign 4
    ldr.w pc,3b+4
.size astra_widget_entry,.-astra_widget_entry

.balign 4
.global astra_obj_api
.hidden astra_obj_api
astra_obj_api:
    .word 0x068a1079 /* sys_getInstance */
    .word 0x068a1427 /* postRender */
    .word 0x068cdfb1 /* get_canvas */
    .word 0x068d1fb5 /* set_scissor */
    .word 0x068d20e9 /* begin_scene */
    .word 0x068d211f /* end_scene */
    .word 0x06ad2345 /* fillRect */
    .word 0x068a1321 /* full redraw */
    .word 0x068d4ca9 /* pending redraw routine */
    .word 0x06b25225 /* EventManager UI-thread pipe wakeup (libObj +0x865224|1) */
    .word 0x06bb9053 /* [10] UpmWrapper::GenerateId (libObj +0x8f9052|1) */
    .word 0x06bb903d /* [11] UpmWrapper::ReleaseId (libObj +0x8f903c|1) */
    .word 0x06bb9011 /* [12] UpmWrapper::SetDisableAutoPowerOff (libObj +0x8f9010|1) */
    .word 0x06bb8fe5 /* [13] UpmWrapper::ClearDisableAutoPowerOff (libObj +0x8f8fe4|1) */
.global astra_view_api
.hidden astra_view_api
astra_view_api:
    .word 0x14659db3 /* [0] viewUnified2 isMovieRecording */
    .word 0x1465ac15 /* [1] viewUnified2 isMovieMode */
    .word 0x1465b585 /* [2] viewUnified2 isPlaybackOpen */
    .word 0x1465203d /* [3] CmnViewModelWrpCameraShutter::getShutterSpeed */
    .word 0x1465208d /* [4] CmnViewModelWrpCameraShutter::getShutterSpeedDenom */
    .word 0x14638f9d /* [5] CmnViewModelWrpCameraExposureBias::getExposureBias */
    .word 0x147c2639 /* [6] Aperture::getValueFromDataService */
    .word 0x144cd951 /* [7] CmnViewProcessDataMgr::getInstance */
    .word 0x144c9230 /* [8] PLT ParamList::ParamList(uint) (ARM) */
    .word 0x144c8b30 /* [9] PLT ParamList::~ParamList() (ARM) */
    .word 0x144c9ff0 /* [10] PLT CmnViewModelIfWrapper::getModelInfo (ARM) */
    .word 0x144cd815 /* [11] ParamList::findInt(uint) (Thumb) */
    .word 0x144c467c /* [12] PLT operator new(uint) (ARM) */
    .word 0x144cd7cd /* [13] Param<int>::Param(int) (Thumb) */
    .word 0x144c87b8 /* [14] PLT ParamList::add(ulong, ParamBase*) (ARM) */
    .word 0x1465efcd /* [15] getMenuExistenceStatus */
.global astra_shim_slot
.hidden astra_shim_slot
astra_shim_slot:
    .word 0x05662800 /* A7 III reference shim cave, RLC1 libtestcmd */
.section .note.GNU-stack,"",%progbits
