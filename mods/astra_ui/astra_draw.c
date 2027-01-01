/* AstraUI Swiss-Minimalist Cinema renderer using Sony's fillRect primitive.
 * - Unified 3-scale native 1:1 DIN Alternate Bold RLE typography (astra_font.h)
 * - Full-palette themes for the Main Menu
 * - Mode-aware 3:2 Photo / 16:9 Video / Open Gate Live View with live histogram & EV scale
 * - Hard <= 1900 fillRect cap. */
#include "astra_ui.h"
#include "astra_font.h"
#include "astra_telemetry.h"
#include "astra_usb_title.h"
#include "../ui_test_common/pr_hub.h"
#include "../cinema_common/astra_mbox.h"

#define ASTRA_CMD_LIMIT 1900u

enum { F_XS = 0, F_MD = 1, F_LG = 2 };

struct painter {
    void *canvas;
    astra_fill_fn fill;
    unsigned commands;
    unsigned overflow;
};

/* Live View & Fn overlay surface colors */
static const struct astra_color hud_strips[4] = {
    {8, 10, 14, 150}, {8, 10, 14, 195}, {8, 10, 14, 232}, {8, 10, 14, 255}
};
static const struct astra_color c_edge        = {30, 35, 45, 255};
static const struct astra_color c_drawer      = {10, 12, 17, 238};
static const struct astra_color c_drawer_line = {40, 47, 60, 255};
static const struct astra_color c_cell        = {21, 25, 34, 242};
static const struct astra_color c_white       = {246, 248, 252, 255};
static const struct astra_color c_soft        = {210, 216, 226, 255};
static const struct astra_color c_label       = {138, 148, 164, 255};
static const struct astra_color c_muted       = {90, 98, 114, 255};
static const struct astra_color c_red         = {232, 58, 54, 255};
static const struct astra_color c_green       = {34, 197, 94, 255};
static const struct astra_color c_amber       = {245, 158, 11, 255};
static const struct astra_color c_cyan        = {56, 189, 248, 255};
static const struct astra_color c_wave        = {230, 236, 244, 238};
static const struct astra_color c_grid        = {246, 248, 252, 92};
static const struct astra_color c_aspect_masks[4] = {
    {6, 8, 11, 155}, /* 0: 65% (default) */
    {6, 8, 11,   0}, /* 1: Lines only */
    {6, 8, 11, 102}, /* 2: 40% */
    {6, 8, 11, 242}  /* 3: 95% black */
};
static const struct astra_color c_aspect_line = {246, 248, 252, 168};
static const struct astra_color c_dual_line   = {245, 158, 11, 210};

/* Built-in palettes tuned for flat Swiss-minimalist typography & crisp 1px rules. */
static const struct astra_theme theme_table[3] = {
    /* 0: Obsidian (Leica/Hasselblad matte charcoal + crisp 1px rules + solid inverted highlight) */
    {
        .canvas           = {10, 12, 16, 255},
        .rail_bg          = {10, 12, 16, 255},
        .card_bg          = {16, 19, 25, 255},
        .card_sel         = {34, 39, 49, 255},
        .card_border      = {38, 43, 52, 255},
        .card_bevel       = {60, 68, 82, 255},
        .divider          = {36, 41, 50, 255},
        .text_primary     = {244, 246, 250, 255},
        .text_secondary   = {172, 180, 194, 255},
        .text_muted       = {106, 114, 128, 255},
        .accent_primary   = {46, 144, 255, 255},
        .accent_secondary = {125, 196, 255, 255},
        .toggle_on        = {46, 144, 255, 255},
        .toggle_off       = {36, 43, 56, 255},
        .icon_active      = {244, 246, 250, 255},
        .icon_inactive    = {116, 128, 148, 255}
    },
    /* 1: Liquid Glass (smoked translucent glass over live sensor + crisp white rules) */
    {
        .canvas           = {8, 11, 18, 196},
        .rail_bg          = {6, 9, 15, 214},
        .card_bg          = {18, 24, 36, 206},
        .card_sel         = {255, 255, 255, 42},
        .card_border      = {255, 255, 255, 58},
        .card_bevel       = {255, 255, 255, 120},
        .divider          = {255, 255, 255, 42},
        .text_primary     = {250, 252, 255, 255},
        .text_secondary   = {206, 218, 234, 255},
        .text_muted       = {142, 160, 184, 255},
        .accent_primary   = {56, 189, 248, 255},
        .accent_secondary = {224, 246, 255, 255},
        .toggle_on        = {56, 189, 248, 240},
        .toggle_off       = {255, 255, 255, 42},
        .icon_active      = {56, 189, 248, 255},
        .icon_inactive    = {164, 182, 206, 224}
    },
    /* 2: Polar White (architectural matte white + slate hairlines + solid ink highlight) */
    {
        .canvas           = {246, 247, 249, 255},
        .rail_bg          = {246, 247, 249, 255},
        .card_bg          = {240, 242, 246, 255},
        .card_sel         = {220, 225, 234, 255},
        .card_border      = {202, 209, 220, 255},
        .card_bevel       = {255, 255, 255, 255},
        .divider          = {206, 212, 222, 255},
        .text_primary     = {14, 17, 23, 255},
        .text_secondary   = {82, 92, 108, 255},
        .text_muted       = {134, 144, 160, 255},
        .accent_primary   = {37, 99, 235, 255},
        .accent_secondary = {29, 78, 216, 255},
        .toggle_on        = {37, 99, 235, 255},
        .toggle_off       = {196, 208, 224, 255},
        .icon_active      = {29, 78, 216, 255},
        .icon_inactive    = {100, 116, 139, 255}
    },
};

/* Editable Custom Theme accent presets (selected via Settings -> Custom Accent). */
static const struct astra_color custom_accents[8] = {
    {16, 185, 129, 255},  /* Emerald */
    {37, 99, 235, 255},   /* Cobalt */
    {255, 107, 0, 255},   /* Orange */
    {56, 189, 248, 255},  /* Cyan */
    {245, 158, 11, 255},  /* Amber */
    {244, 63, 94, 255},   /* Rose */
    {168, 85, 247, 255},  /* Violet */
    {226, 234, 246, 255}  /* Ice */
};

static void copy_theme(struct astra_theme *dst, const struct astra_theme *src)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (unsigned i = 0; i < sizeof(*dst); ++i) d[i] = s[i];
}

static const struct astra_theme *resolve_theme(const struct astra_state *s, struct astra_theme *scratch)
{
    unsigned tid = ASTRA_THEME(s);
    if (tid < 3u) return &theme_table[tid];
    const struct astra_theme *custom = astra_custom_theme_ro(s);
    if (custom && custom->canvas.a) {
        copy_theme(scratch, custom);
    } else {
        copy_theme(scratch, &theme_table[0]);
        scratch->canvas      = (struct astra_color){11, 16, 21, 255};
        scratch->rail_bg     = (struct astra_color){7, 11, 15, 255};
        scratch->card_bg     = (struct astra_color){20, 28, 36, 255};
        scratch->card_sel    = (struct astra_color){30, 46, 58, 255};
        scratch->card_border = (struct astra_color){36, 50, 62, 255};
        scratch->card_bevel  = (struct astra_color){52, 72, 88, 255};
    }
    struct astra_color acc = custom_accents[ASTRA_CUSTOM_ACC(s)];
    scratch->accent_primary   = acc;
    scratch->accent_secondary = acc;
    scratch->toggle_on        = acc;
    scratch->icon_active      = acc;
    return scratch;
}

static void box(struct painter *p, int x, int y, int w, int h, const struct astra_color *c)
{
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > 640) x1 = 640;
    if (y1 > 480) y1 = 480;
    if (x1 <= x || y1 <= y) return;
    if (p->commands >= ASTRA_CMD_LIMIT) { p->overflow = 1u; return; }
    struct astra_rect r;
    r.x = (int16_t)x; r.y = (int16_t)y; r.w = (int16_t)(x1 - x); r.h = (int16_t)(y1 - y);
    ++p->commands;
    if (p->fill) p->fill(p->canvas, c, &r);
}

static void frame(struct painter *p, int x, int y, int w, int h, int t,
                  const struct astra_color *c)
{
    box(p, x, y, w, t, c);
    box(p, x, y + h - t, w, t, c);
    box(p, x, y + t, t, h - 2 * t, c);
    box(p, x + w - t, y + t, t, h - 2 * t, c);
}

