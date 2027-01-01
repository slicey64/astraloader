/* AstraUI Swiss-Minimalist Cinema Menu Renderer (640x480).
 *
 * Architectural Grid:
 *   - Top Exposure Bar:  y = 0..59   (60 px, matching Live View telemetry)
 *   - Left Sidebar:      x = 0..135  (136 px, 60 px/item, Setup pinned to bottom)
 *   - Vertical Divider:  x = 136     (1 px line)
 *   - Right Pane Rows:   x = 137..639, y = 60..479 (7 x 60 px exact, ~20 px type, 16 px padding)
 *
 * Strictly zero cards, boxes, item borders, rounded corners, shadows, gradients,
 * icons, toggle switches, accent stripes, page counters, or "--" placeholders. */
#include "astra_pet_sprite.h"

static const char tab_titles[ASTRA_TABS][12] = {
    "Video", "Photo", "Look", "Mods", "Setup"
};
static const char pet_species_names[4][8] = {"Cat", "Robo", "Dino", "Ghost"};
static const char pet_color_names[5][10]  = {"Mint", "Coral", "Gold", "Cyan", "Violet"};
static const char pet_hat_names[7][8]     = {"Auto", "Cap", "Shades", "Bow", "Cinema", "Crown", "None"};
static const char pet_action_names[5][10] = {"Feed", "Play", "Species", "Color", "Hat"};

/* Pet palette rows: [0]=body, [1]=shade, [2]=highlight */
static const struct astra_color pet_palettes[5][3] = {
    {{ 52, 211, 153, 255}, { 16, 148, 104, 255}, {167, 243, 208, 255}}, /* Mint */
    {{251, 113, 133, 255}, {206,  48,  84, 255}, {254, 205, 211, 255}}, /* Coral */
    {{251, 191,  36, 255}, {204, 130,   8, 255}, {254, 243, 199, 255}}, /* Gold */
    {{ 56, 189, 248, 255}, {  8, 132, 199, 255}, {186, 230, 253, 255}}, /* Cyan */
    {{167, 139, 250, 255}, {116,  72, 218, 255}, {221, 214, 254, 255}}, /* Violet */
};

static const struct astra_color pet_fixed_cols[4] = {
    { 15,  19,  28, 255}, /* 0: outline */
    { 18,  22,  32, 255}, /* 1: eye dark */
    {255, 255, 255, 255}, /* 2: eye white */
    {255, 138, 168, 255}  /* 3: cheek blush */
};
static const struct astra_color hat_fixed_cols[5] = {
    { 15,  19,  28, 255}, /* 0: outline */
    {251, 191,  36, 255}, /* 1: gold */
    {244,  63,  94, 255}, /* 2: coral red */
    {255, 255, 255, 255}, /* 3: shine white */
    { 59, 130, 246, 255}  /* 4: nightcap blue */
};

static const struct astra_color c_inv_dark_ink  = { 10,  12,  16, 255};
static const struct astra_color c_inv_light_ink = {255, 255, 255, 255};
static const struct astra_color c_scrim_dk      = {  0,   0,   0, 145};
static const struct astra_color c_scrim_lt      = {235, 240, 247, 168};

static void text_rect_cost(const char *text, int font, unsigned *core_out, unsigned *aa_out)
{
    unsigned core = 0u, aa = 0u;
    if (text && text[0]) {
        const uint16_t *off = font == F_MD ? astra_md_off : astra_xs_off;
        const uint32_t *rects = font == F_MD ? astra_md_rects : astra_xs_rects;
        for (unsigned n = 0u; text[n] && n < 31u; ++n) {
            unsigned ch = (unsigned)(unsigned char)text[n];
            if (ch >= ASTRA_FONT_FIRST && ch < ASTRA_FONT_FIRST + ASTRA_FONT_COUNT) {
                unsigned k = ch - ASTRA_FONT_FIRST;
                for (unsigned j = off[k]; j < off[k + 1u]; ++j) {
                    if (rects[j] & 0x80000000u) ++aa;
                    else ++core;
                }
            }
        }
    }
    if (core_out) *core_out = core;
    if (aa_out) *aa_out = aa;
}

/* Budgeted text renderer: never sacrifices a core character for AA fringe rects. */
static unsigned menu_text_ex(struct painter *p, int x, int y, int right, const char *text,
                             int font, unsigned budget, int align_right,
                             const struct astra_color *ink, int allow_aa)
{
    if (!text || !text[0]) return 0u;
    const uint16_t *off = font == F_MD ? astra_md_off : astra_xs_off;
    const uint32_t *rects = font == F_MD ? astra_md_rects : astra_xs_rects;
    char short_text[34];
    unsigned n = 0u, core_used = 0u, aa_used = 0u;
    while (text[n] && n < 31u) {
        unsigned ch = (unsigned)(unsigned char)text[n], c_cost = 0u, a_cost = 0u;
        if (ch >= ASTRA_FONT_FIRST && ch < ASTRA_FONT_FIRST + ASTRA_FONT_COUNT) {
            unsigned k = ch - ASTRA_FONT_FIRST;
            for (unsigned j = off[k]; j < off[k + 1u]; ++j) {
                if (rects[j] & 0x80000000u) ++a_cost;
                else ++c_cost;
            }
        }
        if (core_used + c_cost > budget) break;
        core_used += c_cost;
        aa_used += a_cost;
        short_text[n] = text[n];
        ++n;
    }
    if (text[n] && n >= 2u) { short_text[n - 2u] = '.'; short_text[n - 1u] = '.'; }
    short_text[n] = 0;
    int use_aa = allow_aa && (font != F_XS) && (core_used + aa_used <= budget);
    if (align_right) text_right_ex(p, x, right, y, short_text, font, 0, 0, ink, use_aa);
    else text_draw_ex(p, x, y, right, short_text, font, 0, 0, ink, use_aa);
    return core_used + (use_aa ? aa_used : 0u);
}

