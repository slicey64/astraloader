/*
 * full_repaint.h - wipe off the screen what a mod has stopped drawing (SMOD v2, ILCE-7M3 FW 4.04).
 *
 * Sony's UI keeps its offscreen buffer from frame to frame and repaints only the parts that changed. What a mod drew in the
 * postRender callback therefore stays there after its last frame, until something repaints that place: the red frame after
 * REC stop (issue #12), pieces of a banner after the lock. Sony's own way to ask for the whole screen is one byte, the
 * full repaints still to do (libObj +0x12f3430): GraphicsEngine::render (+0x5e8490) looks at it when it starts (+0x614ca8),
 * repaints everything and counts it down (+0x614cc0). Asked for inside a render it holds for the next one, where the
 * GraphicsEngine redraw request (+0x5e1320) would be wiped at the end of the running render.
 *
 * `api` = three words in the mod's relocated table: 0x068d4ca9, 0x068d4cc1 (the two functions, only compared, never
 * called), 0x075b3430 (the byte).
 */
#ifndef FULL_REPAINT_H
#define FULL_REPAINT_H

#include <stdint.h>

/* Both functions whole, with their last word, the distance to the byte: a match proves that api[2] is the one they use. */
static const uint8_t FRP_FP[2][24] = {
    { 0x04, 0x4b, 0x80, 0xb5, 0x7b, 0x44, 0x00, 0xaf, 0x18, 0x78, 0x00, 0x38,
      0x18, 0xbf, 0x01, 0x20, 0x80, 0xbd, 0x00, 0xbf, 0x80, 0xe7, 0xcd, 0x00 },
    { 0x04, 0x4b, 0x80, 0xb5, 0x7b, 0x44, 0x00, 0xaf, 0x1a, 0x78, 0x0a, 0xb1,
      0x01, 0x3a, 0x1a, 0x70, 0x80, 0xbd, 0x00, 0xbf, 0x68, 0xe7, 0xcd, 0x00 } };

/* 1 = this firmware's functions are the known ones. Without it full_repaint() must not be called. */
static uint32_t full_repaint_ok(const uint32_t *api)
{
    for (int f = 0; f < 2; f++) {
        const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)(api[f] & ~1u);
        for (int i = 0; i < 24; i++)
            if (p[i] != FRP_FP[f][i]) return 0u;
    }
    return 1u;
}

/* One full repaint at the next render. If Sony has already asked for one, that one does it: the count is never raised. */
static void full_repaint(const uint32_t *api)
{
    volatile uint8_t *todo = (volatile uint8_t *)(uintptr_t)api[2];
    __sync_synchronize();       /* first the mod stops drawing, then the screen is wiped */
    if (!*todo) *todo = 1u;
}

#endif /* FULL_REPAINT_H */
