.syntax unified
.thumb
.section .text

/* SMOD v2 lifecycle entry (--on): r0 = on, r4 = the loader's record of this mod (mod_common/mod_shown.h). */
.balign 4
.global pc_life
.thumb_func
pc_life:
    mov r1, r4
    b.w pc_on

/* Pre-Capture, ILCE-7M3 FW 4.04. Library addresses are written for the reference bases of reference_layout_ilce7m3.txt
 * (libObj.so 0x062c0000, viewUnified2.so 0x1436c000); the loader (RLC1) moves every .word to where the library is. */

/* Four places in the camera object's handler for a running burst (SeqStillCap, libObj +0xa74c2c), where it tells the
 * recorder about a photo. The same three instructions everywhere, 12 bytes (checked in the 4.04 file):
 *   movw  r1, #command
 *   add.w r2, r7, #0xa4          the message
 *   blx   ObjPin::Send           r0 = the pin (the way to the recorder), answer in r0
 * r4 = the burst (sequence object), r5 = the core's report, r6 = the camera object. pc_on_send does the call, or not. */
.macro SEND_HOOK name, cmd, kind, back
.balign 4
.global \name
.hidden \name
.thumb_func
\name:
    movw r1, #\cmd
    movt r1, #\kind
    bl pc_sent
    ldr.w pc, \name\()_back
.balign 4
\name\()_back:
    .word \back
.endm

    SEND_HOOK pc_hook_exposed,   0x1003, 0, 0x06d351c5   /* libObj +0xa751b8 */
    SEND_HOOK pc_hook_developed, 0x1003, 1, 0x06d35415   /* libObj +0xa75408 */
    SEND_HOOK pc_hook_finished,  0x1002, 2, 0x06d35b2f   /* libObj +0xa75b22 */
    SEND_HOOK pc_hook_end,       0x1003, 3, 0x06d35e41   /* libObj +0xa75e34 */

.balign 4
.thumb_func
pc_sent:
    add.w r2, r7, #0xa4
    mov r3, r4
    push {r5, r6, r7, lr}         /* arguments 5 and 6 = r5, r6 */
    bl pc_on_send
    add sp, #8
    pop {r7, pc}

/* Hook inside EventManager::push(Event*, bool), libObj +0x863fc8, 12 bytes (checked in the 4.04 file). It is the call that
 * puts the event into the queue, 28 bytes after Shot Lab's hook, so both can be on:
 *   23 68        ldr   r3, [r4]
 *   29 46        mov   r1, r5
 *   53 f8 28 00  ldr.w r0, [r3, r8, lsl #2]
 *   fe f7 7f fb  bl    0x8626d2
 * r5 = the event (id at +4). The queue lock is held. */
.balign 4
.global pc_hook_event
.hidden pc_hook_event
.thumb_func
pc_hook_event:
    push {r0-r3, r12, lr}
    mov r0, r5
    bl pc_on_event
    pop {r0-r3, r12, lr}
    ldr r3, [r4]
    mov r1, r5
    ldr.w r0, [r3, r8, lsl #2]
    ldr.w r12, pc_event_call
    blx r12
    ldr.w pc, pc_event_back
.balign 4
pc_event_call:
    .word 0x06b226d3
pc_event_back:
    .word 0x06b23fd5

/* libObj.so: enum A_* in pre_capture.c, same order. */
.balign 4
.global pc_api
.hidden pc_api
pc_api:
    .word 0x06b229dd    /* Event::Event(ulong id, uchar type, uchar dest) */
    .word 0x06b23f89    /* EventManager::push(Event*, bool) */
    .word 0x075e88b8    /* EventManager* slot */
    .word 0x063c0a54    /* operator new */
    .word 0x0666c55f    /* object handle by number (8 = camera) */
    .word 0x063c303c    /* MWF::ObjMsg(uint, uint) */
    .word 0x063c2838    /* ~ObjMsg() */
    .word 0x063c4e18    /* ObjMsg::AddParam(uint, const Param&) */
    .word 0x063c3b94    /* ParamStd<int>(int) */
    .word 0x063c2190    /* ~ParamStd<int>() */
    .word 0x063c0a98    /* ObjIf::IssueCommandAsync(void*, ObjMsg*) */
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
    .word 0x075b3430    /* the counter both of them use, one byte */
    .word 0x063d4445    /* InputService::reloadTimer_MSS_UI(): winds up the sleep timer */
    .word 0x06cbc92d    /* Sony's camera object */
    .word 0x06d55b85    /* CapWaiMgr: photo number so-and-so is over (what Sony calls when a file is written) */
    .word 0x063c3688    /* ObjPin::Send(uint, ObjMsg*) */
    .word 0x063c5008    /* ObjMsg(const ObjMsg&) */
    .word 0x063c3194    /* ObjMsg::GetParam(uint, type) */
    .word 0x063c023c    /* Struct::GetValue() */
    .word 0x063c53a0    /* DmmAccess::DmmFree(ushort) */
    .word 0x06ce4b21    /* Sony's store of camera settings ("CamSetParams") */
    .word 0x06cf9365    /* read one of them (store, number, out): 0 = it is there */

/* viewUnified2.so: enum V_* in pre_capture.c. */
.balign 4
.global pc_vu_api
.hidden pc_vu_api
pc_vu_api:
    .word 0x1473c429    /* CmnViewModelWrpCameraDrive::getDriveModeActVal() */
    .word 0x144c9230    /* list of values(0) */
    .word 0x144c8b30    /* ~list of values() */
    .word 0x144c9ff0    /* getModelInfo(model name, information, list, 0) */
    .word 0x144c521c    /* CmnModelAndTreeId::getInstance() */
    .word 0x144cb258    /* getCurrentStillRecModelId(): the name of the model for still pictures */
    .word 0x144cd815    /* find an int in the list: the value is at +0x10 */
    .word 0x1465b965    /* WrapperSettingUtil::doesPrimayMediaCardExist(0): is there a card in the slot the camera writes to? */

/* Ends the "$d" region so that the packer relocates every word above. */
.balign 4
.global pc_tramp_end
.hidden pc_tramp_end
.thumb_func
pc_tramp_end:
    bx lr
    .balign 4

.section .note.GNU-stack,"",%progbits