static void corners(struct painter *p, int x, int y, int w, int h, int len, int t,
                    const struct astra_color *c)
{
    box(p, x, y, len, t, c);
    box(p, x, y + t, t, len - t, c);
    box(p, x + w - len, y, len, t, c);
    box(p, x + w - t, y + t, t, len - t, c);
    box(p, x, y + h - t, len, t, c);
    box(p, x, y + h - len, t, len - t, c);
    box(p, x + w - len, y + h - t, len, t, c);
    box(p, x + w - t, y + h - len, t, len - t, c);
}

/* Unsigned integer division without emitting __aeabi_uidiv. */
static unsigned udiv(unsigned num, unsigned den)
{
    if (!den) return 0u;
    unsigned q = 0u, bit = 1u;
    while (den <= num && !(den & 0x80000000u) && (den << 1) <= num) {
        den <<= 1;
        bit <<= 1;
    }
    while (bit) {
        if (num >= den) { num -= den; q |= bit; }
        den >>= 1;
        bit >>= 1;
    }
    return q;
}

static int str_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        ++a; ++b;
    }
    return *a == *b;
}

static int font_space(int sz)
{
    return sz == F_LG ? ASTRA_LG_SPACE : (sz == F_MD ? ASTRA_MD_SPACE : ASTRA_XS_SPACE);
}

static int glyph_adv(char ch, int sz, int track)
{
    if (ch == ' ') return font_space(sz) + track;
    unsigned code = (unsigned)(unsigned char)ch;
    if (code < ASTRA_FONT_FIRST || code >= ASTRA_FONT_FIRST + ASTRA_FONT_COUNT)
        return font_space(sz) + track;
    unsigned idx = code - ASTRA_FONT_FIRST;
    const uint8_t *advs = sz == F_LG ? astra_lg_adv : (sz == F_MD ? astra_md_adv : astra_xs_adv);
    return (int)advs[idx] + track;
}

