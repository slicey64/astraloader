/* Main Menu navigation and popup state. Coordinates are shared with the renderer. */
#include "astra_ui.h"
#include "astra_telemetry.h"

#define KEY_ENTER 0x15010060u
#define KEY_UP    0x15010070u
#define KEY_DOWN  0x15010080u
#define KEY_RIGHT 0x15010090u
#define KEY_LEFT  0x150100a0u

static const char groups[5][20] = {
    "Theme", "Assist", "Keys", "System", "Tamagotchi"
};
static const uint8_t group_rows[5][15] = {
    {0,1},
    {2,3,4,5,6,33,7,8,9,24,25,26,35,36,37},
    {41,18,19,20,21,10,11,12,13,14,15,16,17},
    {27,30,31,32,34,22,23,38,39,40},
    {28,29}
};
static const uint8_t group_count[5] = {2,15,13,10,2};

static const char photo_groups[5][20] = {
    "Quality & File", "Focus", "Exposure & Drive", "Shutter & IBIS", "Noise Reduction"
};
static const uint8_t photo_group_rows[5][4] = {
    {0, 1, 2, 12},
    {3, 4, 5, 6},
    {7, 8, 13, 16},
    {9, 10, 11, 0},
    {14, 15, 0, 0}
};
static const uint8_t photo_group_count[5] = {4, 4, 4, 3, 2};
/* Host preview builds do not include camera file I/O. */
__attribute__((weak)) void astra_pet_save(struct astra_state *s, uint32_t now, int force)
{ (void)s; (void)now; (void)force; }
__attribute__((weak)) void astra_menu_exit(struct astra_state *s) { if (s) s->view=ASTRA_LIVE; }
__attribute__((weak)) void astra_open_stock_menu(struct astra_state *s)
{ if (s) { s->view=ASTRA_LIVE; s->stock_escape=1u; } }
__attribute__((weak)) uint32_t astra_telemetry_max_draw_ms(const struct astra_state *s)
{ (void)s; return 0u; }
__attribute__((weak)) int astra_pet_hat_unlocked(const struct astra_state *s, unsigned hat)
{
    if (!s) return hat == 0u || hat == 6u;
    switch (hat) {
    case 0u: case 6u: return 1;
    case 1u: return s->pet_photos >= 5u   || s->pet_age_mins >= 5u;
    case 2u: return s->pet_photos >= 15u  || s->pet_age_mins >= 15u;
    case 3u: return s->pet_photos >= 35u  || s->pet_age_mins >= 30u;
    case 4u: return s->pet_photos >= 60u  || s->pet_age_mins >= 45u;
    case 5u: return s->pet_photos >= 100u || s->pet_age_mins >= 60u;
    default: return 0;
    }
}
__attribute__((weak)) uint32_t astra_pet_live_flags(const struct astra_state *s)
{
    uint32_t f = 0u;
    if (s && (s->valid & ASTRA_VALID_BATTERY) && s->battery_pct <= 20u) f |= ASTRA_PET_SLEEPY;
    if (s && s->og_live) f |= ASTRA_PET_OPENGATE;
    return f;
}
__attribute__((weak)) uint32_t astra_usb_seed(const struct astra_state *s) { (void)s; return 0u; }

static void copy_name(char out[32], const char *in)
{
    unsigned i=0u;
    if (in) while (i<31u && in[i]) { out[i]=in[i]; ++i; }
    out[i]=0;
}

static void sanitize_item(const struct astra_state *s, unsigned tab, unsigned row, struct astra_item *out)
{
    if (tab == ASTRA_CAMERA && (s->valid & ASTRA_VALID_MODE) && s->mode && row == 9u) {
        out->backend = ASTRA_UNAVAILABLE;
        copy_name(out->value, "Stills");
    } else if (out->backend == ASTRA_SONY_PARAM &&
               ((out->key & 0x1000u) || (out->key & 255u) == ASTRA_SONY_DRO ||
                (out->value[0] == '-' && out->value[1] == '-'))) {
        out->backend = ASTRA_UNAVAILABLE;
        if (out->value[0] == '-' && out->value[1] == '-') out->value[0] = 0;
    } else if (out->backend == ASTRA_UNAVAILABLE) {
        if (out->value[0] == '-' && out->value[1] == '-') out->value[0] = 0;
    }
}

