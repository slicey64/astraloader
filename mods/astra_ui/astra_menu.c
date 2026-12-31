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
    {10,11,12,13,14,15,16,17,18,19,20,21},
    {27,30,31,32,34,22,23,38,39,40},
    {28,29}
};
static const uint8_t group_count[5] = {2,15,12,10,2};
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

unsigned astra_menu_count(const struct astra_state *s)
{
    if (!s || s->tab >= ASTRA_TABS) return 0u;
    if (s->tab == ASTRA_MODS) return astra_registry_mod_count(s);
    return s->tab == ASTRA_SETTINGS ? 5u : astra_registry_count(s, s->tab);
}

int astra_menu_item(const struct astra_state *s, unsigned index, struct astra_item *out)
{
    if (!s || !out) return 0;
    if (s->tab == ASTRA_MODS) return astra_registry_mod_item(s,index,out);
    if (s->tab != ASTRA_SETTINGS) {
        if (!astra_registry_item(s,s->tab,index,out)) return 0;
        if (s->tab == ASTRA_CAMERA && (s->valid & ASTRA_VALID_MODE) && s->mode && index == 9u) {
            out->backend=ASTRA_UNAVAILABLE; copy_name(out->value,"Stills");
        } else if (out->backend == ASTRA_SONY_PARAM &&
                   ((out->key & 0x1000u) || (out->key & 255u)==ASTRA_SONY_DRO ||
                    (out->value[0]=='-' && out->value[1]=='-'))) {
            out->backend=ASTRA_UNAVAILABLE;
            if (out->value[0]=='-' && out->value[1]=='-') out->value[0]=0;
        } else if (out->backend == ASTRA_UNAVAILABLE) {
            if (out->value[0]=='-' && out->value[1]=='-') out->value[0]=0;
        }
        return 1;
    }
    if (index >= 5u) return 0;
    out->label=groups[index]; out->backend=ASTRA_LOCAL; out->key=index;
    if (!index) {
        struct astra_item theme;
        if (astra_registry_item(s,ASTRA_SETTINGS,0,&theme))
            copy_name(out->value,astra_registry_value(s,&theme));
    } else if (index == 4u) copy_name(out->value,s->pet_enabled ? "On" : "Off");
    else out->value[0]=0;
    return 1;
}

unsigned astra_popup_items(const struct astra_state *s)
{
    if (!s) return 0u;
    if (s->popup == ASTRA_POP_PACK) return s->popup_count;
    if (s->popup == ASTRA_POP_GROUP) {
        if (s->group && s->group <= 5u) return group_count[s->group-1u];
        if (s->mod_detail) return astra_registry_count(s,ASTRA_MODS);
    }
    return s->popup == ASTRA_POP_OPTIONS ? s->popup_count : 0u;
}

int astra_popup_item(const struct astra_state *s, unsigned index, struct astra_item *out)
{
    if (!s || !out || index >= astra_popup_items(s)) return 0;
    if (s->popup == ASTRA_POP_GROUP) {
        unsigned row = s->group ? group_rows[s->group-1u][index] : index;
        return astra_registry_item(s,s->popup_tab,row,out);
    }
    out->backend=ASTRA_LOCAL; out->key=index;
    if (!astra_registry_option_label(s,s->popup_tab,s->popup_row,index,out->name)) return 0;
    out->label=out->name;
    copy_name(out->value,s->option_locked[index] ? "Locked" : "");
    return 1;
}

static void animate(struct astra_state *s, unsigned kind, int from, int to)
{
    s->anim_kind=kind; s->anim_from=from; s->anim_to=to;
    s->anim_start_ms=s->tick_ms; s->anim_active=from != to;
}

static void finish_back(struct astra_state *s);

