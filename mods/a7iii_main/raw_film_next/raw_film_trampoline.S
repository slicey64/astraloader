.syntax unified
.thumb
.section .text

/* SMOD v2 lifecycle entries (--on, --off): r0 = on, r4 = the loader's record of this mod (mod_common/mod_shown.h). */
.balign 4
.global rf_life
.thumb_func
rf_life:
    mov r1, r4
    b.w rf_on
.balign 4
.global rf_life_off
.thumb_func
rf_life_off:
    mov r1, r4
    b.w rf_off

/* RAW Film, ILCE-7M3 FW 4.04. No hooks: only addresses of Sony's own functions, written for the reference bases of
 * reference_layout_ilce7m3.txt (libObj.so 0x062c0000, libInfraFsys.so 0x04c50000, viewUnified2.so 0x1436c000); the loader (RLC1) moves every .word to
 * where the library is. libObj.so: enum A_* in raw_film.c, same order. */
.balign 4
.global rf_api
.hidden rf_api
rf_api:
    .word 0x063c0a54    /* operator new */
    .word 0x06b229dd    /* Event::Event(ulong id, uchar type, uchar dest) */
    .word 0x06b23f89    /* EventManager::push(Event*, bool) */
    .word 0x075e88b8    /* EventManager* slot */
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
    .word 0x063c58fc    /* Fsys_Open(path, handle*, mode): 0 = done. mode 1 read, 2 write, 4 create (an old file is opened at its start), 0x22 as a second recording */
    .word 0x063c325c    /* Fsys_Write(handle, from, bytes): bytes written, below 0 = error */
    .word 0x063c3f58    /* Fsys_Close(handle): 0 = done */
    .word 0x063c1df8    /* Fsys_GetDriveLetter(device): 'A'..'Z' */
    .word 0x063c6244    /* mcmn_dmm_alloc(unit, 0, handle*): 0 = reserved */
    .word 0x063c5068    /* mcmn_dmm_getextent(handle, 0, {address, bytes}*) */
    .word 0x063c0ac8    /* mcmn_dmm_free(handle) */
    .word 0x063c4c88    /* Fsys_Mkdir(path): 0 = done, 0x80000022 = there already */
    .word 0x063c57ac    /* mcmn_buf_SetDirectFileArea(bytes, unit, {address, bytes}*, pieces, uint32_t *at, uint32_t *bytes): 0 = "at" stands for these physical pieces, one after the other */
    .word 0x063c0248    /* mcmn_buf_ClearDirectFileArea(at) */
    .word 0x063c0f8c    /* Fsys_GetFreeSpace(letter, uint32_t[10]): 0 = done, [1] free clusters [2] of them in blocks that are free as a whole [3] bytes in a sector [4] sectors in a cluster */

/* libInfraFsys.so */
.balign 4
.global rf_fs_api
.hidden rf_fs_api
rf_fs_api:
    .word 0x04c74e41    /* fsysDep_TryLockDevice(number): 0 = got it */
    .word 0x04c74dfd    /* fsysDep_UnlockDevice(number) */
    .word 0x04c66a71    /* fsys_GetDeviceMutexId(device): "/dev/mmcb" 3, "/dev/mmca" 2 */

/* viewUnified2.so */
.balign 4
.global rf_vu_api
.hidden rf_vu_api
rf_vu_api:
    .word 0x14659db3    /* WrapperSettingUtil::isMovieRecording(ViewBaseProduct*) */
    .word 0x14c54c88    /* pointer to Sony's word for what lies over the live picture (as in button_keys) */

/* Ends the "$d" region so that the packer relocates every word above. */
.balign 4
.global rf_tramp_end
.hidden rf_tramp_end
.thumb_func
rf_tramp_end:
    bx lr
    .balign 4

.section .note.GNU-stack,"",%progbits
