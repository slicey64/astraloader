#ifndef ASTRA_UI_H
#define ASTRA_UI_H
#include <stdint.h>

enum { ASTRA_LIVE, ASTRA_MENU, ASTRA_FN };
enum { ASTRA_VIDEO = 0, ASTRA_CAMERA = 1, ASTRA_LOOK = 2, ASTRA_MODS = 3, ASTRA_SETTINGS = 4, ASTRA_TABS = 5 };
/* Backwards-compatible aliases for host enumeration tools. */
#define ASTRA_RECORD  ASTRA_VIDEO
#define ASTRA_SHOOT   ASTRA_CAMERA
#define ASTRA_COLOR   ASTRA_LOOK
#define ASTRA_MONITOR ASTRA_SETTINGS
#define ASTRA_SYSTEM  ASTRA_SETTINGS

enum { ASTRA_LOCAL, ASTRA_SONY_PARAM, ASTRA_MLV2_MOD, ASTRA_UNAVAILABLE };
enum { ASTRA_VALID_ISO=1u, ASTRA_VALID_SHUTTER=2u, ASTRA_VALID_APERTURE=4u,
       ASTRA_VALID_BATTERY=8u, ASTRA_VALID_SD=16u, ASTRA_VALID_REC=32u,
       ASTRA_VALID_EV=64u, ASTRA_VALID_WAVE=128u, ASTRA_VALID_MODE=256u,
       ASTRA_VALID_REC_TIME=512u };

/* Full-palette theme IDs (stored in s->opacity bits 8..11, zero ABI change). */
enum {
    ASTRA_THEME_OBSIDIAN = 0,
    ASTRA_THEME_LIQUID_GLASS = 1,
    ASTRA_THEME_POLAR_WHITE = 2,
    ASTRA_THEME_CUSTOM = 3,
    ASTRA_THEME_COUNT = 4
};

#define ASTRA_RING_SIZE 32u
#define ASTRA_FN_SLOTS 8u
#define ASTRA_WAVE_BINS 48u
struct astra_color { uint8_t r,g,b,a; };
struct astra_rect { int16_t x,y,w,h; };
typedef void (*astra_fill_fn)(void *, const struct astra_color *, const struct astra_rect *);
struct astra_event { uint32_t id, value, new_state, old_state, extra[2], ms, generation; };

/* Full-palette theme controlling every menu surface. */
struct astra_theme {
    struct astra_color canvas, rail_bg, card_bg, card_sel;
    struct astra_color card_border, card_bevel, divider;
    struct astra_color text_primary, text_secondary, text_muted;
    struct astra_color accent_primary, accent_secondary;
    struct astra_color toggle_on, toggle_off;
    struct astra_color icon_active, icon_inactive;
};

/* Private adapter ABI. Also auto-bound from ShimState + 0x100 when a matching
 * ASTRA_PROVIDER_MAGIC provider is published by a loader core. */