void astra_menu_frame(struct astra_state *s, uint32_t now)
{
    if (s->anim_active && now - s->anim_start_ms >= 20u) {
        s->anim_active=0u;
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
    if (s->pet_view) { astra_pet_save(s,s->tick_ms,1); s->pet_view=0u; }
    s->rail_focus=s->popup=s->popup_parent=s->group=s->group_sel=s->flash=0u;
    s->mod_detail=s->anim_active=s->closing=0u;
    if (s->tab >= ASTRA_TABS) s->tab=0u;
    s->row=s->last_row[s->tab];
    if (s->row >= astra_menu_count(s)) s->row=s->last_row[s->tab]=0u;
    s->rail_tab=s->tab;
}

static unsigned first_row(unsigned row, unsigned visible)
{ return row >= visible ? row - visible + 1u : 0u; }

static void popup_open_options(struct astra_state *s, unsigned tab, unsigned row, unsigned parent)
{
    unsigned selected=0u;
    unsigned count=astra_registry_options(s,tab,row,&selected);
    if (!count) return;
    s->popup_tab=tab; s->popup_row=row; s->popup_parent=parent;
    s->popup_count=count; s->popup_sel=selected; s->popup_current=selected;
    s->popup_first=first_row(selected,ASTRA_POP_ROWS);
    s->popup=ASTRA_POP_OPTIONS; s->flash=0u; s->anim_active=0u;
}

static void open_main(struct astra_state *s)
{
    struct astra_item item;
    if (!astra_menu_item(s,s->row,&item)) return;
    if ((s->tab==ASTRA_LOOK || s->tab==ASTRA_MODS) && astra_pack_open_menu(s,s->tab,s->row)) return;
    if (s->tab==ASTRA_LOOK && astra_registry_open_picker(s,s->row)) return;
    if (s->tab == ASTRA_SETTINGS) {
        s->group=s->row+1u; s->group_sel=s->last_group[s->row]; s->popup_tab=ASTRA_SETTINGS;
        s->popup=ASTRA_POP_GROUP; s->popup_sel=s->group_sel;
        s->popup_first=first_row(s->popup_sel,ASTRA_POP_ROWS);
        s->anim_active=0u;
    } else if (item.backend == ASTRA_MLV2_MOD) {
        s->group=0u; s->mod_index=item.key>>8; s->mod_detail=1u;
        s->popup_tab=ASTRA_MODS; s->popup=ASTRA_POP_GROUP;
        s->popup_sel=s->popup_first=s->group_sel=0u;
        s->anim_active=0u;
    } else if (item.backend == ASTRA_SONY_PARAM ||
               (item.backend == ASTRA_LOCAL && s->tab == ASTRA_VIDEO && s->row == 12u)) {
        popup_open_options(s,s->tab,s->row,0u);
    }
}

static void activate_popup(struct astra_state *s)
{
    if (s->popup == ASTRA_POP_GROUP) {
        unsigned row=s->group ? group_rows[s->group-1u][s->popup_sel] : s->popup_sel;
        s->group_sel=s->popup_sel;
        if (s->group) s->last_group[s->group-1u]=s->popup_sel;
        if (s->popup_tab == ASTRA_SETTINGS && row == 29u) {
            s->popup=ASTRA_POP_PET; s->pet_view=1u; s->popup_sel=s->popup_first=0u;
            s->anim_active=0u;
        } else if (s->popup_tab == ASTRA_SETTINGS && row == 22u) {
            astra_open_stock_menu(s);
        } else if (s->popup_tab == ASTRA_SETTINGS && row == 23u) {
            s->popup=ASTRA_POP_ABOUT; s->popup_sel=s->popup_first=0u;
            s->anim_active=0u;
        } else if (s->popup_tab == ASTRA_MODS) {
            struct astra_item item;
            if (!astra_registry_item(s,ASTRA_MODS,row,&item)) return;
            if ((item.key & 255u) == 255u ||
                (!row && s->mod_api && (item.value[0]=='A' || item.value[0]=='R'))) {
                astra_registry_activate(s,ASTRA_MODS,row,1);
                s->popup=ASTRA_POP_NONE; s->mod_detail=0u;
            } else popup_open_options(s,ASTRA_MODS,row,1u);
        } else popup_open_options(s,ASTRA_SETTINGS,row,1u);
    } else if (s->popup == ASTRA_POP_OPTIONS) {
        if (astra_registry_select(s,s->popup_tab,s->popup_row,s->popup_sel)) s->flash=1u;
    } else if (s->popup == ASTRA_POP_PACK) {
        (void)astra_pack_select(s,s->popup_sel);
    } else if (s->popup == ASTRA_POP_PET) {
        if (s->popup_sel == 0u) {
            if (!s->pet_enabled) return;
            if (s->pet_hunger < 90u) s->pet_hunger+=10u; else s->pet_hunger=100u;
        } else if (s->popup_sel == 1u) {
            if (!s->pet_enabled) return;
            if (s->pet_happiness < 90u) s->pet_happiness+=10u; else s->pet_happiness=100u;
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
        s->pet_dirty=1u; s->flash=1u;
    }
}

static void finish_back(struct astra_state *s)
{
    if (!s) return;
    s->anim_active=s->flash=s->closing=0u;
    if (s->popup == ASTRA_POP_PET || s->popup == ASTRA_POP_ABOUT ||
        (s->popup == ASTRA_POP_OPTIONS && s->popup_parent)) {
        if (s->popup == ASTRA_POP_PET) { s->pet_view=0u; astra_pet_save(s,s->tick_ms,1); }
        s->popup=ASTRA_POP_GROUP; s->popup_sel=s->group_sel;
        s->popup_first=first_row(s->popup_sel,ASTRA_POP_ROWS);
    } else if (s->popup) {
        s->popup=s->popup_parent=s->group=s->mod_detail=0u;
    } else if (s->rail_focus) s->rail_focus=0u;
}

void astra_menu_back(struct astra_state *s)
{
    if (!s) return;
    if (s->closing) { finish_back(s); return; }
    if (s->popup) {
        s->flash=0u; s->closing=1u;
        animate(s,ASTRA_ANIM_POP,0,-12);
    } else if (s->rail_focus) {
        finish_back(s);
    }
}

void astra_menu_after_draw(struct astra_state *s)
{
    if (!s || !s->flash) return;
    s->flash=0u;
    if (s->popup == ASTRA_POP_PET) return;
    if (s->popup == ASTRA_POP_OPTIONS && s->popup_tab == ASTRA_SETTINGS && s->popup_row == 28u)
        astra_pet_save(s,s->tick_ms,1);
    astra_menu_back(s);
}

void astra_menu_navigate(struct astra_state *s, uint32_t id, int step)
{
    (void)step;
    if (!s) return;
    /* A new event finishes the previous transition immediately. */
    if (s->closing) finish_back(s);
    s->anim_active=0u;
    if (s->flash) astra_menu_after_draw(s);
    if (s->closing) finish_back(s);
    if (id == 0x15010110u && !s->popup && !s->rail_focus) { astra_menu_exit(s); return; }
    if (id == 0x15010110u || (id == KEY_LEFT && s->popup)) { astra_menu_back(s); return; }
    if (s->popup) {
        if (s->popup == ASTRA_POP_ABOUT) {
            if (id == KEY_ENTER) astra_menu_back(s);
            return;
        }
        unsigned n=s->popup == ASTRA_POP_PET ? ASTRA_PET_ROWS : astra_popup_items(s);
        if (id == KEY_ENTER) { activate_popup(s); return; }
        if (!n) return;
        unsigned old=s->popup_sel, next=old;
        if (id == KEY_UP) { if (next) --next; }
        else if (id == KEY_DOWN) { if (next+1u<n) ++next; }
        else return;
        s->popup_sel=next;
        if (s->popup == ASTRA_POP_PET) {
            s->popup_first = 0u;
            return;
        }
        s->popup_first=first_row(next,s->popup == ASTRA_POP_PACK ? ASTRA_PACK_ROWS : ASTRA_POP_ROWS);
        if (s->popup==ASTRA_POP_GROUP && s->group) s->last_group[s->group-1u]=next;
        return;
    }
    if (s->rail_focus) {
        if (id == KEY_RIGHT || id == KEY_ENTER) {
            s->tab=s->rail_tab; s->row=s->last_row[s->tab]; s->rail_focus=0u;
        } else if (id == KEY_UP) {
            if (s->rail_tab) --s->rail_tab;
        } else if (id == KEY_DOWN) {
            if (s->rail_tab+1u<ASTRA_TABS) ++s->rail_tab;
        }
        return;
    }
    if (id == KEY_LEFT) {
        s->rail_focus=1u; s->rail_tab=s->tab;
        return;
    }
    if (id == KEY_ENTER) { open_main(s); return; }
    unsigned n=astra_menu_count(s), old=s->row, next=old;
    if (id == KEY_UP) { if (next) --next; }
    else if (id == KEY_DOWN) { if (next+1u<n) ++next; }
    else return;
    s->row=next; s->last_row[s->tab]=next;
}

void astra_menu_touch(struct astra_state *s, unsigned x, unsigned y)
{
    if (!s || x>=640u || y>=480u) return;
    if (s->closing) finish_back(s);
    if (s->flash) astra_menu_after_draw(s);
    if (s->closing) finish_back(s);
    s->anim_active=0u;
    if (y < ASTRA_MENU_Y) return;
    /* Left 136px sidebar is always directly tappable (Video, Photo, Look, Mods, Setup). */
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
            s->tab = t; s->row = s->last_row[t]; s->rail_focus = 0u; s->rail_tab = t;
        }
        return;
    }
    if (s->popup) {
        if (y < ASTRA_POP_Y || s->popup == ASTRA_POP_ABOUT) { astra_menu_back(s); return; }
        if (s->popup == ASTRA_POP_PET) {
            if (x >= 369u && y < 420u) {
                unsigned i = 0u, at = ASTRA_PET_Y;
                while (at + ASTRA_PET_H <= y && i < ASTRA_PET_ROWS) { at += ASTRA_PET_H; ++i; }
                if (i < ASTRA_PET_ROWS) { s->popup_sel = i; activate_popup(s); }
            }
            return;
        }
        unsigned rows = (s->popup == ASTRA_POP_PACK) ? ASTRA_PACK_ROWS : ASTRA_POP_ROWS;
        unsigned rh   = (s->popup == ASTRA_POP_PACK) ? ASTRA_PACK_H : ASTRA_POP_H;
        unsigned i = 0u, at = ASTRA_POP_Y;
        while (at + rh <= y && i < rows) { at += rh; ++i; }
        if (i < rows && s->popup_first + i < astra_popup_items(s)) {
            s->popup_sel = s->popup_first + i; activate_popup(s);
        }
        return;
    }
    if (s->rail_focus) { s->rail_focus = 0u; return; }
    unsigned i = 0u, at = ASTRA_MENU_Y;
    while (at + ASTRA_MENU_H <= y && i < ASTRA_MENU_ROWS) { at += ASTRA_MENU_H; ++i; }
    unsigned row = first_row(s->row, ASTRA_MENU_ROWS) + i;
    if (i < ASTRA_MENU_ROWS && row < astra_menu_count(s)) {
        s->row = row; s->last_row[s->tab] = row; open_main(s);
    }
}