unsigned astra_menu_count(const struct astra_state *s)
{
    if (!s || s->tab >= ASTRA_TABS) return 0u;
    if (s->tab == ASTRA_MODS) return astra_mod_cat_count(s);
    if (s->tab == ASTRA_CAMERA) return 5u;
    return s->tab == ASTRA_SETTINGS ? 5u : astra_registry_count(s, s->tab);
}

int astra_menu_item(const struct astra_state *s, unsigned index, struct astra_item *out)
{
    if (!s || !out) return 0;
    if (s->tab == ASTRA_MODS) return astra_mod_cat_header(s, index, out);
    if (s->tab == ASTRA_CAMERA) {
        if (index >= 5u) return 0;
        out->label = photo_groups[index];
        out->backend = ASTRA_LOCAL;
        out->key = index;
        out->value[0] = 0;
        struct astra_item first;
        unsigned lead_row = photo_group_rows[index][0];
        if (astra_registry_item(s, ASTRA_CAMERA, lead_row, &first)) {
            sanitize_item(s, ASTRA_CAMERA, lead_row, &first);
            if (first.backend != ASTRA_UNAVAILABLE)
                copy_name(out->value, astra_registry_value(s, &first));
        }
        return 1;
    }
    if (s->tab != ASTRA_SETTINGS) {
        if (!astra_registry_item(s, s->tab, index, out)) return 0;
        sanitize_item(s, s->tab, index, out);
        return 1;
    }
    if (index >= 5u) return 0;
    out->label = groups[index]; out->backend = ASTRA_LOCAL; out->key = index;
    if (!index) {
        struct astra_item theme;
        if (astra_registry_item(s, ASTRA_SETTINGS, 0, &theme))
            copy_name(out->value, astra_registry_value(s, &theme));
    } else if (index == 4u) copy_name(out->value, s->pet_enabled ? "On" : "Off");
    else out->value[0] = 0;
    return 1;
}

unsigned astra_popup_items(const struct astra_state *s)
{
    if (!s) return 0u;
    if (s->popup == ASTRA_POP_PACK) return s->popup_count;
    if (s->popup == ASTRA_POP_GROUP) {
        if (s->mod_detail) return astra_registry_count(s, ASTRA_MODS);
        if (s->popup_tab == ASTRA_MODS && s->group && s->group <= 4u)
            return astra_mod_cat_items(s, s->group - 1u);
        if (s->popup_tab == ASTRA_CAMERA && s->group && s->group <= 5u)
            return photo_group_count[s->group - 1u];
        if (s->group && s->group <= 5u) return group_count[s->group - 1u];
    }
    return s->popup == ASTRA_POP_OPTIONS ? s->popup_count : 0u;
}

int astra_popup_item(const struct astra_state *s, unsigned index, struct astra_item *out)
{
    if (!s || !out || index >= astra_popup_items(s)) return 0;
    if (s->popup == ASTRA_POP_GROUP) {
        if (s->mod_detail) return astra_registry_item(s, ASTRA_MODS, index, out);
        if (s->popup_tab == ASTRA_MODS && s->group && s->group <= 4u)
            return astra_mod_cat_item(s, s->group - 1u, index, out);
        if (s->popup_tab == ASTRA_CAMERA && s->group && s->group <= 5u) {
            unsigned row = photo_group_rows[s->group - 1u][index];
            if (!astra_registry_item(s, ASTRA_CAMERA, row, out)) return 0;
            sanitize_item(s, ASTRA_CAMERA, row, out);
            return 1;
        }
        unsigned row = s->group ? group_rows[s->group - 1u][index] : index;
        return astra_registry_item(s, s->popup_tab, row, out);
    }
    out->backend = ASTRA_LOCAL; out->key = index;
    if (!astra_registry_option_label(s, s->popup_tab, s->popup_row, index, out->name)) return 0;
    out->label = out->name;
    copy_name(out->value, s->option_locked[index] ? "Locked" : "");
    return 1;
}

static void animate(struct astra_state *s, unsigned kind, int from, int to)
{
    s->anim_kind = kind; s->anim_from = from; s->anim_to = to;
    s->anim_start_ms = s->tick_ms; s->anim_active = from != to;
}

static void finish_back(struct astra_state *s);

void astra_menu_frame(struct astra_state *s, uint32_t now)
{
    if (s->anim_active && now - s->anim_start_ms >= 20u) {
        s->anim_active = 0u;
        if (s->closing) finish_back(s);
    }
}