#define ASTRA_PROVIDER_MAGIC 0x31504141u
#define ASTRA_MOD_ENABLED 1u
#define ASTRA_MOD_ACTION 2u
struct astra_mod_info { char name[32]; uint32_t flags, sub_count; };
struct astra_sub_info { char label[32]; uint32_t value, count; };
struct astra_mod_provider {
    uint32_t magic, version, size;
    uint32_t (*count)(void);
    int (*info)(uint32_t, struct astra_mod_info *);
    int (*sub_info)(uint32_t, uint32_t, struct astra_sub_info *);
    int (*toggle)(uint32_t);
    int (*set_sub)(uint32_t, uint32_t, uint32_t);
    int (*action)(uint32_t);
};
struct astra_item { const char *label; uint32_t backend, key; char name[32], value[32]; };
struct astra_state {
    uint32_t view, tab, row, fn_slot;
    uint32_t grid, waveform, red_frame, ev_meter, opacity;
    uint32_t fn_slots[ASTRA_FN_SLOTS], custom_buttons[4];
    uint32_t active, usb, skip_enabled, dirty, tick_ms, draw_count, ge;
    uint32_t valid, mode, recording, iso, shutter_num, shutter_den;
    uint32_t aperture_tenths, battery_pct, sd_seconds, rec_seconds;
    int32_t ev_tenths;
    uint8_t wave[ASTRA_WAVE_BINS];
    uint32_t head, tail, producer_lock, nav_reset, generation, swallow_rel_mask;
    uint32_t held_ids[32], menu_down, menu_forwarded, menu_ms;
    uint32_t saved_r0, saved_r1, saved_event[6];
    struct astra_event ring[ASTRA_RING_SIZE];
    /* Native UI ownership and deferred OSD cleanup. */
    uint32_t stock_escape, playback, playback_ms, clr_left, scene_warned;
    const struct astra_mod_provider *mod_api;
    uint32_t mod_detail, mod_index;
    /* Main menu state. The Live View and Fn drawer use the fields above. */
    uint32_t last_row[ASTRA_TABS], last_group[5], rail_focus, rail_tab;
    uint32_t popup, popup_parent, popup_tab, popup_row, popup_sel, popup_first, popup_count, popup_current;
    uint32_t group, group_sel, flash, closing, anim_active, anim_kind, anim_start_ms;
    int32_t anim_from, anim_to;
    uint32_t option_value[32];
    uint8_t option_locked[32];
    uint32_t pet_enabled, pet_view, pet_hunger, pet_happiness, pet_age_mins, pet_photos;
    uint32_t pet_last_save_sec, pet_last_age_ms, pet_shutter_down, pet_shots_pending;
    uint32_t pet_recording, pet_record_known, pet_dirty, pet_last_save_ms, pet_style;
    uint32_t stock_menu_open;
    uint32_t og_live, og_top, last_stock_poll;
};

/* Packed sub-options stored in upper bits of existing uint32_t state fields
 * so struct astra_state retains its exact binary layout and ABI. */
#define ASTRA_GRID_MODE(s)      ((s)->grid & 3u)
#define ASTRA_ASPECT_GUIDE(s)   (((s)->grid >> 8) & 7u)
#define ASTRA_MATTE_OPACITY(s)  (((s)->grid >> 12) & 3u) /* 0=65%, 1=Lines, 2=40%, 3=95% */
#define ASTRA_ANAMORPHIC(s)     ((((s)->grid >> 16) & 7u) < 5u ? (((s)->grid >> 16) & 7u) : 0u)
#define ASTRA_WAVE_ON(s)        ((s)->waveform & 1u)
#define ASTRA_SAFE_AREA(s)      (((s)->waveform >> 8) & 3u)
#define ASTRA_CLIP_ALERT(s)     ((((s)->waveform >> 12) & 3u) < 3u ? (((s)->waveform >> 12) & 3u) : 0u)
#define ASTRA_TALLY_ON(s)       ((s)->red_frame & 1u)
#define ASTRA_TALLY_STYLE(s)    (((s)->red_frame >> 8) & 3u)
#define ASTRA_SHUTTER_ANGLE(s)  ((((s)->red_frame >> 12) & 7u) < 5u ? (((s)->red_frame >> 12) & 7u) : 0u)
#define ASTRA_STOP_METER_ON(s)  ((s)->ev_meter & 1u)
#define ASTRA_CENTER_MARK(s)    (((s)->ev_meter >> 8) & 3u)
#define ASTRA_HUD_OPACITY(s)    ((s)->opacity & 3u)
#define ASTRA_THEME(s)          (((s)->opacity >> 8) & 7u)
#define ASTRA_CUSTOM_ACC(s)     (((s)->opacity >> 12) & 7u)
#define ASTRA_USB_STOCK(s)      (((s)->opacity >> 16) & 1u)
#define ASTRA_USB_CUSTOM_ON(s)  (!ASTRA_USB_STOCK(s))
#define ASTRA_SAFE_GUARD_OFF(s) (((s)->opacity >> 17) & 1u)
#define ASTRA_SAFE_GUARD_ON(s)  (!ASTRA_SAFE_GUARD_OFF(s))
#define ASTRA_ACTIVE_PROFILE(s) (((s)->opacity >> 18) & 3u)
#define ASTRA_FN_ASTRA_ON(s)    (((s)->opacity >> 20) & 1u) /* 0=Stock Sony Fn (default), 1=Astra Fn drawer */
#define ASTRA_PET_SPECIES(s)    ((s)->pet_style & 3u)
#define ASTRA_PET_COLOR(s)      ((((s)->pet_style >> 4) & 7u) < 5u ? (((s)->pet_style >> 4) & 7u) : 0u)
#define ASTRA_PET_HAT(s)        ((((s)->pet_style >> 8) & 7u) < 7u ? (((s)->pet_style >> 8) & 7u) : 0u)