static unsigned menu_text(struct painter *p, int x, int y, int right, const char *text,
                          int font, unsigned budget, int align_right, const struct astra_color *ink)
{
    return menu_text_ex(p, x, y, right, text, font, budget, align_right, ink, 1);
}

/* Strip "--" placeholders completely per design spec. */
static const char *clean_val(const char *v)
{
    if (!v || !v[0] || (v[0] == '-' && v[1] == '-' && v[2] == 0)) return "";
    return v;
}

static const char *menu_value(const struct astra_state *s, const struct astra_item *item, int group)
{
    if ((group && (s->tab == ASTRA_SETTINGS || s->tab == ASTRA_CAMERA || s->tab == ASTRA_MODS)) ||
        item->backend == ASTRA_UNAVAILABLE)
        return clean_val(item->value);
    return clean_val(astra_registry_value(s, item));
}

/* Top 60px Exposure Bar (y = 0..59), matching Live View telemetry with zero boxes/icons. */
static void draw_exposure_bar(struct painter *p, const struct astra_state *s,
                              const struct astra_theme *t)
{
    box(p, 0, 0, 640, 59, &t->rail_bg);
    box(p, 0, 59, 640, 1, &t->divider);

    char iso[16], shutter[32], aperture[16], battery[16], fps[8], rec[12];
    int video = (s->valid & ASTRA_VALID_MODE) && s->mode;
    int recording = (s->valid & ASTRA_VALID_REC) && s->recording;

    iso[0] = shutter[0] = aperture[0] = battery[0] = fps[0] = 0;
    if (s->valid & ASTRA_VALID_ISO) {
        if (s->iso == 0u) { iso[0] = 'A'; iso[1] = 'U'; iso[2] = 'T'; iso[3] = 'O'; iso[4] = 0; }
        else number(iso, s->iso);
    }
    if ((s->valid & ASTRA_VALID_SHUTTER) && s->shutter_den) shutter_text(shutter, s);
    if (s->valid & ASTRA_VALID_APERTURE) aperture_text(aperture, s->aperture_tenths);
    if (s->valid & ASTRA_VALID_BATTERY) {
        number(battery, s->battery_pct > 100u ? 100u : s->battery_pct);
        unsigned n = 0u; while (battery[n]) ++n;
        battery[n] = '%'; battery[n + 1u] = 0;
    }
    uint32_t live_fps = astra_sony_fps(s);
    if (live_fps) number(fps, live_fps);

    if (video) {
        /* Keep top bar crisp core in Menu so 100% of menu rows fit untruncated with smooth AA. */
        int bar_aa = 0;
        text_draw(p, 16,  10, 64,  "FPS",     F_XS, 1, 1, &t->text_muted);
        if (fps[0]) text_draw_ex(p, 16, 26, 64, fps, F_LG, 0, 0, &t->text_primary, bar_aa);

        text_draw(p, 72,  10, 164, "SHUTTER", F_XS, 1, 1, &t->text_muted);
        if (shutter[0]) text_draw_ex(p, 72, 26, 164, shutter, F_LG, 0, 0, &t->text_primary, bar_aa);

        text_draw(p, 172, 10, 244, "IRIS",    F_XS, 1, 1, &t->text_muted);
        if (aperture[0]) text_draw_ex(p, 172, 26, 244, aperture, F_LG, 0, 0, &t->text_primary, bar_aa);

        if (s->valid & ASTRA_VALID_REC_TIME) clock_text(rec, s->rec_seconds);
        else {
            rec[0] = '0'; rec[1] = '0'; rec[2] = ':'; rec[3] = '0';
            rec[4] = '0'; rec[5] = ':'; rec[6] = '0'; rec[7] = '0'; rec[8] = 0;
        }
        text_center(p, 250, 390, 10, recording ? "REC" : "TC", F_XS, 1, 1, recording ? &c_red : &t->text_muted);
        text_draw_ex(p, 250 + (140 - text_width(rec, F_LG, 0, 0)) / 2, 26, 390, rec, F_LG, 0, 0,
                     recording ? &c_red : &t->text_primary, bar_aa && p->commands < 520u);

        text_draw(p, 398, 10, 480, "ISO", F_XS, 1, 1, &t->text_muted);
        if (iso[0]) text_draw_ex(p, 398, 26, 480, iso, F_LG, 0, 0, &t->text_primary, bar_aa && p->commands < 520u);

        struct astra_item pp_it;
        const char *pp_s = astra_registry_item(s, ASTRA_LOOK, 0u, &pp_it)
                           ? clean_val(astra_registry_value(s, &pp_it)) : "";
        if (pp_s[0]) {
            text_draw(p, 488, 10, 554, "LOOK", F_XS, 1, 1, &t->text_muted);
            text_draw_ex(p, 488, 26, 554, pp_s, F_LG, 0, 0, &t->text_primary, bar_aa && p->commands < 520u);
        }

        if (battery[0]) draw_battery_stacked(p, 624, 11, s, battery, &t->text_primary, &t->text_muted);
    } else {
        /* Keep top bar crisp core in Menu so 100% of menu rows fit untruncated with smooth AA. */
        int bar_aa = 0;
        text_draw(p, 16, 10, 134, "SHUTTER", F_XS, 1, 1, &t->text_muted);
        if (shutter[0]) text_draw_ex(p, 16, 26, 134, shutter, F_LG, 0, 0, &t->text_primary, bar_aa);

        text_draw(p, 146, 10, 246, "IRIS", F_XS, 1, 1, &t->text_muted);
        if (aperture[0]) text_draw_ex(p, 146, 26, 246, aperture, F_LG, 0, 0, &t->text_primary, bar_aa);

        text_draw(p, 258, 10, 368, "ISO", F_XS, 1, 1, &t->text_muted);
        if (iso[0]) text_draw_ex(p, 258, 26, 368, iso, F_LG, 0, 0, &t->text_primary, bar_aa && p->commands < 520u);

        char film[32];
        if (active_film_sim_text(s, film)) {
            int fsz = text_width(film, F_MD, 0, 0) > 164 ? F_XS : F_MD;
            text_draw(p, 380, 10, 548, "FILM", F_XS, 1, 1, &t->text_muted);
            text_draw_ex(p, 380, fsz == F_XS ? 31 : 29, 548, film, fsz, 0, 0, &t->text_primary, bar_aa && p->commands < 520u);
        }

        if (battery[0]) draw_battery_stacked(p, 624, 11, s, battery, &t->text_primary, &t->text_muted);
    }
}