int astra_menu_anim_value(const struct astra_state *s, unsigned kind, int fallback)
{
    (void)s; (void)kind;
    return fallback;
}

void astra_menu_reset(struct astra_state *s)
{
    if (!s) return;
    if (s->pet_view) { astra_pet_save(s, s->tick_ms, 1); s->pet_view = 0u; }
    s->rail_focus = s->popup = s->popup_parent = s->group = s->group_sel = s->flash = 0u;
    s->mod_detail = s->anim_active = s->closing = 0u;
    s->anim_from = 0; s->anim_to = 0;
    if (s->tab >= ASTRA_TABS) s->tab = 0u;
    s->row = s->last_row[s->tab];
    if (s->row >= astra_menu_count(s)) s->row = s->last_row[s->tab] = 0u;
    s->rail_tab = s->tab;
}

static unsigned first_row(unsigned row, unsigned visible)
{ return row >= visible ? row - visible + 1u : 0u; }

static void popup_open_options(struct astra_state *s, unsigned tab, unsigned row, unsigned parent)
{
    unsigned selected = 0u;
    unsigned count = astra_registry_options(s, tab, row, &selected);
    if (!count) return;
    s->popup_tab = tab; s->popup_row = row; s->popup_parent = parent;
    s->popup_count = count; s->popup_sel = selected; s->popup_current = selected;
    s->popup_first = first_row(selected, ASTRA_POP_ROWS);
    s->popup = ASTRA_POP_OPTIONS; s->flash = 0u; s->anim_active = 0u;
}

static void open_or_toggle_mod(struct astra_state *s, unsigned mod_index, unsigned src_tab, unsigned from_cat)
{
    /* FilmSims3D / RecipeLab always open the pack chooser submenu directly. */
    if (astra_pack_open_mod(s, mod_index, src_tab, from_cat)) return;

    int sub_n = astra_mod_sub_count(s, mod_index);
    if (sub_n < 0) return;
    if (sub_n == 0) {
        /* 0-sub-option mod: 1-tap direct ON/OFF toggle, zero extra nesting! */
        unsigned prev_detail = s->mod_detail, prev_idx = s->mod_index;
        s->mod_detail = 1u; s->mod_index = mod_index;
        astra_registry_activate(s, ASTRA_MODS, 0u, 1);
        s->mod_detail = prev_detail; s->mod_index = prev_idx;
        return;
    }
    /* Mod with sub-options: open flat Mod Detail (Power row inside is also 1-tap!). */
    if (!from_cat) s->group = 0u;
    s->popup_parent = from_cat ? 1u : 0u;
    s->mod_index = mod_index;
    s->mod_detail = 1u;
    s->popup_tab = ASTRA_MODS;
    s->popup = ASTRA_POP_GROUP;
    s->popup_sel = 0u;
    s->popup_first = 0u;
    if (!from_cat) s->group_sel = 0u;
    s->anim_active = 0u;
}

static void open_main(struct astra_state *s)
{
    struct astra_item item;
    if (!astra_menu_item(s, s->row, &item)) return;
    if (s->tab == ASTRA_SETTINGS) {
        s->group = s->row + 1u; s->group_sel = s->last_group[s->row];
        unsigned cnt = group_count[s->row];
        if (s->group_sel >= cnt) s->group_sel = 0u;
        s->popup_tab = ASTRA_SETTINGS; s->popup_parent = 0u;
        s->popup = ASTRA_POP_GROUP; s->popup_sel = s->group_sel;
        s->popup_first = first_row(s->popup_sel, ASTRA_POP_ROWS);
        s->anim_active = 0u;
    } else if (s->tab == ASTRA_CAMERA) {
        s->group = s->row + 1u; s->group_sel = 0u;
        s->popup_tab = ASTRA_CAMERA; s->popup_parent = 0u;
        s->popup = ASTRA_POP_GROUP; s->popup_sel = 0u;
        s->popup_first = 0u; s->anim_active = 0u;
    } else if (s->tab == ASTRA_MODS) {
        s->group = item.key + 1u; s->group_sel = 0u; s->mod_detail = 0u;
        s->popup_tab = ASTRA_MODS; s->popup_parent = 0u;
        s->popup = ASTRA_POP_GROUP; s->popup_sel = 0u;
        s->popup_first = 0u; s->anim_active = 0u;
    } else if (item.backend == ASTRA_MLV2_MOD) {
        open_or_toggle_mod(s, item.key >> 8, s->tab, 0u);
    } else if (item.backend == ASTRA_SONY_PARAM ||
               (item.backend == ASTRA_LOCAL && s->tab == ASTRA_VIDEO && s->row == 12u)) {
        if (astra_is_direct_toggle(s, s->tab, s->row) &&
            astra_direct_toggle(s, s->tab, s->row))
            return;
        popup_open_options(s, s->tab, s->row, 0u);
    }
}