#define ASTRA_QUICK_BIND        0x40000000u
#define ASTRA_QUICK_COUNT       7u

/* Live Tamagotchi mood, transfer, clock, and mod-hat status flags. */
enum {
    ASTRA_PET_SLEEPY   = 1u,
    ASTRA_PET_HOT      = 2u,
    ASTRA_PET_STUFFED  = 4u,
    ASTRA_PET_NIGHT    = 8u,
    ASTRA_PET_XFER     = 16u,
    ASTRA_PET_FILMSIMS = 32u,
    ASTRA_PET_OPENGATE = 64u
};

/* Shared left-rail menu & Fn geometry for rendering and touch hit testing. */
#define ASTRA_RAIL_W 136u
#define ASTRA_GRID_COLS 2u
#define ASTRA_GRID_ROWS 4u
#define ASTRA_GRID_X 72u
#define ASTRA_GRID_Y 64u
#define ASTRA_GRID_W 266u
#define ASTRA_GRID_H 94u
#define ASTRA_GRID_GAP 10u
#define ASTRA_LIST_X 137u
#define ASTRA_LIST_Y 60u
#define ASTRA_LIST_W 503u
#define ASTRA_LIST_H 60u
#define ASTRA_FN_Y 336u
#define ASTRA_FN_W 160u
#define ASTRA_FN_H 72u

#define ASTRA_CORE_BRIDGE_OFF 2304u
#define ASTRA_MENU_ROWS 7u
#define ASTRA_MENU_Y 60u
#define ASTRA_MENU_H 60u
#define ASTRA_POP_ROWS 6u
#define ASTRA_POP_Y 120u
#define ASTRA_POP_H 60u
#define ASTRA_PACK_ROWS 4u
#define ASTRA_PACK_H 90u
#define ASTRA_PET_ROWS 5u
#define ASTRA_PET_Y 120u
#define ASTRA_PET_H 60u
enum { ASTRA_POP_NONE, ASTRA_POP_GROUP, ASTRA_POP_OPTIONS, ASTRA_POP_PET, ASTRA_POP_ABOUT, ASTRA_POP_PACK };
enum { ASTRA_ANIM_NONE, ASTRA_ANIM_FOCUS, ASTRA_ANIM_POP, ASTRA_ANIM_RAIL };

/* Implemented by the lifecycle/renderer and input modules. */
unsigned astra_draw(const struct astra_state *s, void *canvas, astra_fill_fn fill);
void astra_wake(struct astra_state *s);
int astra_input(void *self, void *dispatcher, const uint32_t *event);
void astra_input_drain(struct astra_state *s);
int astra_should_skip(void);
unsigned astra_registry_count(const struct astra_state *s, unsigned tab);
int astra_registry_item(const struct astra_state *s, unsigned tab, unsigned row, struct astra_item *out);
unsigned astra_registry_mod_count(const struct astra_state *s);
int astra_registry_mod_item(const struct astra_state *s, unsigned row, struct astra_item *out);
const char *astra_registry_value(const struct astra_state *s, const struct astra_item *item);
int astra_registry_binding(const struct astra_state *s, uint32_t binding, struct astra_item *out);
int astra_registry_bind(struct astra_state *s, const struct astra_mod_provider *api);
void astra_registry_probe(struct astra_state *s);
int astra_core_sub_value_name(const struct astra_state *s, unsigned index, unsigned sub,
                              unsigned val, char out[32]);