/* Pure solid inverted block fill & text ink per theme (zero stripes/borders/shadows). */
static void hero_colors(const struct astra_state *s, const struct astra_theme *t,
                        const struct astra_color **bg, const struct astra_color **ink)
{
    unsigned tid = ASTRA_THEME(s);
    if (tid == ASTRA_THEME_CUSTOM) {
        *bg  = &t->accent_primary;
        *ink = &c_inv_dark_ink;
    } else if (tid == ASTRA_THEME_POLAR_WHITE) {
        *bg  = &t->text_primary;
        *ink = &c_inv_light_ink;
    } else {
        *bg  = &t->text_primary;
        *ink = &c_inv_dark_ink;
    }
}

static void draw_pet_hero(struct painter *p, int x, int y, const struct astra_state *s);

/* Left 136px Sidebar (x = 0..135, y = 60..479, 60px per item, Setup pinned bottom). */
static void draw_sidebar(struct painter *p, const struct astra_state *s,
                         const struct astra_theme *t, int is_light)
{
    box(p, 0, 60, 136, 420, &t->rail_bg);
    box(p, 136, 60, 1, 420, &t->divider);

    const struct astra_color *hero_bg, *hero_ink;
    hero_colors(s, t, &hero_bg, &hero_ink);

    unsigned active_tab = s->rail_focus ? s->rail_tab : s->tab;
    if (active_tab >= ASTRA_TABS) active_tab = 0u;
    int active_y = (active_tab == ASTRA_SETTINGS) ? 420 : (int)(60u + active_tab * 60u);
    if (s->rail_focus) active_y = astra_menu_anim_value(s, ASTRA_ANIM_RAIL, active_y);

    /* Full-width solid block: bright inverted when sidebar has focus, calm tinted when content has focus. */
    box(p, 0, active_y, 136, 60, s->rail_focus ? hero_bg : &t->card_sel);

    for (unsigned i = 0; i < ASTRA_TABS; ++i) {
        int y = (i == ASTRA_SETTINGS) ? 420 : (int)(60u + i * 60u);
        int selected = (i == active_tab);
        const struct astra_color *ink;
        if (selected && s->rail_focus) ink = hero_ink;
        else if (selected) ink = &t->text_primary;
        else if (s->popup) ink = &t->text_muted;
        else ink = &t->text_secondary;
        text_draw_ex(p, 16, y + 21, 128, tab_titles[i], F_MD, 0, 0, ink, (!s->popup) && selected);
    }
    /* Card-almost-full cameo in the open sidebar gap (y=304..416), strictly OFF Live View. */
    if ((astra_pet_live_flags(s) & ASTRA_PET_STUFFED) && !s->popup) {
        draw_pet_hero(p, 36, 316, s);
        text_center(p, 4, 132, 392, "Card full", F_XS, 0, 0, &t->accent_primary);
    }
    if (s->popup) {
        box(p, 0, 60, 136, 420, is_light ? &c_scrim_lt : &c_scrim_dk);
    }
}

/* Resolve which sprite hat index (0..5) to wear, or -1 for bare head:
 * Sprite table: 0=Crown, 1=Cap, 2=Shades, 3=Bow, 4=Cinema, 5=Nightcap.
 * User slots:   0=Auto, 1=Cap, 2=Shades, 3=Bow, 4=Cinema, 5=Crown, 6=None. */
static int resolve_hat_sprite(const struct astra_state *s, uint32_t flags)
{
    unsigned pref = ASTRA_PET_HAT(s);
    if (pref == 6u) return -1;
    if (pref >= 1u && pref <= 5u && astra_pet_hat_unlocked(s, pref)) {
        static const int8_t map[6] = {-1, 1, 2, 3, 4, 0};
        return (int)map[pref];
    }
    /* Auto mode: Nightcap after midnight > OpenGate Cinema hat > FilmSims Shades > highest earned */
    if (flags & ASTRA_PET_NIGHT)    return 5;
    if (flags & ASTRA_PET_OPENGATE) return 4;
    if (flags & ASTRA_PET_FILMSIMS) return 2;
    if (astra_pet_hat_unlocked(s, 5u)) return 0; /* Crown */
    if (astra_pet_hat_unlocked(s, 4u)) return 4; /* Cinema */
    if (astra_pet_hat_unlocked(s, 3u)) return 3; /* Bow */
    if (astra_pet_hat_unlocked(s, 2u)) return 2; /* Shades */
    if (astra_pet_hat_unlocked(s, 1u)) return 1; /* Cap */
    return -1;
}

