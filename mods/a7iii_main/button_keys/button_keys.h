/* SPDX-License-Identifier: GPL-3.0-only */
/* button_keys.h - the numbers that button_keys.c, build_button_keys.py, the test and the setup tool on the Mac share. */
#ifndef BUTTON_KEYS_H
#define BUTTON_KEYS_H

/* What a button can do: number, name in the code, line on the MODS page (17 characters at most). The number is the flat place in
 * the radio list, which our loader writes into option byte 0; row 1 is number 0. Six lines at most go into one SMNU item, so
 * the list is split into BK_ITEMS. The author's loader knows no radio list and shows one line per item, each with a byte of its
 * own: there only item 0 counts, and it holds what works without our loader's interface. */
#define BK_CHOICES(X) \
    X(0,  OFF,       "Off") \
    X(1,  FAV,       "Favourite looks") \
    X(2,  LOOK,      "Film look next") \
    X(3,  RECIPE,    "Recipe next") \
    X(4,  FC,        "False Color") \
    X(5,  GUIDES,    "Guides") \
    X(6,  LOOK_BACK, "Film look back") \
    X(7,  BRAND,     "Recipe brand") \
    X(8,  CURVE,     "Curve (S-Log3)") \
    X(9,  GRID,      "Grid") \
    X(10, FRAME,     "Frame Lab") \
    X(11, EXPO,      "Expo Lab") \
    X(12, FOCUS,     "Focus Lab") \
    X(13, SHOT,      "Shot Lab mode") \
    X(14, PRE,       "Pre-Capture") \
    X(15, MULTI,     "Multi Shot")
#define BK_ITEMS(X) \
    X(0, 6, "This button does") \
    X(1, 6, "Needs new loader") \
    X(2, 4, "Needs new loader")

/* The favourite looks: one block of 28 bytes in the code of each .mod, which a tool on the Mac may overwrite in place:
 *   +0 "BKF1"   +4 how many (0..12)   +5 version, 1   +6 0, 0   +8 twelve places of Film Sims 3D, 1..56   +20 eight zero bytes
 * The code checksum at +48 of the file (FNV-1a over the code_size bytes behind the 68-byte header; this mod has no hooks) covers
 * it and has to be computed again. The checksum of the menu table is another one: FNV-1a over "SMNU" up to itself, at the end of
 * the file. The start value is byte 1 of the first item in it. The flags at +8 are in no checksum; 8 = switch on by itself. */
#define BK_FAV_VERSION 1
#define BK_FAV_MAX     12

/* A place for four overlays and a few shared words, in the part of our second hub page (cinema_common/lab_hub.h) that nobody
 * uses. The dispatcher finds its table from its own address, so a copy of it at +0x940 serves the nine words from +0x904; it
 * hangs in that page's first word (prev_cb), which was always 0. Permanent, like the page. */
#define BK_TAB_WORDS   0x904u        /* word 0..3: Button C1, C2, C3, Trash */
#define BK_TAB_N       9u
#define BK_TAB_CODE    0x940u
#define BK_TAB_SHARED  0x960u
#define BK_TAB_MAGIC   0x31534b42u
struct bk_shared {
    unsigned magic;
    unsigned busy, busy_ms;          /* the button that is at work (1..4), and since when */
    unsigned shown;                  /* the button whose message stands on the screen */
    unsigned look, recipe, palette, guide;       /* the last ones, for "on again as it was" */
};
#endif