void astra_registry_init(struct astra_state *s);
void astra_registry_activate_binding(struct astra_state *s, uint32_t binding);
void astra_registry_activate(struct astra_state *s, unsigned tab, unsigned row, int direction);
unsigned astra_registry_options(struct astra_state *s, unsigned tab, unsigned row, unsigned *selected);
int astra_registry_option_label(const struct astra_state *s, unsigned tab, unsigned row,
                                unsigned index, char out[32]);
int astra_registry_select(struct astra_state *s, unsigned tab, unsigned row, unsigned index);
unsigned astra_menu_count(const struct astra_state *s);
int astra_menu_item(const struct astra_state *s, unsigned index, struct astra_item *out);
unsigned astra_popup_items(const struct astra_state *s);
int astra_popup_item(const struct astra_state *s, unsigned index, struct astra_item *out);
void astra_menu_navigate(struct astra_state *s, uint32_t id, int step);
void astra_menu_touch(struct astra_state *s, unsigned x, unsigned y);
void astra_menu_touch_event(struct astra_state *s, unsigned x, unsigned y, unsigned phase);
unsigned astra_mod_cat_count(const struct astra_state *s);
int astra_mod_cat_header(const struct astra_state *s, unsigned row, struct astra_item *out);
unsigned astra_mod_cat_items(const struct astra_state *s, unsigned cat);
int astra_mod_cat_item(const struct astra_state *s, unsigned cat, unsigned row, struct astra_item *out);
int astra_is_direct_toggle(const struct astra_state *s, unsigned tab, unsigned row);
int astra_direct_toggle(struct astra_state *s, unsigned tab, unsigned row);
int astra_mod_sub_count(const struct astra_state *s, unsigned mod_index);
int astra_mod_sub_binary(const struct astra_state *s, unsigned mod_index, unsigned sub);
int astra_pack_open_mod(struct astra_state *s, unsigned mod_index, unsigned tab, unsigned keep_group);
void astra_menu_back(struct astra_state *s);
void astra_menu_exit(struct astra_state *s);
void astra_open_stock_menu(struct astra_state *s);
int astra_registry_open_picker(struct astra_state *s,unsigned row);
unsigned astra_pack_count(const struct astra_state *s, unsigned kind);
int astra_pack_item(const struct astra_state *s, unsigned kind, unsigned index,
                    char name[24], char desc[44], char badge[16],
                    int *is_active, int *is_empty);
int astra_pack_open_menu(struct astra_state *s, unsigned tab, unsigned row);
int astra_pack_select(struct astra_state *s, unsigned index);
void astra_menu_reset(struct astra_state *s);
void astra_menu_frame(struct astra_state *s, uint32_t now);
void astra_menu_after_draw(struct astra_state *s);
int astra_menu_anim_value(const struct astra_state *s, unsigned kind, int fallback);
void astra_pet_tick(struct astra_state *s, uint32_t now);
int astra_pet_hat_unlocked(const struct astra_state *s, unsigned hat);
uint32_t astra_pet_live_flags(const struct astra_state *s);
uint32_t astra_usb_seed(const struct astra_state *s);
void astra_usb_on_connect(struct astra_state *s, uint32_t now);
void astra_telemetry_poll_usb(struct astra_state *s, uint32_t now);
void astra_pet_save(struct astra_state *s, uint32_t now, int force);
void astra_pet_load(struct astra_state *s, uint32_t now);
int astra_cfg_load(struct astra_state *s, unsigned profile);
int astra_cfg_save(struct astra_state *s, unsigned profile);
void astra_cfg_mark_dirty(struct astra_state *s);
int astra_conflict_check(const struct astra_state *s, unsigned mod_index, char out[32]);
int astra_active_warning(const struct astra_state *s, char out[36]);
void astra_shutter_angle_info(const struct astra_state *s, unsigned *deg_x10, int *locked);
void astra_telemetry_note_conflict(struct astra_state *s, const char *msg);
int astra_telemetry_conflict_toast(const struct astra_state *s, char out[36]);
#endif