/* BIG 64x64 pixel-art customizable Tamagotchi + dynamic hat + camera mood renderer. */
static void draw_pet_hero(struct painter *p, int x, int y, const struct astra_state *s)
{
    static const struct astra_color c_sweat   = { 56, 189, 248, 255};
    static const struct astra_color c_zzz     = {165, 180, 252, 255};
    static const struct astra_color c_puffed  = {255, 118, 152, 255};
    static const struct astra_color c_mouth   = { 30,  22,  34, 255};

    uint32_t flags   = astra_pet_live_flags(s);
    unsigned species = ASTRA_PET_SPECIES(s);
    unsigned pal_idx = ASTRA_PET_COLOR(s);
    unsigned frame_i = (s->tick_ms >> 9) & 1u;
    unsigned slot    = (species << 1) | frame_i;

    for (unsigned i = pet_offsets[slot]; i < pet_offsets[slot + 1u]; ++i) {
        uint32_t r = pet_runs[i];
        unsigned col = (r >> 24) & 7u;
        const struct astra_color *cc;
        if (col >= 1u && col <= 3u) cc = &pet_palettes[pal_idx][col - 1u];
        else cc = &pet_fixed_cols[(col >= 4u && col <= 6u) ? (col - 3u) : 0u];
        int rx = (int)(r & 255u) * 4;
        int ry = (int)((r >> 8) & 255u) * 4;
        int rw = (int)((r >> 16) & 255u) * 4;
        box(p, x + rx, y + ry, rw, 4, cc);
    }

    /* Stuffed cheeks when SD card is nearly full (<10% free) */
    if (flags & ASTRA_PET_STUFFED) {
        int cy = y + 32 + (frame_i ? 4 : 0);
        box(p, x + 4,  cy, 10, 6, &c_puffed);
        box(p, x + 50, cy, 10, 6, &c_puffed);
    }

    /* Munching open mouth animation during real USB transfer bursts */
    if ((flags & ASTRA_PET_XFER) && ((s->tick_ms >> 7) & 1u)) {
        int my = y + 34 + (frame_i ? 4 : 0);
        box(p, x + 26, my, 12, 8, &c_mouth);
        box(p, x + 28, my + 4, 8, 4, &c_puffed);
    }

    /* Dynamic hat (manual unlocked choice or Auto: Nightcap / OpenGate / FilmSims / Milestone) */
    int hi = resolve_hat_sprite(s, flags);
    if (hi >= 0 && hi < 6) {
        int hy = y + (frame_i ? 4 : 0);
        if (hi != 2) hy -= 12; /* Shades sit over eyes; hats sit on top of head */
        for (unsigned i = hat_offsets[hi]; i < hat_offsets[hi + 1u]; ++i) {
            uint32_t r = hat_runs[i];
            unsigned col = (r >> 24) & 7u;
            if (col >= 5u) col = 0u;
            int rx = (int)(r & 255u) * 4;
            int ry = (int)((r >> 8) & 255u) * 4;
            int rw = (int)((r >> 16) & 255u) * 4;
            box(p, x + rx, hy + ry, rw, 4, &hat_fixed_cols[col]);
        }
    }

    /* Camera-hot sweat drop (real Sony @M05F thermal caution) */
    if (flags & ASTRA_PET_HOT) {
        int dy = (int)((s->tick_ms >> 7) & 7u);
        box(p, x + 58, y + 10 + dy, 4, 4, &c_sweat);
        box(p, x + 56, y + 14 + dy, 8, 6, &c_sweat);
        box(p, x + 58, y + 15 + dy, 2, 2, &hat_fixed_cols[3]);
    }

    /* Sleepy floating "zZ" on low battery (<=20%) */
    if (flags & ASTRA_PET_SLEEPY) {
        int bob = frame_i ? -3 : 0;
        text_draw(p, x + 56, y - 4 + bob, x + 92, "zZ", F_XS, 1, 0, &c_zzz);
    }
}

static void draw_hairline_meter(struct painter *p, int x, int y, int w, const char *label,
                                unsigned val, const struct astra_color *fill_c,
                                const struct astra_theme *t)
{
    char pct[12];
    if (val > 100u) val = 100u;
    number(pct, val);
    unsigned n = 0u; while (pct[n]) ++n;
    pct[n++] = '%'; pct[n] = 0;
    text_draw(p, x, y, x + 110, label, F_XS, 0, 0, &t->text_muted);
    text_right(p, x + w - 48, x + w, y, pct, F_XS, 0, 0, &t->text_primary);
    box(p, x, y + 18, w, 2, &t->divider);
    unsigned fw = udiv(val * (unsigned)w, 100u);
    if (fw) box(p, x, y + 18, (int)fw, 2, fill_c);
}