static void activate_popup(struct astra_state *s)
{
    if (s->popup == ASTRA_POP_GROUP) {
        if (s->mod_detail) {
            unsigned row = s->popup_sel;
            struct astra_item item;
            if (!astra_registry_item(s, ASTRA_MODS, row, &item)) return;
            if ((item.key & 255u) == 255u) {
                astra_registry_activate(s, ASTRA_MODS, row, 1);
                return;
            }
            if (!row) {
                /* Power row in Mod Detail: 1-tap direct toggle, no nested [Off / On] popup! */
                astra_registry_activate(s, ASTRA_MODS, 0u, 1);
                return;
            }
            if (astra_mod_sub_binary(s, s->mod_index, row - 1u)) {
                /* Binary 2-choice sub-option: 1-tap direct toggle too! */
                astra_registry_activate(s, ASTRA_MODS, row, 1);
                return;
            }
            popup_open_options(s, ASTRA_MODS, row, 1u);
            return;
        }
        if (s->popup_tab == ASTRA_MODS && s->group && s->group <= 4u) {
            struct astra_item item;
            if (!astra_mod_cat_item(s, s->group - 1u, s->popup_sel, &item)) return;
            s->group_sel = s->popup_sel;
            open_or_toggle_mod(s, item.key >> 8, ASTRA_MODS, 1u);
            return;
        }
        if (s->popup_tab == ASTRA_CAMERA && s->group && s->group <= 5u) {
            unsigned row = photo_group_rows[s->group - 1u][s->popup_sel];
            struct astra_item item;
            if (!astra_popup_item(s, s->popup_sel, &item) || item.backend == ASTRA_UNAVAILABLE) return;
            s->group_sel = s->popup_sel;
            if (astra_is_direct_toggle(s, ASTRA_CAMERA, row) &&
                astra_direct_toggle(s, ASTRA_CAMERA, row))
                return;
            popup_open_options(s, ASTRA_CAMERA, row, 1u);
            return;
        }
        unsigned row = s->group ? group_rows[s->group - 1u][s->popup_sel] : s->popup_sel;
        s->group_sel = s->popup_sel;
        if (s->group) s->last_group[s->group - 1u] = s->popup_sel;
        if (s->popup_tab == ASTRA_SETTINGS && row == 29u) {
            s->popup = ASTRA_POP_PET; s->pet_view = 1u; s->popup_sel = s->popup_first = 0u;
            s->anim_active = 0u;
        } else if (s->popup_tab == ASTRA_SETTINGS && row == 22u) {
            astra_open_stock_menu(s);
        } else if (s->popup_tab == ASTRA_SETTINGS && row == 23u) {
            s->popup = ASTRA_POP_ABOUT; s->popup_sel = s->popup_first = 0u;
            s->anim_active = 0u;
        } else if (s->popup_tab == ASTRA_SETTINGS &&
                   astra_is_direct_toggle(s, ASTRA_SETTINGS, row) &&
                   astra_direct_toggle(s, ASTRA_SETTINGS, row)) {
            return;
        } else {
            popup_open_options(s, ASTRA_SETTINGS, row, 1u);
        }
    } else if (s->popup == ASTRA_POP_OPTIONS) {
        if (astra_registry_select(s, s->popup_tab, s->popup_row, s->popup_sel)) s->flash = 1u;
    } else if (s->popup == ASTRA_POP_PACK) {
        (void)astra_pack_select(s, s->popup_sel);
    } else if (s->popup == ASTRA_POP_PET) {
        if (s->popup_sel == 0u) {
            if (!s->pet_enabled) return;
            if (s->pet_hunger < 90u) s->pet_hunger += 10u; else s->pet_hunger = 100u;
        } else if (s->popup_sel == 1u) {
            if (!s->pet_enabled) return;
            if (s->pet_happiness < 90u) s->pet_happiness += 10u; else s->pet_happiness = 100u;
        } else if (s->popup_sel == 2u) {
            unsigned sp = (ASTRA_PET_SPECIES(s) + 1u) & 3u;
            s->pet_style = (s->pet_style & ~3u) | sp;
        } else if (s->popup_sel == 3u) {
            unsigned col = ASTRA_PET_COLOR(s) + 1u;
            if (col >= 5u) col = 0u;
            s->pet_style = (s->pet_style & ~(7u << 4)) | (col << 4);
        } else if (s->popup_sel == 4u) {
            unsigned hat = ASTRA_PET_HAT(s);
            for (unsigned step = 0u; step < 7u; ++step) {
                hat = (hat + 1u) >= 7u ? 0u : (hat + 1u);
                if (astra_pet_hat_unlocked(s, hat)) break;
            }
            s->pet_style = (s->pet_style & ~(7u << 8)) | (hat << 8);
        } else {
            return;
        }
        s->pet_dirty = 1u; s->flash = 1u;
    }
}