static int text_width(const char *str, int sz, int track, int upper)
{
    if (!str) return 0;
    int w = 0;
    while (*str) {
        char ch = *str++;
        if (upper && ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        w += glyph_adv(ch, sz, track);
    }
    return w > track ? w - track : w;
}

/* Native 1:1 RLE text renderer with 2-level alpha anti-aliasing (bit 31 = AA fringe). */
static void text_draw_ex(struct painter *p, int x, int y, int right, const char *str,
                         int sz, int track, int upper, const struct astra_color *c, int allow_aa)
{
    if (!str || x >= right) return;
    int cap_off = sz == F_LG ? ASTRA_LG_CAP_OFF : (sz == F_MD ? ASTRA_MD_CAP_OFF : ASTRA_XS_CAP_OFF);
    int cap_h   = sz == F_LG ? ASTRA_LG_CAP_H   : (sz == F_MD ? ASTRA_MD_CAP_H   : ASTRA_XS_CAP_H);
    int y0 = y - cap_off;
    const uint8_t  *advs  = sz == F_LG ? astra_lg_adv   : (sz == F_MD ? astra_md_adv   : astra_xs_adv);
    const uint16_t *offs  = sz == F_LG ? astra_lg_off   : (sz == F_MD ? astra_md_off   : astra_xs_off);
    const uint32_t *rects = sz == F_LG ? astra_lg_rects : (sz == F_MD ? astra_md_rects : astra_xs_rects);
    struct astra_color aa_c = { c->r, c->g, c->b, (uint8_t)(((unsigned)c->a * 112u) >> 8) };

    while (*str) {
        char ch = *str++;
        if (upper && ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        int adv = glyph_adv(ch, sz, track);
        if (x + adv - track > right) {
            if (*str && x + 7 <= right) {
                box(p, x + 1, y + cap_h - 2, 2, 2, c);
                box(p, x + 5, y + cap_h - 2, 2, 2, c);
            }
            break;
        }
        unsigned code = (unsigned)(unsigned char)ch;
        if (code >= ASTRA_FONT_FIRST && code < ASTRA_FONT_FIRST + ASTRA_FONT_COUNT) {
            unsigned idx = code - ASTRA_FONT_FIRST;
            int do_aa = allow_aa && (sz != F_XS) && (p->commands < 1500u);
            for (unsigned i = offs[idx]; i < offs[idx + 1u]; ++i) {
                uint32_t r = rects[i];
                int is_aa = (r & 0x80000000u) != 0u;
                if (is_aa && !do_aa) continue;
                int rx = (int)(r & 0xffu);
                int ry = (int)((r >> 8) & 0xffu);
                int rw = (int)((r >> 16) & 0xffu);
                int rh = (int)((r >> 24) & 0x7fu);
                if (x + rx < right) {
                    int cw = x + rx + rw > right ? right - (x + rx) : rw;
                    box(p, x + rx, y0 + ry, cw, rh, is_aa ? &aa_c : c);
                }
            }
            x += (int)advs[idx] + track;
        } else {
            x += font_space(sz) + track;
        }
    }
}

static void text_draw(struct painter *p, int x, int y, int right, const char *str,
                      int sz, int track, int upper, const struct astra_color *c)
{
    text_draw_ex(p, x, y, right, str, sz, track, upper, c, 1);
}

static void text_center(struct painter *p, int left, int right, int y, const char *str,
                        int sz, int track, int upper, const struct astra_color *c)
{
    int w = text_width(str, sz, track, upper);
    int avail = right - left;
    int x = w < avail ? left + ((avail - w) >> 1) : left;
    text_draw_ex(p, x, y, right, str, sz, track, upper, c, 1);
}

static void text_right_ex(struct painter *p, int left, int right, int y, const char *str,
                          int sz, int track, int upper, const struct astra_color *c, int allow_aa)
{
    int w = text_width(str, sz, track, upper);
    int x = w < (right - left) ? right - w : left;
    text_draw_ex(p, x, y, right, str, sz, track, upper, c, allow_aa);
}

static void text_right(struct painter *p, int left, int right, int y, const char *str,
                       int sz, int track, int upper, const struct astra_color *c)
{
    text_right_ex(p, left, right, y, str, sz, track, upper, c, 1);
}

static void number(char *out, uint32_t v)
{
    static const uint32_t places[10] = {
        1000000000u, 100000000u, 10000000u, 1000000u, 100000u,
        10000u, 1000u, 100u, 10u, 1u
    };
    unsigned n = 0, started = 0;
    for (unsigned i = 0; i < 10u; ++i) {
        unsigned d = 0;
        while (v >= places[i]) { v -= places[i]; ++d; }
        if (d || started || i == 9u) { out[n++] = (char)('0' + d); started = 1; }
    }
    out[n] = 0;
}

static void lerp_color(struct astra_color *out, const struct astra_color *from,
                       const struct astra_color *to, unsigned t)
{
    out->r = (uint8_t)((int)to->r + ((((int)from->r - (int)to->r) * (int)t) >> 8));
    out->g = (uint8_t)((int)to->g + ((((int)from->g - (int)to->g) * (int)t) >> 8));
    out->b = (uint8_t)((int)to->b + ((((int)from->b - (int)to->b) * (int)t) >> 8));
    out->a = to->a;
}

static void aperture_text(char *out, uint32_t v)
{
    uint32_t whole = 0;
    if (v > 9999u) v = 9999u;
    while (v >= 10u) { v -= 10u; ++whole; }
    out[0] = 'F';
    number(out + 1, whole);
    unsigned n = 0; while (out[n]) ++n;
    if (whole >= 10u && v == 0u) { out[n] = 0; return; }
    out[n++] = '.'; out[n++] = (char)('0' + v); out[n] = 0;
}

static void clock_text(char *out, uint32_t seconds)
{
    unsigned hours = 0, minutes = 0;
    if (seconds > 359999u) seconds = 359999u;
    while (seconds >= 3600u) { seconds -= 3600u; ++hours; }
    while (seconds >= 60u) { seconds -= 60u; ++minutes; }
    unsigned st = 0, mt = 0, ht = 0;
    while (seconds >= 10u) { seconds -= 10u; ++st; }
    while (minutes >= 10u) { minutes -= 10u; ++mt; }
    while (hours >= 10u) { hours -= 10u; ++ht; }
    out[0] = (char)('0' + ht); out[1] = (char)('0' + hours); out[2] = ':';
    out[3] = (char)('0' + mt); out[4] = (char)('0' + minutes); out[5] = ':';
    out[6] = (char)('0' + st); out[7] = (char)('0' + seconds); out[8] = 0;
}

static void shutter_text(char *out, const struct astra_state *s)
{
    if (!(s->valid & ASTRA_VALID_SHUTTER) || !s->shutter_den) {
        out[0] = '-'; out[1] = '-'; out[2] = 0; return;
    }
    if (s->shutter_den == 1u && s->shutter_num > 1u) {
        number(out, s->shutter_num);
        unsigned n = 0; while (out[n]) ++n;
        out[n++] = '"'; out[n] = 0;
        return;
    }
    number(out, s->shutter_num);
    unsigned n = 0; while (out[n]) ++n;
    out[n++] = '/';
    number(out + n, s->shutter_den);
}

static void dot8(struct painter *p, int x, int y, const struct astra_color *c)
{
    box(p, x + 2, y, 4, 1, c);
    box(p, x + 1, y + 1, 6, 1, c);
    box(p, x, y + 2, 8, 4, c);
    box(p, x + 1, y + 6, 6, 1, c);
    box(p, x + 2, y + 7, 4, 1, c);
}

static void hud_metric(struct painter *p, const struct astra_state *s,
                       const struct astra_color *acc,
                       int x, int right, int top_y, const char *name, const char *value,
                       unsigned anim_kind)
{
    int dir = 0, amp = 0;
    unsigned e = astra_anim_ease(s, anim_kind, &dir, &amp);
    struct astra_color vc = c_white;
    int dy = 0;
    if (e) {
        lerp_color(&vc, acc, &c_white, e);
        if (amp) dy = dir * (int)(((e * (unsigned)amp) + 128u) >> 8);
    }
    text_draw(p, x, top_y, right, name, F_XS, 1, 1, &c_label);
    text_draw(p, x, top_y + 16 + dy, right, value, F_LG, 0, 0, &vc);
    if (e > 20u) {
        int vw = text_width(value, F_LG, 0, 0);
        int maxw = right - x;
        if (vw > maxw) vw = maxw;
        int bw = (int)(((unsigned)vw * e) >> 8);
        if (bw > 2) box(p, x + ((vw - bw) >> 1), top_y + 40, bw, 2, &c_white);
    }
}

/* Consistent thin segmented 4-bar battery icon (e.g. [||||] 84%):
 * Monochrome white/ink normally, turning amber <= 20% and red <= 10%. */
static void draw_battery_icon(struct painter *p, int bx, int by,
                              const struct astra_state *s,
                              const struct astra_color *fg,
                              const struct astra_color *muted)
{
    int valid = (s->valid & ASTRA_VALID_BATTERY) != 0u;
    unsigned pct = valid ? (s->battery_pct > 100u ? 100u : s->battery_pct) : 0u;
    const struct astra_color *col = fg;
    if (valid) {
        if (pct <= 10u) col = &c_red;
        else if (pct <= 20u) col = &c_amber;
    }
    const struct astra_color *rim = (valid && pct <= 20u) ? col : muted;
    frame(p, bx, by, 25, 11, 1, rim);
    box(p, bx + 25, by + 3, 2, 5, rim);
    if (valid && pct > 0u) {
        unsigned segs = pct >= 76u ? 4u : (pct >= 51u ? 3u : (pct >= 26u ? 2u : 1u));
        for (unsigned i = 0u; i < segs; ++i) {
            box(p, bx + 2 + (int)i * 5, by + 2, 4, 7, col);
        }
    }
}

static const struct astra_color *battery_text_color(const struct astra_state *s,
                                                    const struct astra_color *fg)
{
    if (s->valid & ASTRA_VALID_BATTERY) {
        if (s->battery_pct <= 10u) return &c_red;
        if (s->battery_pct <= 20u) return &c_amber;
    }
    return fg;
}

static void draw_battery_stacked(struct painter *p, int right, int top_y,
                                 const struct astra_state *s, const char *pct_text,
                                 const struct astra_color *fg,
                                 const struct astra_color *muted)
{
    draw_battery_icon(p, right - 27, top_y + 1, s, fg, muted);
    text_right(p, right - 68, right, top_y + 18, pct_text, F_MD, 0, 0,
               battery_text_color(s, fg));
}

/* Draw a crisp 4x4 degree ring right after a shutter angle string. */
static void degree_ring(struct painter *p, int x, int y, const struct astra_color *c)
{
    frame(p, x, y, 5, 5, 1, c);
}

static void angle_text(char out[12], unsigned deg_x10)
{
    unsigned whole = udiv(deg_x10, 10u);
    unsigned frac  = deg_x10 - whole * 10u;
    number(out, whole);
    if (frac) {
        unsigned n = 0u; while (out[n]) ++n;
        out[n++] = '.';
        out[n++] = (char)('0' + frac);
        out[n] = 0;
    }
}

static void draw_shutter_metric(struct painter *p, const struct astra_state *s,
                                int x, int right, int top_y, const char *shutter, int video)
{
    if (video && ASTRA_SHUTTER_ANGLE(s)) {
        unsigned deg_x10 = 0u;
        int locked = 0;
        astra_shutter_angle_info(s, &deg_x10, &locked);
        if (deg_x10) {
            char ang[12];
            angle_text(ang, deg_x10);
            const struct astra_color *vc = locked ? &c_white : &c_amber;
            text_draw(p, x, top_y, right, "ANGLE", F_XS, 1, 1, locked ? &c_green : &c_amber);
            text_draw(p, x, top_y + 16, right - 6, ang, F_LG, 0, 0, vc);
            int vw = text_width(ang, F_LG, 0, 0);
            if (x + vw + 6 <= right) degree_ring(p, x + vw + 1, top_y + 17, vc);
            return;
        }
    }
    hud_metric(p, s, &c_white, x, right, top_y, "SHUTTER", shutter, ASTRA_ANIM_SHUTTER);
}

/* Draw horizontal letterbox or vertical pillarbox guide with selectable matte opacity
 * and optional anamorphic desqueeze scaling (1.00x .. 2.00x). */
static void draw_aspect_box(struct painter *p, int fy0, int fy1,
                            unsigned target_num, unsigned target_den,
                            unsigned ana_x100, const struct astra_color *mask,
                            const struct astra_color *line, int fill_matte)
{
    int fh = fy1 - fy0;
    /* Effective squeezed sensor ratio = (target_num / target_den) / (ana_x100 / 100)
     *   = (target_num * 100) / (target_den * ana_x100). */
    unsigned num = target_num * 100u;
    unsigned den = target_den * ana_x100;
    /* Compare against frame aspect 640 / fh: if num * fh > den * 640 -> letterbox (top/bot). */
    if (num * (unsigned)fh > den * 640u) {
        int ah = (int)udiv(640u * den, num);
        if (ah > 20 && ah < fh) {
            int bar = (fh - ah) >> 1;
            if (fill_matte && mask->a) {
                box(p, 0, fy0, 640, bar, mask);
                box(p, 0, fy1 - bar, 640, bar, mask);
            }
            box(p, 0, fy0 + bar, 640, 1, line);
            box(p, 0, fy1 - bar - 1, 640, 1, line);
        }
    } else {
        int aw = (int)udiv((unsigned)fh * num, den);
        if (aw > 20 && aw < 640) {
            int side = (640 - aw) >> 1;
            if (fill_matte && mask->a) {
                box(p, 0, fy0, side, fh, mask);
                box(p, 640 - side, fy0, side, fh, mask);
            }
            box(p, side, fy0, 1, fh, line);
            box(p, 640 - side - 1, fy0, 1, fh, line);
        }
    }
}

/* Draw live-view framing guides strictly inside the active sensor frame [fy0..fy1]:
 *   Photo (3:2): y = 0..425  (640 x 426 — full 3:2 area, zero top bar)
 *   Video (16:9): y = 60..419 (640 x 360 — true 16:9 cinema letterbox) */
static void draw_frame_overlays(struct painter *p, const struct astra_state *s,
                                int fy0, int fy1)
{
    static const uint16_t ana_mul[5] = {100u, 133u, 150u, 180u, 200u};
    int fh = fy1 - fy0;
    int cy = fy0 + (fh >> 1);
    unsigned ana = ana_mul[ASTRA_ANAMORPHIC(s)];
    const struct astra_color *mask = &c_aspect_masks[ASTRA_MATTE_OPACITY(s)];

    unsigned aspect = ASTRA_ASPECT_GUIDE(s);
    if (aspect == 1u) {
        draw_aspect_box(p, fy0, fy1, 239u, 100u, ana, mask, &c_aspect_line, 1);
    } else if (aspect == 2u) {
        draw_aspect_box(p, fy0, fy1, 185u, 100u, ana, mask, &c_aspect_line, 1);
    } else if (aspect == 3u) {
        draw_aspect_box(p, fy0, fy1, 4u, 5u, ana, mask, &c_aspect_line, 1);
    } else if (aspect == 4u) {
        draw_aspect_box(p, fy0, fy1, 9u, 16u, ana, mask, &c_aspect_line, 1);
    } else if (aspect == 5u) {
        /* Dual 16:9 + 9:16 (horizontal + vertical deliverables simultaneously) */
        draw_aspect_box(p, fy0, fy1, 16u, 9u, ana, mask, &c_aspect_line, 1);
        draw_aspect_box(p, fy0, fy1, 9u, 16u, ana, mask, &c_dual_line, 0);
    } else if (aspect == 6u) {
        /* Dual 2.39:1 cinema + 4:5 portrait */
        draw_aspect_box(p, fy0, fy1, 239u, 100u, ana, mask, &c_aspect_line, 1);
        draw_aspect_box(p, fy0, fy1, 4u, 5u, ana, mask, &c_dual_line, 0);
    } else if (aspect == 7u) {
        /* Dual 2.39:1 cinema + 9:16 vertical */
        draw_aspect_box(p, fy0, fy1, 239u, 100u, ana, mask, &c_aspect_line, 1);
        draw_aspect_box(p, fy0, fy1, 9u, 16u, ana, mask, &c_dual_line, 0);
    }

    /* Histogram-driven Highlight Clip / Shadow Crush border alerts (zero panel-LUT distortion). */
    if (ASTRA_CLIP_ALERT(s) == 2u && (s->valid & ASTRA_VALID_WAVE)) {
        int hi_clip  = ((unsigned)s->wave[46] + (unsigned)s->wave[47] >= 300u) || s->wave[47] >= 200u;
        int lo_crush = ((unsigned)s->wave[0]  + (unsigned)s->wave[1]  >= 300u) || s->wave[0]  >= 200u;
        if (hi_clip)  box(p, 0, fy0, 640, 3, &c_red);
        if (lo_crush) box(p, 0, fy1 - 3, 640, 3, &c_cyan);
    }

    /* Live Safe-Guard / Conflict Warning pill (top-center inside sensor frame). */
    char warn[36];
    if (astra_active_warning(s, warn)) {
        static const struct astra_color c_wbg = {24, 12, 12, 224};
        int ww = text_width(warn, F_XS, 0, 1) + 22;
        if (ww > 360) ww = 360;
        int wx = (640 - ww) >> 1;
        box(p, wx, fy0 + 8, ww, 22, &c_wbg);
        frame(p, wx, fy0 + 8, ww, 22, 1, &c_red);
        text_center(p, wx + 6, wx + ww - 6, fy0 + 13, warn, F_XS, 0, 1, &c_amber);
    }

    unsigned grid = ASTRA_GRID_MODE(s);
    if (grid == 1u) {
        int y1 = fy0 + (int)udiv((unsigned)fh, 3u);
        int y2 = fy0 + (int)udiv((unsigned)(fh * 2), 3u);
        box(p, 213, fy0, 1, fh, &c_grid);
        box(p, 426, fy0, 1, fh, &c_grid);
        box(p, 0, y1, 640, 1, &c_grid);
        box(p, 0, y2, 640, 1, &c_grid);
    } else if (grid == 2u) {
        int sq = fh < 640 ? fh : 640;
        int sx = (640 - sq) >> 1;
        frame(p, sx, fy0, sq, sq, 1, &c_grid);
    } else if (grid == 3u) {
        box(p, 304, cy, 32, 1, &c_grid);
        box(p, 320, cy - 16, 1, 32, &c_grid);
    }

    unsigned safe = ASTRA_SAFE_AREA(s);
    if (safe == 1u || safe == 2u) {
        int mx = safe == 1u ? 32 : 64;
        int my = (int)udiv((unsigned)fh, safe == 1u ? 20u : 10u);
        corners(p, mx, fy0 + my, 640 - 2 * mx, fh - 2 * my, 18, 1, &c_grid);
    }

    unsigned cm = ASTRA_CENTER_MARK(s);
    if (cm == 1u) {
        box(p, 308, cy, 24, 1, &c_aspect_line);
        box(p, 320, cy - 12, 1, 24, &c_aspect_line);
    } else if (cm == 2u) {
        frame(p, 312, cy - 8, 16, 16, 1, &c_aspect_line);
    } else if (cm == 3u) {
        box(p, 318, cy - 2, 4, 4, &c_aspect_line);
    }
}

static void ev_text(char out[12], int32_t tenths)
{
    unsigned n = 0u;
    int32_t v = tenths;
    if (v < 0) { out[n++] = '-'; v = -v; }
    else if (v > 0) { out[n++] = '+'; }
    unsigned whole = 0u;
    while (v >= 10) { v -= 10; ++whole; }
    if (whole >= 10u) {
        unsigned tens = udiv(whole, 10u);
        out[n++] = (char)('0' + tens);
        whole -= tens * 10u;
    }
    out[n++] = (char)('0' + whole);
    out[n++] = '.';
    out[n++] = (char)('0' + (unsigned)v);
    out[n] = 0;
}

static void draw_stop_meter(struct painter *p, int x, int y, int w,
                            const struct astra_state *s)
{
    static const struct astra_color c_tick = {148, 156, 172, 255};
    int valid = (s->valid & ASTRA_VALID_EV) != 0u;
    int32_t ev = valid ? s->ev_tenths : 0;
    unsigned mag = (unsigned)(ev < 0 ? -ev : ev);
    /* Monochrome white normally; color reserved strictly for warnings (>= +/-2.0 EV). */
    const struct astra_color *col = !valid ? &c_label
                                  : (mag >= 30u ? &c_red
                                  : (mag >= 20u ? &c_amber : &c_white));

    char evs[12];
    if (valid) ev_text(evs, ev);
    else { evs[0] = '-'; evs[1] = '-'; evs[2] = 0; }

    text_draw(p, x, y - 2, x + 30, "EV", F_XS, 1, 1, &c_label);
    text_right(p, x + 30, x + w, y - 4, evs, F_MD, 0, 0, col);

    /* Taller, quick-glance EV scale with a noticeably longer center 0 tick (15px vs 9px). */
    int ty = y + 26;
    unsigned half = (unsigned)((w - 4) >> 1);
    int cx = x + 2 + (int)half;
    box(p, x + 2, ty, (int)(half * 2u + 1u), 1, &c_edge);
    box(p, cx, ty - 7, 1, 15, &c_white);
    for (unsigned k = 1u; k <= 3u; ++k) {
        int step = (int)udiv(k * half, 3u);
        box(p, cx - step, ty - 4, 1, 9, &c_tick);
        box(p, cx + step, ty - 4, 1, 9, &c_tick);
    }

    if (valid) {
        unsigned cmag = mag > 30u ? 30u : mag;
        int off = (int)udiv(cmag * half, 30u);
        int px = ev < 0 ? (cx - off) : (cx + off);
        if (ev > 0 && off > 0) box(p, cx, ty - 1, off, 3, col);
        else if (ev < 0 && off > 0) box(p, px, ty - 1, off, 3, col);
        box(p, px - 1, ty - 6, 3, 13, col);
    }
}

/* Floating translucent live histogram above the bottom bar on the left,
 * with optional red highlight-clip & cyan shadow-crush indicators from wave[48]. */
static void draw_histogram(struct painter *p, int x0, int bottom_y, int max_h,
                           const struct astra_state *s)
{
    if (!ASTRA_WAVE_ON(s)) return;
    static const struct astra_color c_hbg = {8, 10, 14, 168};
    int top_y = bottom_y - max_h - 4;
    int alert = ASTRA_CLIP_ALERT(s) != 0u && (s->valid & ASTRA_VALID_WAVE);
    int hi_clip  = alert && (((unsigned)s->wave[46] + (unsigned)s->wave[47] >= 300u) || s->wave[47] >= 200u);
    int lo_crush = alert && (((unsigned)s->wave[0]  + (unsigned)s->wave[1]  >= 300u) || s->wave[0]  >= 200u);
    box(p, x0 - 4, top_y, 104, max_h + 7, &c_hbg);
    frame(p, x0 - 4, top_y, 104, max_h + 7, 1, hi_clip ? &c_red : (lo_crush ? &c_cyan : &c_edge));
    box(p, x0, bottom_y, 96, 1, &c_muted);
    if (!(s->valid & ASTRA_VALID_WAVE)) return;
    for (unsigned i = 0; i < ASTRA_WAVE_BINS; ++i) {
        int h = (int)(((unsigned)s->wave[i] * (unsigned)max_h) >> 8);
        if (!h) continue;
        const struct astra_color *bc = &c_wave;
        if (hi_clip && i >= 46u) bc = &c_red;
        else if (lo_crush && i <= 1u) bc = &c_cyan;
        box(p, x0 + (int)i * 2, bottom_y - h, 2, h, bc);
    }
}

static int is_astraui_name(const char *nm)
{
    static const char ref[8] = "astraui";
    for (unsigned i = 0u; i < 7u; ++i) {
        char c = nm[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != ref[i]) return 0;
    }
    return nm[7] == 0;
}

static int is_opengate_name(const char *nm)
{
    for (unsigned i = 0u; nm[i]; ++i) {
        char a = nm[i]; if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != 'o') continue;
        static const char k1[9] = "opengate";
        static const char k2[10] = "open gate";
        unsigned ok1 = 1u, ok2 = 1u;
        for (unsigned j = 0u; j < 8u; ++j) {
            char c = nm[i + j]; if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            if (c != k1[j]) { ok1 = 0u; break; }
        }
        if (ok1) return 1;
        for (unsigned j = 0u; j < 9u; ++j) {
            char c = nm[i + j]; if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            if (c != k2[j]) { ok2 = 0u; break; }
        }
        if (ok2) return 1;
    }
    return 0;
}

/* Build a clean compact list of currently enabled mods (excluding AstraUI).
 * Returns count of enabled mods; writes empty string if none are active. */
static unsigned active_mods_text(const struct astra_state *s, char out[40])
{
    out[0] = 0;
    if (!s || !s->mod_api) return 0u;
    unsigned total = s->mod_api->count();
    if (total > 48u) total = 48u;
    unsigned pos = 0u, shown = 0u, active = 0u;
    for (unsigned i = 0u; i < total; ++i) {
        struct astra_mod_info info;
        if (!s->mod_api->info(i, &info) || !(info.flags & ASTRA_MOD_ENABLED)) continue;
        info.name[31] = 0;
        if (!info.name[0] || is_astraui_name(info.name)) continue;
        ++active;
        /* Keep up to 2 short names cleanly; append +N if more are enabled */
        if (shown < 2u && pos < 28u) {
            if (shown > 0u && pos + 3u < 34u) {
                out[pos++] = ' '; out[pos++] = '+'; out[pos++] = ' ';
            }
            if (is_opengate_name(info.name) && !s->og_live) {
                static const char armed[] = "OpenGate(PB)";
                for (unsigned j = 0u; armed[j] && pos < 35u; ++j) out[pos++] = armed[j];
            } else {
                unsigned j = 0u;
                while (info.name[j] && j < 13u && pos < 33u) {
                    if (info.name[j] == '.' && info.name[j + 1u] == 'm') break;
                    out[pos++] = info.name[j++];
                }
            }
            ++shown;
        }
    }
    if (active > shown && pos + 4u < 39u) {
        out[pos++] = ' '; out[pos++] = '+';
        unsigned extra = active - shown;
        if (extra > 9u) extra = 9u;
        out[pos++] = (char)('0' + extra);
    }
    out[pos] = 0;
    return active;
}

/* Return active film emulation name (FilmSims3D / RecipeLab via AST1 mailbox or
 * enabled mod fallback). Writes empty string and returns 0 if none is enabled. */
static int active_film_sim_text(const struct astra_state *s, char out[32])
{
    out[0] = 0;
    if (!s) return 0;
    if (s->ge) {
        volatile struct astra_mbox *m = astra_mbox_find(pr_hub_find((uint8_t *)(uintptr_t)s->ge));
        if (m) {
            const volatile char *src = 0;
            if (m->fs3d_on && m->fs3d_name[0]) src = m->fs3d_name;
            else if (m->rl_on && m->rl_name[0]) src = m->rl_name;
            if (src) {
                unsigned i = 0u;
                while (i < 27u && src[i]) { out[i] = (char)src[i]; ++i; }
                out[i] = 0;
                return i > 0u;
            }
        }
    }
    if (!s->mod_api) return 0;
    unsigned total = s->mod_api->count();
    if (total > 48u) total = 48u;
    for (unsigned i = 0u; i < total; ++i) {
        struct astra_mod_info info;
        if (!s->mod_api->info(i, &info) || !(info.flags & ASTRA_MOD_ENABLED)) continue;
        info.name[31] = 0;
        if (!info.name[0]) continue;
        int is_film = 0;
        for (unsigned j = 0u; info.name[j]; ++j) {
            char c = info.name[j];
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            if (c == 'f' || c == 'r') {
                static const char k1[5] = "film";
                static const char k2[7] = "recipe";
                unsigned ok1 = 1u, ok2 = 1u;
                for (unsigned k = 0u; k < 4u; ++k) {
                    char a = info.name[j + k];
                    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                    if (a != k1[k]) { ok1 = 0u; break; }
                }
                for (unsigned k = 0u; k < 6u; ++k) {
                    char a = info.name[j + k];
                    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                    if (a != k2[k]) { ok2 = 0u; break; }
                }
                if (ok1 || ok2) { is_film = 1; break; }
            }
        }
        if (!is_film) continue;
        /* Prefer sub-option look name when available and not "Off"; else mod name. */
        if (info.sub_count > 0u) {
            struct astra_sub_info sub;
            char sv[32];
            if (s->mod_api->sub_info(i, 0u, &sub) &&
                astra_core_sub_value_name(s, i, 0u, sub.value, sv) &&
                sv[0] && !str_eq(sv, "Off")) {
                unsigned k = 0u;
                while (k < 27u && sv[k]) { out[k] = sv[k]; ++k; }
                out[k] = 0;
                return 1;
            }
        }
        unsigned k = 0u;
        while (k < 27u && info.name[k]) {
            if (info.name[k] == '.' && info.name[k + 1u] == 'm') break;
            out[k] = info.name[k];
            ++k;
        }
        out[k] = 0;
        return k > 0u;
    }
    return 0;
}

static void live(struct painter *p, const struct astra_state *s,
                 const struct astra_theme *t, int hide_bottom)
{
    char iso[16], shutter[32], aperture[16], battery[16], rec[12], fps[8], mods[40];
    int video = (s->valid & ASTRA_VALID_MODE) && s->mode;

    if (s->valid & ASTRA_VALID_ISO) {
        if (s->iso == 0u) { iso[0] = 'A'; iso[1] = 'U'; iso[2] = 'T'; iso[3] = 'O'; iso[4] = 0; }
        else number(iso, s->iso);
    } else {
        iso[0] = '-'; iso[1] = '-'; iso[2] = 0;
    }

    uint32_t live_fps = astra_sony_fps(s);
    if (live_fps) number(fps, live_fps);
    else { fps[0] = '-'; fps[1] = '-'; fps[2] = 0; }

    shutter_text(shutter, s);

    if (s->valid & ASTRA_VALID_APERTURE) aperture_text(aperture, s->aperture_tenths);
    else { aperture[0] = '-'; aperture[1] = '-'; aperture[2] = 0; }

    if (s->valid & ASTRA_VALID_BATTERY) {
        number(battery, s->battery_pct > 100u ? 100u : s->battery_pct);
        unsigned n = 0; while (battery[n]) ++n;
        battery[n] = '%'; battery[n + 1u] = 0;
    } else {
        battery[0] = '-'; battery[1] = '-'; battery[2] = 0;
    }

    struct astra_item pp_it;
    const char *pp_s = astra_registry_item(s, ASTRA_LOOK, 0u, &pp_it)
                       ? astra_registry_value(s, &pp_it) : "";
    int has_pp = pp_s[0] != 0 && !(pp_s[0] == '-' && pp_s[1] == '-');

    const struct astra_color *strip = &hud_strips[ASTRA_HUD_OPACITY(s)];

    /* OPEN GATE TOP 3:2 (0px top / 54px bottom bar -> y=0..425 100% open!) */
    if (video && s->og_top == 1u) {
        int recording = (s->valid & ASTRA_VALID_REC) && s->recording;
        if (!hide_bottom) {
            draw_frame_overlays(p, s, 0, 426);
            draw_histogram(p, 16, 416, 38, s);
            box(p, 0, 426, 640, 54, strip);
            box(p, 0, 426, 640, 1, &c_edge);
            hud_metric(p, s, &c_white, 12,  58,  434, "FPS",     fps,      ASTRA_ANIM_FPS);
            draw_shutter_metric(p, s, 64, 156, 434, shutter, 1);
            hud_metric(p, s, &c_white, 164, 242, 434, "IRIS",    aperture, ASTRA_ANIM_APERTURE);
            if (s->valid & ASTRA_VALID_REC_TIME) clock_text(rec, s->rec_seconds);
            else { rec[0]='0'; rec[1]='0'; rec[2]=':'; rec[3]='0'; rec[4]='0'; rec[5]=':'; rec[6]='0'; rec[7]='0'; rec[8]=0; }
            /* Dead-center recording time (exact screen center x = 320) */
            text_center(p, 250, 390, 434, recording ? "REC" : "TC", F_XS, 1, 1, recording ? &c_red : &c_label);
            text_center(p, 250, 390, 450, rec, F_LG, 0, 0, recording ? &c_red : &c_white);
            hud_metric(p, s, &c_white, 398, 474, 434, "ISO",     iso,      ASTRA_ANIM_ISO);
            dot8(p, 480, 440, recording ? &c_red : &c_green);
            text_draw(p, 492, 437, 558, recording ? "REC" : "STBY", F_MD, 0, 1, recording ? &c_red : &c_green);
            text_draw(p, 480, 458, 558, "OG 3:2", F_XS, 1, 1, &c_soft);
            draw_battery_stacked(p, 628, 436, s, battery, &c_white, &c_label);
        }
        if (recording && ASTRA_TALLY_ON(s)) {
            unsigned style = ASTRA_TALLY_STYLE(s);
            if (style == 1u) corners(p, 4, 4, 632, 418, 28, 3, &c_red);
            else if (style == 2u) box(p, 0, 0, 640, 4, &c_red);
            else frame(p, 0, 0, 640, 480, 3, &c_red);
        }
        return;
    }

    /* OPEN GATE CENTRED 3:2 (slim 26px top / 26px bottom bars -> y=26..453 100% open!) */
    if (video && s->og_top == 2u) {
        int recording = (s->valid & ASTRA_VALID_REC) && s->recording;
        if (!hide_bottom) {
            draw_frame_overlays(p, s, 26, 454);
            draw_histogram(p, 16, 444, 38, s);
        }

        /* Slim 26px top bar (y = 0..25), dead-center TC at x = 320 */
        box(p, 0, 0, 640, 26, strip);
        box(p, 0, 25, 640, 1, &c_edge);
        text_draw(p, 14,  5, 58,  fps,      F_MD, 0, 0, &c_white);
        text_draw(p, 66,  5, 148, shutter,  F_MD, 0, 0, &c_white);
        text_draw(p, 158, 5, 232, aperture, F_MD, 0, 0, &c_white);

        if (s->valid & ASTRA_VALID_REC_TIME) clock_text(rec, s->rec_seconds);
        else {
            rec[0] = '0'; rec[1] = '0'; rec[2] = ':'; rec[3] = '0';
            rec[4] = '0'; rec[5] = ':'; rec[6] = '0'; rec[7] = '0'; rec[8] = 0;
        }
        text_center(p, 250, 390, 5, rec, F_MD, 0, 0, recording ? &c_red : &c_white);

        text_draw(p, 396, 8, 426, "ISO", F_XS, 0, 1, &c_label);
        text_draw(p, 428, 5, 488, iso,   F_MD, 0, 0, &c_white);
        if (has_pp) text_draw(p, 492, 5, 546, pp_s, F_MD, 0, 0, &c_soft);
        draw_battery_icon(p, 548, 7, s, &c_white, &c_label);
        text_right(p, 574, 632, 5, battery, F_MD, 0, 0, battery_text_color(s, &c_white));

        /* Slim 26px bottom bar (y = 454..479, zero separator bars) */
        if (!hide_bottom) {
            box(p, 0, 454, 640, 26, strip);
            box(p, 0, 454, 640, 1, &c_edge);
            dot8(p, 14, 463, recording ? &c_red : &c_green);
            text_draw(p, 28, 459, 96, recording ? "REC" : "STBY", F_MD, 1, 1,
                      recording ? &c_red : &c_green);
            text_draw(p, 102, 462, 160, "OG 3:2", F_XS, 0, 1, &c_soft);

            struct astra_item rec_it;
            const char *rec_s = astra_registry_item(s, ASTRA_VIDEO, 1u, &rec_it)
                                ? astra_registry_value(s, &rec_it) : "";
            if (rec_s[0] && !(rec_s[0] == '-' && rec_s[1] == '-')) {
                text_draw(p, 166, 459, 294, rec_s, F_MD, 0, 0, &c_white);
            }

            if (active_mods_text(s, mods)) {
                text_draw(p, 300, 462, 518, mods, F_XS, 0, 0, &c_white);
            }

            if (ASTRA_STOP_METER_ON(s) && (s->valid & ASTRA_VALID_EV)) {
                char evs[12];
                ev_text(evs, s->ev_tenths);
                unsigned mag = (unsigned)(s->ev_tenths < 0 ? -s->ev_tenths : s->ev_tenths);
                const struct astra_color *ec = mag >= 30u ? &c_red : (mag >= 20u ? &c_amber : &c_white);
                text_draw(p, 524, 462, 554, "EV", F_XS, 1, 1, &c_label);
                text_right(p, 554, 626, 459, evs, F_MD, 0, 0, ec);
            }
        }

        if (recording && ASTRA_TALLY_ON(s)) {
            unsigned style = ASTRA_TALLY_STYLE(s);
            if (style == 1u) corners(p, 4, 28, 632, 424, 28, 3, &c_red);
            else if (style == 2u) box(p, 0, 0, 640, 4, &c_red);
            else frame(p, 0, 0, 640, 480, 3, &c_red);
        }
        return;
    }

    if (video) {
        int recording = (s->valid & ASTRA_VALID_REC) && s->recording;
        if (!hide_bottom) {
            draw_frame_overlays(p, s, 60, 420);
            draw_histogram(p, 16, 416, 38, s);
        }

        /* Top cinema bar (y = 0..54): dead-center TC at x = 320, balanced wings */
        box(p, 0, 0, 640, 54, strip);
        box(p, 0, 54, 640, 1, &c_edge);

        /* Left Wing: FPS | SHUTTER (or ANGLE) | IRIS */
        hud_metric(p, s, &c_white, 16,  64,  8, "FPS",     fps,      ASTRA_ANIM_FPS);
        draw_shutter_metric(p, s, 72, 164, 8, shutter, 1);
        hud_metric(p, s, &c_white, 172, 244, 8, "IRIS",    aperture, ASTRA_ANIM_APERTURE);

        /* Dead Center (x = 250..390 -> exact midpoint 320): TC / REC timecode */
        if (s->valid & ASTRA_VALID_REC_TIME) clock_text(rec, s->rec_seconds);
        else {
            rec[0] = '0'; rec[1] = '0'; rec[2] = ':'; rec[3] = '0';
            rec[4] = '0'; rec[5] = ':'; rec[6] = '0'; rec[7] = '0'; rec[8] = 0;
        }
        text_center(p, 250, 390, 8,  recording ? "REC" : "TC", F_XS, 1, 1, recording ? &c_red : &c_label);
        text_center(p, 250, 390, 24, rec, F_LG, 0, 0, recording ? &c_red : &c_white);

        /* Right Wing: ISO | LOOK (Profile or Anamorphic badge) | BATTERY */
        hud_metric(p, s, &c_white, 398, 480, 8, "ISO", iso, ASTRA_ANIM_ISO);
        if (ASTRA_ANAMORPHIC(s)) {
            static const char ana_lbl[5][6] = {"", "1.33x", "1.5x", "1.8x", "2.0x"};
            hud_metric(p, s, &c_white, 488, 554, 8, "ANA", ana_lbl[ASTRA_ANAMORPHIC(s)], ASTRA_ANIM_COUNT);
        } else if (has_pp) {
            hud_metric(p, s, &c_white, 488, 554, 8, "LOOK", pp_s, ASTRA_ANIM_COUNT);
        }
        draw_battery_stacked(p, 624, 10, s, battery, &c_white, &c_label);

        /* Bottom cinema strip (y = 426..479): STBY left, format, active mods (white, blank if none), EV scale right.
         * Zero vertical separator bars. */
        if (!hide_bottom) {
            box(p, 0, 426, 640, 54, strip);
            box(p, 0, 426, 640, 1, &c_edge);

            /* Far Left: STBY / REC tally */
            dot8(p, 16, 449, recording ? &c_red : &c_green);
            text_draw(p, 30, 446, 102, recording ? "REC" : "STBY", F_MD, 1, 1,
                      recording ? &c_red : &c_green);

            /* Shooting format / record setting */
            struct astra_item fmt_it, rec_it;
            const char *fmt_s = astra_registry_item(s, ASTRA_VIDEO, 0u, &fmt_it)
                                ? astra_registry_value(s, &fmt_it) : "--";
            const char *rec_s = astra_registry_item(s, ASTRA_VIDEO, 1u, &rec_it)
                                ? astra_registry_value(s, &rec_it) : "--";
            text_draw(p, 112, 436, 238, str_eq(fmt_s, "--") ? "FORMAT" : fmt_s,
                      F_XS, 1, 1, &c_label);
            text_draw(p, 112, 452, 238, rec_s, F_MD, 0, 0, &c_white);

            /* Center space between shooting mode and EV scale: active mods in white (blank if none) */
            if (active_mods_text(s, mods)) {
                int msz = text_width(mods, F_MD, 0, 0) > 226 ? F_XS : F_MD;
                text_draw(p, 246, 436, 478, "MODS", F_XS, 1, 1, &c_label);
                text_draw(p, 246, msz == F_XS ? 455 : 452, 478, mods, msz, 0, 0, &c_white);
            }

            /* Far Right: Taller EV Stop Meter (or Focus Mode if Stop Meter toggled Off) */
            if (ASTRA_STOP_METER_ON(s)) {
                draw_stop_meter(p, 486, 436, 138, s);
            } else {
                struct astra_item af_it;
                const char *af_s = astra_registry_item(s, ASTRA_CAMERA, 3u, &af_it)
                                   ? astra_registry_value(s, &af_it) : "--";
                if (!str_eq(af_s, "--")) {
                    text_draw(p, 490, 436, 624, "FOCUS", F_XS, 1, 1, &c_label);
                    text_draw(p, 490, 452, 624, af_s, F_MD, 0, 0, &c_white);
                }
            }
        }

        if (recording && ASTRA_TALLY_ON(s)) {
            unsigned style = ASTRA_TALLY_STYLE(s);
            if (style == 1u) corners(p, 4, 60, 632, 360, 28, 3, &c_red);
            else if (style == 2u) box(p, 0, 0, 640, 4, &c_red);
            else frame(p, 0, 0, 640, 480, 3, &c_red);
        }
    } else {
        /* PHOTO MODE (3:2 full-frame live view y = 0..425, zero top bar). */
        if (!hide_bottom) {
            draw_frame_overlays(p, s, 0, 426);
            draw_histogram(p, 16, 416, 38, s);
        }

        if (!hide_bottom) {
            box(p, 0, 426, 640, 54, strip);
            box(p, 0, 426, 640, 1, &c_edge);

            hud_metric(p, s, &c_white, 16,  112, 434, "SHUTTER", shutter,  ASTRA_ANIM_SHUTTER);
            hud_metric(p, s, &c_white, 118, 196, 434, "IRIS",    aperture, ASTRA_ANIM_APERTURE);
            hud_metric(p, s, &c_white, 204, 294, 434, "ISO",     iso,      ASTRA_ANIM_ISO);

            char film[32];
            if (active_film_sim_text(s, film)) {
                int fsz = text_width(film, F_MD, 0, 0) > 134 ? F_XS : F_MD;
                text_draw(p, 302, 436, 438, "FILM", F_XS, 1, 1, &c_label);
                text_draw(p, 302, fsz == F_XS ? 455 : 452, 438, film, fsz, 0, 0, &c_white);
            }

            if (ASTRA_STOP_METER_ON(s)) draw_stop_meter(p, 444, 436, 120, s);
            draw_battery_stacked(p, 628, 436, s, battery, &c_white, &c_label);
        }
    }
    (void)t;
}

#include "astra_menu_draw.inc"

static void quick(struct painter *p, const struct astra_state *s, const struct astra_theme *t)
{
    /* Low-profile bottom drawer (y = 334..479): unified solid-white focus highlight,
     * left-aligned header-style cells, monochrome On/Off, blank empty slots. */
    static const struct astra_color c_fn_lbl_sel = {66, 74, 88, 255};
    box(p, 0, 334, 640, 146, &c_drawer);
    box(p, 0, 334, 640, 1, &c_drawer_line);

    for (unsigned i = 0; i < ASTRA_FN_SLOTS; ++i) {
        int x = (int)(i & 3u) * (int)ASTRA_FN_W;
        int y = (int)ASTRA_FN_Y + (int)(i >> 2) * (int)ASTRA_FN_H;
        int cx = x + 1, cy = y + 1, cw = (int)ASTRA_FN_W - 2, ch = (int)ASTRA_FN_H - 2;
        int focused = (i == s->fn_slot);

        box(p, cx, cy, cw, ch, focused ? &c_white : &c_cell);

        struct astra_item item;
        if (astra_registry_binding(s, s->fn_slots[i], &item)) {
            const char *val = astra_registry_value(s, &item);
            int is_off = str_eq(val, "Off");
            const struct astra_color *lcol = focused ? &c_fn_lbl_sel : &c_label;
            const struct astra_color *vcol = focused ? &c_inv_dark_ink : (is_off ? &c_muted : &c_white);
            text_draw(p, cx + 10, cy + 13, cx + cw - 6, item.label, F_XS, 0, 1, lcol);
            text_draw(p, cx + 10, cy + 33, cx + cw - 6, val, F_MD, 0, 0, vcol);
        }
    }
    (void)t;
}

/* Draw a pixel-art rounded pill fill (4-step radius-10 corners) using horizontal strips. */
static void rounded_pill(struct painter *p, int x, int y, int w, int h,
                         const struct astra_color *c)
{
    if (w < 20 || h < 20) { box(p, x, y, w, h, c); return; }
    box(p, x + 8, y,     w - 16, 2, c);
    box(p, x + 5, y + 2, w - 10, 2, c);
    box(p, x + 3, y + 4, w - 6,  2, c);
    box(p, x + 2, y + 6, w - 4,  2, c);
    box(p, x,     y + 8, w,      h - 16, c);
    box(p, x + 2, y + h - 8, w - 4,  2, c);
    box(p, x + 3, y + h - 6, w - 6,  2, c);
    box(p, x + 5, y + h - 4, w - 10, 2, c);
    box(p, x + 8, y + h - 2, w - 16, 2, c);
}

/* Cartoony comic-book speech bubble (1-line or 2-line) with bold ink outline,
 * offset pop shadow, glossy corner shine, and a curved 3-step pointer tail. */
static void draw_cartoon_bubble(struct painter *p, int bx, int by, int bw, int bh,
                                int tail_x, const char *line1, const char *line2,
                                const struct astra_theme *t, int is_light)
{
    static const struct astra_color c_ink     = {20, 24, 34, 255};
    static const struct astra_color c_fill    = {252, 253, 255, 255};
    static const struct astra_color c_shine   = {224, 234, 248, 255};
    static const struct astra_color c_sh_lt   = {196, 206, 222, 255};
    const struct astra_color *shadow = is_light ? &c_sh_lt : &t->accent_primary;

    /* 1. Offset cartoon pop shadow (+4, +4) */
    rounded_pill(p, bx + 4, by + 4, bw, bh, shadow);

    /* 2. Thick 2px cartoon ink silhouette (outer rounded pill) */
    rounded_pill(p, bx - 2, by - 2, bw + 4, bh + 4, &c_ink);

    /* 3. Curved comic tail outer ink (pointing down-left toward pet) */
    box(p, tail_x - 8, by + bh,      18, 5, &c_ink);
    box(p, tail_x - 10, by + bh + 5, 14, 5, &c_ink);
    box(p, tail_x - 12, by + bh + 10, 9, 4, &c_ink);
    box(p, tail_x - 13, by + bh + 14, 5, 3, &c_ink);

    /* 4. Crisp white plush interior fill */
    rounded_pill(p, bx, by, bw, bh, &c_fill);

    /* 5. Curved comic tail white interior (seamlessly merges into bubble!) */
    box(p, tail_x - 5, by + bh - 2,  12, 6, &c_fill);
    box(p, tail_x - 7, by + bh + 4,   9, 5, &c_fill);
    box(p, tail_x - 9, by + bh + 9,   5, 4, &c_fill);
    box(p, tail_x - 10, by + bh + 13, 2, 2, &c_fill);

    /* 6. Subtle top-left cartoon glossy highlight */
    box(p, bx + 12, by + 5, 14, 2, &c_shine);
    box(p, bx + 8,  by + 8,  4, 2, &c_shine);

    /* 7. Bold comic text centered inside the bubble (1 or 2 balanced lines) */
    if (line2 && line2[0]) {
        text_center(p, bx + 14, bx + bw - 14, by + 13, line1, F_MD, 0, 0, &c_ink);
        text_center(p, bx + 14, bx + bw - 14, by + 39, line2, F_MD, 0, 0, &c_ink);
    } else {
        text_center(p, bx + 14, bx + bw - 14, by + 16, line1, F_MD, 0, 0, &c_ink);
    }
}

/* Tiny pixel-art photo thumbnail hopping into the Tamagotchi's mouth during real USB I/O. */
static void draw_hopping_photo(struct painter *p, int x, int y)
{
    static const struct astra_color c_ink   = { 20,  24,  34, 255};
    static const struct astra_color c_paper = {250, 252, 255, 255};
    static const struct astra_color c_sky   = { 56, 189, 248, 255};
    static const struct astra_color c_hill  = { 34, 197,  94, 255};
    static const struct astra_color c_sun   = {251, 191,  36, 255};
    box(p, x - 1, y - 1, 18, 16, &c_ink);
    box(p, x,     y,     16, 14, &c_paper);
    box(p, x + 2, y + 2, 12,  8, &c_sky);
    box(p, x + 10, y + 3, 3,  3, &c_sun);
    box(p, x + 2, y + 7,  7,  3, &c_hill);
    box(p, x + 7, y + 8,  7,  2, &c_hill);
}

/* Themed USB Connected screen: open seamless canvas, top-left battery %,
 * centered Arial Rounded Bold "USB Connected" title, random-spawn floating Tamagotchi,
 * real /proc/diskstats hopping photos when transferring, and cartoony speech bubbles. */
static void draw_usb_screen(struct painter *p, const struct astra_state *s,
                            const struct astra_theme *t)
{
    static const struct astra_color c_glass_bg  = {10, 14, 22, 255};
    static const char usb_bubbles[19][2][44] = {
        {"don't forget about your lens cap", ""},
        {"i'm here too, don't worry", ""},
        {"snap snap snap", ""},
        {"you only use your camera", "for me, right?"},
        {"sony feared me so they kept me", "away, thank you"},
        {"cool people mod their cameras", ""},
        {"what's the weather in New York?", "i don't know either"},
        {"let me know if you need anything.", "i won't be here to help"},
        {"thanks for the fit", ""},
        {"i can tell you're better with", "shooting than feeding me"},
        {"might delete your video, might not", ""},
        {"if you really loved me", "you'd give me root access"},
        {"HELP! HELP! THEY'RE ABUSING ME!", "just kidding. or am i?"},
        {"do i know you?", ""},
        {"i'm stuck in here with no food or water.", "lucky for me i don't need either"},
        {"you know i can see you", "through the screen"},
        {"i'll limit your transfer rate if", "i feel you don't feed me enough"},
        {"nice photo, maybe i'll steal it", ""},
        {"my eyes are up here", ""}
    };

    unsigned tid = ASTRA_THEME(s);
    int is_glass = (tid == ASTRA_THEME_LIQUID_GLASS);
    int is_light = (tid == ASTRA_THEME_POLAR_WHITE);
    const struct astra_color *bg = is_glass ? &c_glass_bg : &t->canvas;
    uint32_t flags = astra_pet_live_flags(s);
    uint32_t seed  = astra_usb_seed(s);

    /* 1. Seamless open themed canvas (no top/bottom divider bars or footer text) */
    box(p, 0, 0, 640, 480, bg);

    /* 2. Top-left segmented battery icon + % (matches Live View & Menu header) */
    int has_bat = (s->valid & ASTRA_VALID_BATTERY) != 0u;
    unsigned pct = has_bat ? (s->battery_pct > 100u ? 100u : s->battery_pct) : 0u;
    draw_battery_icon(p, 20, 26, s, &t->text_primary, &t->text_muted);
    char bstr[12];
    if (has_bat) {
        number(bstr, pct);
        unsigned bn = 0u; while (bstr[bn]) ++bn;
        bstr[bn++] = '%'; bstr[bn] = 0;
    } else {
        bstr[0] = '-'; bstr[1] = '-'; bstr[2] = '%'; bstr[3] = 0;
    }
    text_draw(p, 56, 21, 168, bstr, F_LG, 0, 0, battery_text_color(s, &t->text_primary));

    /* 3. Centered "USB Connected" title halfway to top (Arial Rounded Bold 32pt) */
    int tx = (640 - ASTRA_USB_TITLE_W) >> 1;
    int ty = 78;
    dot8(p, tx - 18, ty + 9, &t->accent_primary);
    for (unsigned i = 0; i < ASTRA_USB_TITLE_COUNT; ++i) {
        uint32_t r = astra_usb_title_rects[i];
        box(p, tx + (int)(r & 0xffu), ty + (int)((r >> 8) & 0xffu),
            (int)((r >> 16) & 0xffu), (int)((r >> 24) & 0xffu), &t->text_primary);
    }
    if (flags & ASTRA_PET_STUFFED) {
        text_center(p, 180, 460, ty + 34, "Card nearly full", F_XS, 1, 0, &t->accent_primary);
    }

    /* 4. Random-spawn Tamagotchi (fresh random spot on every USB plug-in, stays put
     * with a crisp 2-frame idle breathing bounce so it never looks choppy or burns battery). */
    int pet_x = 104 + (int)udiv((seed & 511u) * 368u, 511u);
    int base_y = 264 + (int)udiv(((seed >> 9) & 255u) * 68u, 255u);
    int bounce = ((s->tick_ms >> 9) & 1u) ? -3 : 0;
    int pet_y = base_y + bounce;

    /* Soft shadow anchored beneath the Tamagotchi (subtly tightens on the bounce frame) */
    int sh_w = bounce ? 38 : 44;
    box(p, pet_x + 32 - (sh_w >> 1), base_y + 72, sh_w, 3, &t->divider);

    /* User's customized 64x64 Tamagotchi (species, palette, dynamic hat, moods) */
    draw_pet_hero(p, pet_x, pet_y, s);

    /* Eating files: smooth 15 Hz hopping photos ONLY during real /proc/diskstats I/O! */
    if (flags & ASTRA_PET_XFER) {
        for (unsigned k = 0u; k < 2u; ++k) {
            uint32_t ph = ((s->tick_ms >> 3) + k * 64u) & 127u; /* 0..127 -> smooth arc to mouth */
            int dist = 104 - (int)udiv(ph * 72u, 127u);
            uint32_t arc = udiv(ph * (127u - ph) * 34u, 4032u);
            int fx = pet_x + 30 + dist;
            if (pet_x > 420) fx = pet_x + 24 - dist;
            int fy = pet_y + 30 - (int)arc;
            draw_hopping_photo(p, fx, fy);
        }
    }

    /* 5. Cartoony Speech Bubble: ONE randomly chosen line per USB plug-in! */
    uint32_t msg_seed = (seed >> 17) ^ (seed & 0x1ffffu);
    uint32_t msg_idx = msg_seed - udiv(msg_seed, 19u) * 19u;
    const char *line1 = usb_bubbles[msg_idx][0];
    const char *line2 = usb_bubbles[msg_idx][1];
    int two_lines = line2[0] != 0;

    int tw1 = text_width(line1, F_MD, 0, 0);
    int tw2 = two_lines ? text_width(line2, F_MD, 0, 0) : 0;
    int tw = tw1 > tw2 ? tw1 : tw2;
    int bw = tw + 44;
    if (bw < 164) bw = 164;
    if (bw > 560) bw = 560;
    int bh = two_lines ? 72 : 50;
    int bx = pet_x + 36 - (bw >> 1);
    if (bx < 20) bx = 20;
    if (bx + bw > 620) bx = 620 - bw;
    int by = base_y - bh - 32;
    if (by < 120) by = 120;

    int tail_x = pet_x + 40;
    if (tail_x < bx + 28) tail_x = bx + 28;
    if (tail_x > bx + bw - 24) tail_x = bx + bw - 24;

    draw_cartoon_bubble(p, bx, by, bw, bh, tail_x, line1, line2, t, is_light);
}

unsigned astra_draw(const struct astra_state *s, void *canvas, astra_fill_fn fill)
{
    if (!s || !s->active) return 0;
    struct astra_theme scratch;
    const struct astra_theme *theme = resolve_theme(s, &scratch);
    struct painter p = {canvas, fill, 0, 0};
    if (s->usb) {
        if (ASTRA_USB_STOCK(s)) return 0;
        draw_usb_screen(&p, s, theme);
        return p.commands;
    }
    if (s->view == ASTRA_MENU) {
        menu(&p, s, theme);
    } else if (s->view == ASTRA_FN) {
        live(&p, s, theme, 1);
        quick(&p, s, theme);
    } else {
        live(&p, s, theme, 0);
    }
    return p.commands;
}