/* Swiss-minimal right-pane Tamagotchi Studio (x = 137..639, y = 60..479). */
static void draw_pet_pane(struct painter *p, const struct astra_state *s,
                          const struct astra_theme *t)
{
    const struct astra_color *hero_bg, *hero_ink;
    hero_colors(s, t, &hero_bg, &hero_ink);

    /* Top 60px context row (y = 60..119) */
    text_draw_ex(p, 153, 81, 440, "Tamagotchi", F_MD, 0, 0, &t->text_muted, p->commands < 1200u);
    text_right_ex(p, 480, 624, 81, s->pet_enabled ? "Active" : "Off", F_MD, 0, 0,
                  s->pet_enabled ? &t->text_primary : &t->text_muted, p->commands < 1200u);
    box(p, 137, 119, 503, 1, &t->divider);

    /* Clean vertical split at x = 368 */
    box(p, 368, 120, 1, 360, &t->divider);

    /* Left column (x = 137..367): HUGE 64x64 pet in open negative space + hairline stats */
    draw_pet_hero(p, 220, 162, s);

    draw_hairline_meter(p, 153, 272, 198, "Hunger", s->pet_hunger, &pet_palettes[0][0], t);
    draw_hairline_meter(p, 153, 314, 198, "Mood", s->pet_happiness, &pet_palettes[1][0], t);

    char num[16];
    number(num, s->pet_photos);
    text_draw(p, 153, 364, 260, "Shots", F_XS, 0, 0, &t->text_muted);
    text_right(p, 260, 351, 364, num, F_XS, 0, 0, &t->text_primary);

    number(num, s->pet_age_mins);
    unsigned nl = 0u; while (num[nl]) ++nl;
    if (nl < 14u) { num[nl++] = 'm'; num[nl] = 0; }
    text_draw(p, 153, 392, 260, "Age", F_XS, 0, 0, &t->text_muted);
    text_right(p, 260, 351, 392, num, F_XS, 0, 0, &t->text_primary);

    uint32_t pflags = astra_pet_live_flags(s);
    const char *mood = (pflags & ASTRA_PET_HOT)     ? "Hot!"
                     : (pflags & ASTRA_PET_SLEEPY)  ? "Sleepy"
                     : (pflags & ASTRA_PET_STUFFED) ? "Stuffed"
                     : (pflags & ASTRA_PET_NIGHT)   ? "Night"
                     : (s->pet_hunger < 30u ? "Hungry"
                     : (s->pet_happiness >= 85u ? "Ecstatic"
                     : (s->pet_happiness >= 55u ? "Happy" : "Chill")));
    text_draw(p, 153, 418, 260, "State", F_XS, 0, 0, &t->text_muted);
    text_right(p, 260, 351, 418, mood, F_XS, 0, 0, &t->text_primary);

    const char *next_hat = !astra_pet_hat_unlocked(s, 1u) ? "Cap 5"
                         : !astra_pet_hat_unlocked(s, 2u) ? "Shades 15"
                         : !astra_pet_hat_unlocked(s, 3u) ? "Bow 35"
                         : !astra_pet_hat_unlocked(s, 4u) ? "Cinema 60"
                         : !astra_pet_hat_unlocked(s, 5u) ? "Crown 100"
                         : "All";
    text_draw(p, 153, 444, 240, "Next", F_XS, 0, 0, &t->text_muted);
    text_right(p, 240, 351, 444, next_hat, F_XS, 0, 0, &t->text_secondary);

    /* Right column (x = 369..639): 5 clean 60px control rows (y = 120..419) */
    unsigned sel = s->popup_sel < ASTRA_PET_ROWS ? s->popup_sel : 0u;
    int fy = (int)ASTRA_PET_Y + (int)sel * (int)ASTRA_PET_H;
    fy = astra_menu_anim_value(s, ASTRA_ANIM_FOCUS, fy);
    box(p, 369, fy, 271, 60, s->flash ? &t->accent_primary : hero_bg);

    for (unsigned i = 0; i < ASTRA_PET_ROWS; ++i) {
        int y = (int)ASTRA_PET_Y + (int)i * (int)ASTRA_PET_H;
        int focused = (i == sel);
        int locked = (i < 2u && !s->pet_enabled);
        const struct astra_color *ink = locked ? &t->text_muted
                                      : (focused ? hero_ink : &t->text_primary);
        const struct astra_color *vink = locked ? &t->text_muted
                                       : (focused ? hero_ink : &t->text_secondary);
        text_draw_ex(p, 385, y + 21, 515, pet_action_names[i], F_MD, 0, 0, ink, p->commands < 1350u);
        const char *val = i == 0u ? "+10"
                        : i == 1u ? "+10"
                        : i == 2u ? pet_species_names[ASTRA_PET_SPECIES(s)]
                        : i == 3u ? pet_color_names[ASTRA_PET_COLOR(s)]
                        : pet_hat_names[ASTRA_PET_HAT(s)];
        text_right_ex(p, 516, 624, y + 24, val, F_XS, 0, 0, vink, 0);
        if (!focused) box(p, 369, y + 59, 271, 1, &t->divider);
    }
}

/* Swiss-minimal right-pane About view (x = 137..639, y = 60..479). */
static void draw_about_pane(struct painter *p, const struct astra_state *s,
                            const struct astra_theme *t)
{
    text_draw(p, 153, 81, 460, "About", F_MD, 0, 0, &t->text_muted);
    text_right(p, 520, 624, 84, "Menu", F_XS, 0, 0, &t->text_muted);
    box(p, 137, 119, 503, 1, &t->divider);

    unsigned total_mods = s->mod_api ? s->mod_api->count() : 0u;
    unsigned active_mods = 0u;
    for (unsigned i = 0u; i < total_mods && i < 48u; ++i) {
        struct astra_mod_info info;
        if (s->mod_api->info(i, &info) && (info.flags & ASTRA_MOD_ENABLED)) ++active_mods;
    }

    char mods_s[24], perf_s[24], tmp[12];
    unsigned n = 0u;
    number(tmp, active_mods);
    for (unsigned i = 0u; tmp[i] && n < 20u; ++i) mods_s[n++] = tmp[i];
    mods_s[n++] = ' '; mods_s[n++] = '/'; mods_s[n++] = ' ';
    number(tmp, total_mods);
    for (unsigned i = 0u; tmp[i] && n < 23u; ++i) mods_s[n++] = tmp[i];
    mods_s[n] = 0;

    n = 0u;
    number(tmp, astra_telemetry_max_draw_ms(s));
    for (unsigned i = 0u; tmp[i] && n < 18u; ++i) perf_s[n++] = tmp[i];
    perf_s[n++] = 'm'; perf_s[n++] = 's'; perf_s[n] = 0;

    static const char labels[5][14] = {
        "Camera", "Loader", "Mods active", "Max draw", "Stock menu"
    };
    for (unsigned i = 0u; i < 5u; ++i) {
        int y = 120 + (int)i * 60;
        const char *val = i == 0u ? "A7 III 4.04"
                        : i == 1u ? (s->mod_api ? "AstraLoader v2" : "Standalone")
                        : i == 2u ? (s->mod_api ? mods_s : "Offline")
                        : i == 3u ? perf_s
                        : "Hold MENU 3s";
        text_draw_ex(p, 153, y + 24, 340, labels[i], F_XS, 0, 0, &t->text_muted, 0);
        text_right_ex(p, 350, 624, y + 21, val, F_MD, 0, 0, &t->text_primary, p->commands < 1350u);
        box(p, 137, y + 59, 503, 1, &t->divider);
    }
    text_draw(p, 153, 441, 624, "Menu to return", F_XS, 0, 0, &t->text_muted);
}