static void finish_back(struct astra_state *s)
{
    if (!s) return;
    s->anim_active = s->flash = s->closing = 0u;
    s->anim_from = 0; s->anim_to = 0;
    if (s->popup == ASTRA_POP_PET || s->popup == ASTRA_POP_ABOUT ||
        (s->popup == ASTRA_POP_OPTIONS && s->popup_parent) ||
        (s->popup == ASTRA_POP_PACK && s->popup_parent && s->group)) {
        if (s->popup == ASTRA_POP_PET) { s->pet_view = 0u; astra_pet_save(s, s->tick_ms, 1); }
        unsigned back_sel = (s->popup == ASTRA_POP_OPTIONS && s->mod_detail)
                          ? s->popup_row : s->group_sel;
        if (s->popup == ASTRA_POP_PACK) {
            s->popup_tab = ASTRA_MODS;
            s->popup_parent = 0u;
        }
        s->popup = ASTRA_POP_GROUP;
        s->popup_sel = back_sel;
        s->popup_first = first_row(s->popup_sel, ASTRA_POP_ROWS);
    } else if (s->popup == ASTRA_POP_GROUP && s->mod_detail && s->group) {
        /* Return from Mod Detail back to its Mods category list. */
        s->mod_detail = 0u;
        s->popup_parent = 0u;
        s->popup_tab = ASTRA_MODS;
        s->popup_sel = s->group_sel;
        s->popup_first = first_row(s->popup_sel, ASTRA_POP_ROWS);
    } else if (s->popup) {
        s->popup = s->popup_parent = s->group = s->mod_detail = 0u;
    } else if (s->rail_focus) {
        s->rail_focus = 0u;
    }
}

void astra_menu_back(struct astra_state *s)
{
    if (!s) return;
    if (s->closing) { finish_back(s); return; }
    if (s->popup) {
        s->flash = 0u; s->closing = 1u;
        animate(s, ASTRA_ANIM_POP, 0, -12);
    } else if (s->rail_focus) {
        finish_back(s);
    }
}

void astra_menu_after_draw(struct astra_state *s)
{
    if (!s || !s->flash) return;
    s->flash = 0u;
    if (s->popup == ASTRA_POP_PET) return;
    if (s->popup == ASTRA_POP_OPTIONS && s->popup_tab == ASTRA_SETTINGS && s->popup_row == 28u)
        astra_pet_save(s, s->tick_ms, 1);
    astra_menu_back(s);
}

