.syntax unified
.thumb
.section .text

/* Motion Log, ILCE-7M3 FW 4.04. Addresses for the reference bases of reference_layout_ilce7m3.txt (libObj.so 0x062c0000,
 * viewUnified2.so 0x1436c000, libInfraFsys.so 0x04c50000); the loader (RLC1) moves every .word to where the library is.
 * Same order as the enum in motion_log.c. No hooks. */
.balign 4
.global ml_api
.hidden ml_api
ml_api:
    .word 0x068a1079    /* GraphicsEngine::getInstance() */
    .word 0x068cdfb1    /* current canvas */
    .word 0x068d1fb5    /* set scissor */
    .word 0x068d20e9    /* begin scene */
    .word 0x068d211f    /* end scene */
    .word 0x06ad2345    /* GraphicsContext3DOGL::fillRect */
    .word 0x063c430c    /* pthread_create */
    .word 0x063c1d7c    /* pthread_detach */
    .word 0x14659db3    /* WrapperSettingUtil::isMovieRecording(0) */
    .word 0x04c6bfe5    /* Fsys_Open(path, &handle, flags): 1 = read, 6 = write a new file; 0 = ok */
    .word 0x04c68811    /* Fsys_Write(handle, bytes, length): bytes written */
    .word 0x04c683e9    /* Fsys_Close(handle) */
    .word 0x04c69ecd    /* Fsys_Mkdir(path) */
    .word 0x04c694d9    /* Fsys_FindFirst(pattern, 0x80, buffer): 0 = found, 2 = nothing (more) */
    .word 0x04c69695    /* Fsys_FindNext(buffer) */
    .word 0x04c67dd1    /* Fsys_GetMountDrives(): bit 0 = drive A */
    /* data */
    .word 0x04cf99b8    /* Fsys: 26 pointers to the records of the drives; +0x954 = name of the device */
    .word 0x075b3430    /* one byte: full repaints still wanted */
    .word 0x075e89e0    /* write end of the pipe Sony's UI loop sleeps on */
    .word 0x14df1dd4    /* CmnForUseMultipleViewStatus: the status word */

/* Ends the "$d" region so that the packer relocates every word above. */
.balign 4
.global ml_tramp_end
.hidden ml_tramp_end
.thumb_func
ml_tramp_end:
    bx lr
    .balign 4

.section .note.GNU-stack,"",%progbits