/* Swiss-minimalist Film Preset Pack Submenu (x = 137..639, y = 60..479).
 * Matches regular menu/submenu chrome: 60px header + 6x60px rows with Pack Name,
 * concise description, and look count / Active badge, budgeted strictly <= 1900 rects. */
static void draw_pack_pane(struct painter *p, const struct astra_state *s,
                           const struct astra_theme *t)
{
    const struct astra_color *hero_bg, *hero_ink;
    hero_colors(s, t, &hero_bg, &hero_ink);

    unsigned kind = s->popup_row;
    const char *title = (kind == 2u) ? "Film Sims 3D" : "Recipe Lab";
    text_draw(p, 153, 81, 520, title, F_MD, 0, 0, &t->text_muted);
    text_right(p, 540, 624, 84, "Menu", F_XS, 0, 0, &t->text_muted);
    box(p, 137, 119, 503, 1, &t->divider);

    unsigned total = astra_popup_items(s);
    unsigned first = s->popup_first;
    if (first >= total) first = 0u;
    unsigned selected = s->popup_sel >= first ? s->popup_sel : first;
    int fy = (int)ASTRA_POP_Y + (int)(selected - first) * (int)ASTRA_PACK_H;
    fy = astra_menu_anim_value(s, ASTRA_ANIM_FOCUS, fy);

    if (total) {
        box(p, 137, fy, 503, (int)ASTRA_PACK_H, s->flash ? &t->accent_primary : hero_bg);
    }

    unsigned vis_count = total > first ? total - first : 0u;
    if (vis_count > ASTRA_PACK_ROWS) vis_count = ASTRA_PACK_ROWS;
    unsigned total_core = 0u;
    for (unsigned i = 0u; i < vis_count; ++i) {
        char nm[24], ds[44], bg[16];
        if (!astra_pack_item(s, kind, first + i, nm, ds, bg, 0, 0)) continue;
        unsigned c1 = 0u, c2 = 0u, c3 = 0u;
        text_rect_cost(bg, F_XS, &c1, 0);
        text_rect_cost(nm, F_MD, &c2, 0);
        text_rect_cost(ds, F_XS, &c3, 0);
        total_core += c1 + c2 + c3 + 1u;
    }
    unsigned aa_pool = (1868u > p->commands + total_core + 20u)
                     ? (1868u - p->commands - total_core - 20u) : 0u;
    int fit_all = (p->commands + total_core + 20u <= 1868u);

    for (unsigned i = 0u; i < vis_count; ++i) {
        unsigned index = first + i;
        int y = (int)ASTRA_POP_Y + (int)i * (int)ASTRA_PACK_H;
        int focused = (index == s->popup_sel);
        char name[24], desc[44], badge[16];
        int is_active = 0, is_empty = 0;
        if (!astra_pack_item(s, kind, index, name, desc, badge, &is_active, &is_empty)) continue;

        const struct astra_color *ink  = is_empty ? &t->text_muted
                                       : (focused ? hero_ink : &t->text_primary);
        const struct astra_color *dink = focused ? hero_ink : &t->text_muted;
        const struct astra_color *bink = is_empty ? &t->text_muted
                                       : (focused ? hero_ink
                                       : (is_active ? &t->text_primary : &t->text_secondary));

        unsigned nc = 0u, na = 0u, dc = 0u, bc = 0u;
        text_rect_cost(badge, F_XS, &bc, 0);
        text_rect_cost(name, F_MD, &nc, &na);
        text_rect_cost(desc, F_XS, &dc, 0);
        int name_aa = (na <= aa_pool);
        if (name_aa) aa_pool -= na;

        unsigned rem = vis_count - i;
        unsigned reserve = rem + 14u;
        unsigned avail = p->commands + reserve < 1868u ? 1868u - reserve - p->commands : 0u;
        unsigned want = bc + nc + (name_aa ? na : 0u) + dc;
        unsigned row_cap = (fit_all && want <= avail) ? want : udiv(avail, rem);
        if (row_cap > avail) row_cap = avail;

        unsigned bspent = badge[0]
                        ? menu_text_ex(p, 510, y + 23, 624, badge, F_XS, row_cap > 64u ? 64u : row_cap, 1, bink, 0)
                        : 0u;
        unsigned rem_row = row_cap > bspent ? row_cap - bspent : 0u;
        unsigned nbud = nc + (name_aa ? na : 0u);
        if (nbud > rem_row) { nbud = rem_row; name_aa = 0; }
        unsigned nspent = name[0]
                        ? menu_text_ex(p, 153, y + 20, 504, name, F_MD, nbud, 0, ink, name_aa)
                        : 0u;
        unsigned dbud = rem_row > nspent ? rem_row - nspent : 0u;
        if (desc[0] && dbud >= 16u) {
            menu_text_ex(p, 153, y + 52, 616, desc, F_XS, dbud, 0, dink, 0);
        }
        if (!focused && i + 1u < ASTRA_PACK_ROWS) {
            box(p, 137, y + (int)ASTRA_PACK_H - 1, 503, 1, &t->divider);
        }
    }

    char warn[36];
    if (astra_active_warning(s, warn) && p->commands < 1800u) {
        static const struct astra_color c_mwarn = {34, 14, 14, 240};
        box(p, 137, 454, 503, 26, &c_mwarn);
        box(p, 137, 454, 503, 1, &c_red);
        text_center(p, 145, 632, 461, warn, F_XS, 0, 1, &c_amber);
    }
}