void astra_menu_navigate(struct astra_state *s, uint32_t id, int step)
{
    (void)step;
    if (!s) return;
    /* A new event finishes the previous transition immediately. */
    if (s->closing) finish_back(s);
    s->anim_active = 0u;
    s->anim_from = 0; s->anim_to = 0;
    if (s->flash) astra_menu_after_draw(s);
    if (s->closing) finish_back(s);
    if (id == 0x15010110u && !s->popup && !s->rail_focus) { astra_menu_exit(s); return; }
    if (id == 0x15010110u || (id == KEY_LEFT && s->popup)) { astra_menu_back(s); return; }
    if (s->popup) {
        if (s->popup == ASTRA_POP_ABOUT) {
            if (id == KEY_ENTER) astra_menu_back(s);
            return;
        }
        unsigned n = s->popup == ASTRA_POP_PET ? ASTRA_PET_ROWS : astra_popup_items(s);
        if (id == KEY_ENTER) { activate_popup(s); return; }
        if (!n) return;
        unsigned old = s->popup_sel, next = old;
        if (id == KEY_UP) { if (next) --next; }
        else if (id == KEY_DOWN) { if (next + 1u < n) ++next; }
        else return;
        s->popup_sel = next;
        if (s->popup == ASTRA_POP_PET) {
            s->popup_first = 0u;
            return;
        }
        s->popup_first = first_row(next, s->popup == ASTRA_POP_PACK ? ASTRA_PACK_ROWS : ASTRA_POP_ROWS);
        if (s->popup == ASTRA_POP_GROUP && s->popup_tab == ASTRA_SETTINGS && s->group && !s->mod_detail)
            s->last_group[s->group - 1u] = next;
        return;
    }
    if (s->rail_focus) {
        if (id == KEY_RIGHT || id == KEY_ENTER) {
            s->tab = s->rail_tab; s->row = s->last_row[s->tab];
            unsigned cnt = astra_menu_count(s);
            if (s->row >= cnt) s->row = s->last_row[s->tab] = 0u;
            s->rail_focus = 0u;
        } else if (id == KEY_UP) {
            if (s->rail_tab) --s->rail_tab;
        } else if (id == KEY_DOWN) {
            if (s->rail_tab + 1u < ASTRA_TABS) ++s->rail_tab;
        }
        return;
    }
    if (id == KEY_LEFT) {
        s->rail_focus = 1u; s->rail_tab = s->tab;
        return;
    }
    if (id == KEY_ENTER) { open_main(s); return; }
    unsigned n = astra_menu_count(s), old = s->row, next = old;
    if (id == KEY_UP) { if (next) --next; }
    else if (id == KEY_DOWN) { if (next + 1u < n) ++next; }
    else return;
    s->row = next; s->last_row[s->tab] = next;
}

static void scroll_list_step(struct astra_state *s, int dir)
{
    if (s->popup) {
        if (s->popup == ASTRA_POP_ABOUT || s->popup == ASTRA_POP_PET) return;
        unsigned n = astra_popup_items(s);
        if (!n) return;
        unsigned next = s->popup_sel;
        if (dir < 0 && next) --next;
        else if (dir > 0 && next + 1u < n) ++next;
        else return;
        s->popup_sel = next;
        unsigned vis = (s->popup == ASTRA_POP_PACK) ? ASTRA_PACK_ROWS : ASTRA_POP_ROWS;
        s->popup_first = first_row(next, vis);
        if (s->popup == ASTRA_POP_GROUP && s->popup_tab == ASTRA_SETTINGS && s->group && !s->mod_detail)
            s->last_group[s->group - 1u] = next;
    } else if (!s->rail_focus) {
        unsigned n = astra_menu_count(s);
        if (!n) return;
        unsigned next = s->row;
        if (dir < 0 && next) --next;
        else if (dir > 0 && next + 1u < n) ++next;
        else return;
        s->row = next;
        s->last_row[s->tab] = next;
    }
}

/* Touch handler with vertical drag-to-scroll (phase: 0=DOWN, 1=MOVE, 2=UP).
 * Uses existing s->anim_from (flags + start xy) and s->anim_to (scroll anchor y)
 * so struct astra_state keeps exact 1816B ABI with zero mutable static globals. */
