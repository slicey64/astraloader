/* SPDX-License-Identifier: GPL-3.0-only */
/* Addresses for the reference place of libObj.so (0x062c0000 in reference_layout_ilce7m3.txt); the loader moves them to where it really is. */
.syntax unified
.thumb
.section .text
.balign 4
.global sw_api
.hidden sw_api
sw_api:
    .word 0x063c430c    /* pthread_create */
    .word 0x063c1d7c    /* pthread_detach */