/* Right-pane Category / Option selection view (x = 137..639, y = 60..479). */
static void draw_popup_pane(struct painter *p, const struct astra_state *s,
                            const struct astra_theme *t)
{
    if (s->popup == ASTRA_POP_PACK) {
        draw_pack_pane(p, s, t);
        return;
    }
    if (s->popup == ASTRA_POP_PET) {
        draw_pet_pane(p, s, t);
        return;
    }
    if (s->popup == ASTRA_POP_ABOUT) {
        draw_about_pane(p, s, t);
        return;
    }

    const struct astra_color *hero_bg, *hero_ink;
    hero_colors(s, t, &hero_bg, &hero_ink);

    /* Top 60px context row (y = 60..119): parent setting name + quiet Back cue */
    const char *title = "Options";
    char title_buf[32];
    struct astra_item item;
    if (s->popup == ASTRA_POP_GROUP) {
        if (s->mod_detail && s->mod_api) {
            struct astra_mod_info mi;
            if (s->mod_api->info(s->mod_index, &mi) && mi.name[0]) {
                unsigned k = 0u;
                while (k < 31u && mi.name[k]) { title_buf[k] = mi.name[k]; ++k; }
                title_buf[k] = 0;
                title = title_buf;
            }
        } else if (astra_menu_item(s, s->row, &item)) {
            title = item.label;
        }
    } else if (astra_registry_item(s, s->popup_tab, s->popup_row, &item)) {
        title = item.label;
    }
    menu_text(p, 153, 81, 520, title, F_MD, 168u, 0, &t->text_muted);
    text_right(p, 540, 624, 84, "Menu", F_XS, 0, 0, &t->text_muted);
    box(p, 137, 119, 503, 1, &t->divider);

    unsigned total = astra_popup_items(s);
    unsigned first = s->popup_first;
    if (first >= total) first = 0u;
    unsigned selected = s->popup_sel >= first ? s->popup_sel : first;
    int fy = (int)ASTRA_POP_Y + (int)(selected - first) * (int)ASTRA_POP_H;
    fy = astra_menu_anim_value(s, ASTRA_ANIM_FOCUS, fy);

    if (total) {
        box(p, 137, fy, 503, 60, s->flash ? &t->accent_primary : hero_bg);
    }

    unsigned vis_count = total > first ? total - first : 0u;
    if (vis_count > ASTRA_POP_ROWS) vis_count = ASTRA_POP_ROWS;
    unsigned total_core = 0u;
    for (unsigned i = 0u; i < vis_count; ++i) {
        if (!astra_popup_item(s, first + i, &item)) continue;
        const char *val = (s->popup == ASTRA_POP_OPTIONS)
                        ? ((first + i == s->popup_current) ? "Active" : "")
                        : (item.backend == ASTRA_UNAVAILABLE ? "" : clean_val(astra_registry_value(s, &item)));
        int lck = (s->popup == ASTRA_POP_OPTIONS) ? s->option_locked[first + i]
                : (item.backend == ASTRA_UNAVAILABLE || (item.backend == ASTRA_SONY_PARAM && (item.key & 0x1000u)));
        unsigned lc = 0u, vc = 0u;
        text_rect_cost(item.label, F_MD, &lc, 0);
        if (!lck && val && val[0]) text_rect_cost(val, F_MD, &vc, 0);
        total_core += lc + vc + 1u;
    }
    unsigned aa_pool = (1870u > p->commands + total_core + 16u)
                     ? (1870u - p->commands - total_core - 16u) : 0u;
    int fit_all = (p->commands + total_core + 16u <= 1870u);

    for (unsigned i = 0; i < vis_count; ++i) {
        unsigned index = first + i;
        int y = (int)ASTRA_POP_Y + (int)i * (int)ASTRA_POP_H;
        int focused = (index == s->popup_sel);
        const char *label = 0, *value = "";
        int locked = 0;
        if (astra_popup_item(s, index, &item)) {
            label = item.label;
            if (s->popup == ASTRA_POP_OPTIONS) {
                locked = s->option_locked[index];
                value = (index == s->popup_current) ? "Active" : "";
            } else {
                value = item.backend == ASTRA_UNAVAILABLE ? "" : clean_val(astra_registry_value(s, &item));
                locked = item.backend == ASTRA_UNAVAILABLE ||
                         (item.backend == ASTRA_SONY_PARAM && (item.key & 0x1000u));
            }
        }
        const struct astra_color *ink = locked ? &t->text_muted
                                      : (focused ? hero_ink : &t->text_primary);
        int is_on = value && (str_eq(value, "On") || str_eq(value, "On 3:2") || str_eq(value, "Active"));
        int is_off = value && str_eq(value, "Off");
        const struct astra_color *vink = locked ? &t->text_muted
                                       : (focused ? hero_ink
                                       : (is_on ? &t->text_primary
                                       : (is_off ? &t->text_muted : &t->text_secondary)));
        unsigned lc = 0u, la = 0u, vc = 0u, va = 0u;
        text_rect_cost(label, F_MD, &lc, &la);
        if (!locked && value && value[0]) text_rect_cost(value, F_MD, &vc, &va);
        int do_laa = (la <= aa_pool);
        if (do_laa) aa_pool -= la;
        int do_vaa = (va <= aa_pool);
        if (do_vaa) aa_pool -= va;

        unsigned rem = vis_count - i;
        unsigned reserve = rem + 12u;
        unsigned avail = p->commands + reserve < 1872u ? 1872u - reserve - p->commands : 0u;
        unsigned vbud, lbud;
        if (fit_all) {
            vbud = vc + (do_vaa ? va : 0u);
            lbud = lc + (do_laa ? la : 0u);
        } else {
            unsigned row_cap = udiv(avail, rem);
            vbud = row_cap > 110u ? 110u : row_cap;
            lbud = row_cap > vbud ? row_cap - vbud : 0u;
            do_laa = 0; do_vaa = 0;
        }
        if (!locked && value && value[0]) {
            menu_text_ex(p, 444, y + 21, 624, value, F_MD, vbud, 1, vink, do_vaa);
        }
        if (label) {
            menu_text_ex(p, 153, y + 21, 440, label, F_MD, lbud, 0, ink, do_laa);
        }
        if (!focused && i + 1u < ASTRA_POP_ROWS) {
            box(p, 137, y + 59, 503, 1, &t->divider);
        }
    }
}