void astra_menu_touch_event(struct astra_state *s, unsigned x, unsigned y, unsigned phase)
{
    if (!s) return;
    if (s->closing) finish_back(s);
    if (s->flash) astra_menu_after_draw(s);
    if (s->closing) finish_back(s);
    s->anim_active = 0u;

    if (phase == 0u) {
        s->anim_from = 0; s->anim_to = 0;
        if (x >= 640u || y >= 480u || y < ASTRA_MENU_Y) return;
        /* Left 136px sidebar switches tabs immediately on press. */
        if (x < ASTRA_RAIL_W) {
            unsigned t = ASTRA_TABS;
            if (y >= 420u) t = ASTRA_SETTINGS;
            else if (y < 300u) {
                unsigned at = 60u;
                for (unsigned i = 0; i < 4u; ++i, at += 60u)
                    if (y >= at && y < at + 60u) t = i;
            }
            if (t < ASTRA_TABS) {
                if (s->pet_view) { astra_pet_save(s, s->tick_ms, 1); s->pet_view = 0u; }
                s->popup = s->popup_parent = s->group = s->mod_detail = 0u;
                s->tab = t; s->row = s->last_row[t];
                unsigned cnt = astra_menu_count(s);
                if (s->row >= cnt) s->row = s->last_row[t] = 0u;
                s->rail_focus = 0u; s->rail_tab = t;
            }
            return;
        }
        /* Tapping popup header bar or About pane navigates back immediately. */
        if (s->popup && (y < ASTRA_POP_Y || s->popup == ASTRA_POP_ABOUT)) {
            astra_menu_back(s);
            return;
        }
        /* Right-pane list press: arm drag tracker; activate on clean tap release. */
        s->anim_from = (int32_t)(0x80000000u | ((x & 0x3fffu) << 16) | (y & 0xffffu));
        s->anim_to = (int32_t)y;
        return;
    }

    if (phase == 1u) {
        uint32_t st = (uint32_t)s->anim_from;
        if (!(st & 0x80000000u) || x >= 640u || y >= 480u) return;
        int sy = (int)(st & 0xffffu);
        int total_dy = (int)y - sy;
        if (total_dy < -18 || total_dy > 18) {
            st |= 0x40000000u;
            s->anim_from = (int32_t)st;
        }
        if (st & 0x40000000u) {
            int step_px = (s->popup == ASTRA_POP_PACK) ? 54 : 40;
            int dy = (int)y - s->anim_to;
            while (dy <= -step_px) {
                scroll_list_step(s, 1);
                s->anim_to -= step_px;
                dy += step_px;
            }
            while (dy >= step_px) {
                scroll_list_step(s, -1);
                s->anim_to += step_px;
                dy -= step_px;
            }
        }
        return;
    }

    /* Phase 2: UP — if not dragged, execute clean tap activation. */
    uint32_t st = (uint32_t)s->anim_from;
    s->anim_from = 0; s->anim_to = 0;
    if (!(st & 0x80000000u) || (st & 0x40000000u)) return;
    unsigned sx = (st >> 16) & 0x3fffu, sy = st & 0xffffu;
    unsigned tx = (x || y) ? x : sx;
    unsigned ty = (x || y) ? y : sy;
    if (tx >= 640u || ty >= 480u || tx < ASTRA_RAIL_W || ty < ASTRA_MENU_Y) return;

    if (s->popup) {
        if (ty < ASTRA_POP_Y || s->popup == ASTRA_POP_ABOUT) return;
        if (s->popup == ASTRA_POP_PET) {
            if (tx >= 369u && ty < 420u) {
                unsigned i = 0u, at = ASTRA_PET_Y;
                while (at + ASTRA_PET_H <= ty && i < ASTRA_PET_ROWS) { at += ASTRA_PET_H; ++i; }
                if (i < ASTRA_PET_ROWS) { s->popup_sel = i; activate_popup(s); }
            }
            return;
        }
        unsigned rows = (s->popup == ASTRA_POP_PACK) ? ASTRA_PACK_ROWS : ASTRA_POP_ROWS;
        unsigned rh   = (s->popup == ASTRA_POP_PACK) ? ASTRA_PACK_H : ASTRA_POP_H;
        unsigned i = 0u, at = ASTRA_POP_Y;
        while (at + rh <= ty && i < rows) { at += rh; ++i; }
        if (i < rows && s->popup_first + i < astra_popup_items(s)) {
            s->popup_sel = s->popup_first + i; activate_popup(s);
        }
        return;
    }
    if (s->rail_focus) { s->rail_focus = 0u; return; }
    unsigned i = 0u, at = ASTRA_MENU_Y;
    while (at + ASTRA_MENU_H <= ty && i < ASTRA_MENU_ROWS) { at += ASTRA_MENU_H; ++i; }
    unsigned row = first_row(s->row, ASTRA_MENU_ROWS) + i;
    if (i < ASTRA_MENU_ROWS && row < astra_menu_count(s)) {
        s->row = row; s->last_row[s->tab] = row; open_main(s);
    }
}

void astra_menu_touch(struct astra_state *s, unsigned x, unsigned y)
{
    astra_menu_touch_event(s, x, y, 0u);
    astra_menu_touch_event(s, x, y, 2u);
}
