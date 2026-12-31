/* SPDX-License-Identifier: GPL-3.0-only */
/* eye_core.S - the piece of code that runs in the camera core (av-cam 4.04), written by us. build_video_eye.py assembles it, puts in
 * the two jumps and writes it into eye_core.h.
 *
 * Sony's movie focus builder (0x638429a0) comes here from 0x6384354c instead of doing "ldrb.w r0,[sl,#0xd1]". At that point
 *   sl = Sony's focus tuning table        r7 = the face in the 640 x 428 focus frame, [r7] = x0 y0 x1 y1
 *   fp, r3 = its width and height         sb, r8 = is eye A, eye B valid
 *   [sp+0x48], [sp+0x50] = x,y of eye A and B in the same frame       [sp+0x28] = 1 or 2: the head lies on its side in the picture
 * and Sony goes on at 0x63843656 with: sl = width, fp = height, [sp+0x88] = centre. Free here: r0 r1 r2 (r3 is needed on Sony's way).
 *
 * Our two words lie behind this code, at 0x635c65c0: the wish (1 = eye A, 2 = eye B, +8 = small area), written by the mod, and the mark
 * (which eye was taken), written here. Without a wish, or when that eye is not valid just now, Sony's own way: her own instruction.
 * Sony's tables are only read: the core saves many of them when it shuts down, so a change there could outlive the battery. */
    .syntax unified
    .thumb
    .text
    movw    r2, #0x65c0
    movt    r2, #0x635c
    ldr     r0, [r2]
    ands    r1, r0, #3
    beq     sony
    cmp     r1, #2
    bhi     sony
    beq     eye_b
    cmp.w   sb, #0
    beq     sony
    str     r1, [r2, #4]
    ldrd    r1, r2, [sp, #0x48]
    b       take
eye_b:
    cmp.w   r8, #0
    beq     sony
    str     r1, [r2, #4]
    ldrd    r1, r2, [sp, #0x50]
take:
    strd    r1, r2, [sp, #0x88]
    ldr     r1, [sp, #0x28]             /* r1 = the face along the line of the eyes in x (upright) or in y (on its side) */
    subs    r1, #1
    lsls    r2, r0, #28                 /* N = bit 3: small */
    bmi     small
    /* normal: a third along the eyes, a fifth across, at least 42 x 33 */
    movs    r0, #85
    movs    r2, #51
    cmp     r1, #1
    itt     ls
    movls   r0, #51
    movls   r2, #85
    mul     r0, fp, r0
    mul     r2, r3, r2
    lsrs    r0, r0, #8
    lsrs    r2, r2, #8
    cmp     r0, #42
    it      lo
    movlo   r0, #42
    cmp     r2, #33
    it      lo
    movlo   r2, #33
    b       done
small:
    /* small: Sony's size for photos, a quarter and an eighth, but not below Sony's own Flexible Spot S, 28 x 22 */
    cmp     r1, #1
    itete   hi
    lsrhi.w r0, fp, #2
    lsrls.w r0, fp, #3
    lsrhi.w r2, r3, #3
    lsrls.w r2, r3, #2
    cmp     r0, #28
    it      lo
    movlo   r0, #28
    cmp     r2, #22
    it      lo
    movlo   r2, #22
done:
    mov     sl, r0
    mov     fp, r2
    .short  0xde01, 0xde01              /* b.w 0x63843656 */
sony:
    ldrb.w  r0, [sl, #0xd1]             /* Sony's instruction that the jump stands on */
    .short  0xde02, 0xde02              /* b.w 0x63843550 */
    .balign 4, 0