static void menu(struct painter *p, const struct astra_state *s, const struct astra_theme *t)
{
    unsigned tid = ASTRA_THEME(s);
    int is_light = (tid == ASTRA_THEME_POLAR_WHITE);

    /* Zero-overdraw flat Swiss canvas: top 60px bar + left 136px rail + right 503x420 pane. */
    draw_exposure_bar(p, s, t);
    draw_sidebar(p, s, t, is_light);
    box(p, 137, 60, 503, 420, &t->canvas);

    if (s->popup) {
        draw_popup_pane(p, s, t);
        return;
    }

    /* Right-hand 7 x 60px flat typographic setting list (x = 137..639, y = 60..479) */
    const struct astra_color *hero_bg, *hero_ink;
    hero_colors(s, t, &hero_bg, &hero_ink);

    unsigned total = astra_menu_count(s);

    /* Friendly Tamagotchi cameo on empty Mods tab / Mods API offline (off Live View). */
    if (s->tab == ASTRA_MODS && (!s->mod_api || total == 0u)) {
        draw_pet_hero(p, 356, 176, s);
        text_center(p, 160, 616, 268,
                    s->mod_api ? "No mods installed" : "Mods API offline",
                    F_MD, 0, 0, &t->text_primary);
        text_center(p, 160, 616, 298,
                    "Add .mod files to SD:/MODS/",
                    F_XS, 0, 0, &t->text_muted);
        if (s->rail_focus) {
            box(p, 137, 60, 503, 420, is_light ? &c_scrim_lt : &c_scrim_dk);
        }
        return;
    }

    unsigned selected = s->row < total ? s->row : 0u;
    unsigned first = selected >= ASTRA_MENU_ROWS ? selected - ASTRA_MENU_ROWS + 1u : 0u;
    int fy = (int)ASTRA_MENU_Y + (int)(selected - first) * (int)ASTRA_MENU_H;
    fy = astra_menu_anim_value(s, ASTRA_ANIM_FOCUS, fy);

    int show_hero = total && !s->rail_focus;
    if (show_hero) {
        box(p, 137, fy, 503, 60, hero_bg);
    }

    unsigned vis_count = total > first ? total - first : 0u;
    if (vis_count > ASTRA_MENU_ROWS) vis_count = ASTRA_MENU_ROWS;
    unsigned total_core = 0u;
    for (unsigned i = 0u; i < vis_count; ++i) {
        struct astra_item it;
        if (!astra_menu_item(s, first + i, &it)) continue;
        const char *val = menu_value(s, &it, 1);
        unsigned lc = 0u, vc = 0u;
        text_rect_cost(it.label, F_MD, &lc, 0);
        if (val[0]) text_rect_cost(val, F_MD, &vc, 0);
        total_core += lc + vc + 1u;
    }
    unsigned aa_pool = (1868u > p->commands + total_core + 20u)
                     ? (1868u - p->commands - total_core - 20u) : 0u;
    int fit_all = (p->commands + total_core + 20u <= 1868u);

    for (unsigned i = 0; i < vis_count; ++i) {
        unsigned row = first + i;
        struct astra_item item;
        if (!astra_menu_item(s, row, &item)) continue;
        int y = (int)ASTRA_MENU_Y + (int)i * (int)ASTRA_MENU_H;
        int focused = (row == s->row) && show_hero;
        int locked = (item.backend == ASTRA_UNAVAILABLE);
        const char *value = menu_value(s, &item, 1);

        const struct astra_color *ink = locked ? &t->text_muted
                                      : (focused ? hero_ink : &t->text_primary);
        int is_on = value && (str_eq(value, "On") || str_eq(value, "On 3:2") || str_eq(value, "Active"));
        int is_off = value && str_eq(value, "Off");
        const struct astra_color *vink = locked ? &t->text_muted
                                       : (focused ? hero_ink
                                       : (is_on ? &t->text_primary
                                       : (is_off ? &t->text_muted : &t->text_secondary)));

        unsigned lc = 0u, la = 0u, vc = 0u, va = 0u;
        text_rect_cost(item.label, F_MD, &lc, &la);
        if (value[0]) text_rect_cost(value, F_MD, &vc, &va);
        int do_laa = (la <= aa_pool);
        if (do_laa) aa_pool -= la;
        int do_vaa = (va <= aa_pool);
        if (do_vaa) aa_pool -= va;

        unsigned rem = vis_count - i;
        unsigned reserve = rem + 12u;
        unsigned avail = p->commands + reserve < 1872u ? 1872u - reserve - p->commands : 0u;
        unsigned vbud, lbud;
        if (fit_all) {
            vbud = vc + (do_vaa ? va : 0u);
            lbud = lc + (do_laa ? la : 0u);
        } else {
            unsigned row_cap = udiv(avail, rem);
            vbud = value[0] ? (row_cap > 110u ? 110u : row_cap) : 0u;
            lbud = row_cap > vbud ? row_cap - vbud : 0u;
            do_laa = 0; do_vaa = 0;
        }
        if (value[0]) {
            menu_text_ex(p, 444, y + 21, 624, value, F_MD, vbud, 1, vink, do_vaa);
        }
        menu_text_ex(p, 153, y + 21, 440, item.label, F_MD, lbud, 0, ink, do_laa);
        if (!focused && i + 1u < ASTRA_MENU_ROWS) {
            box(p, 137, y + 59, 503, 1, &t->divider);
        }
    }

    if (s->rail_focus) {
        box(p, 137, 60, 503, 420, is_light ? &c_scrim_lt : &c_scrim_dk);
    }

    char warn[36];
    if (astra_active_warning(s, warn) && p->commands < 1800u) {
        static const struct astra_color c_mwarn = {34, 14, 14, 240};
        box(p, 137, 454, 503, 26, &c_mwarn);
        box(p, 137, 454, 503, 1, &c_red);
        text_center(p, 145, 632, 461, warn, F_XS, 0, 1, &c_amber);
    }
}
