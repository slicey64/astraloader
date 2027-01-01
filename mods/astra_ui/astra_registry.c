/* UI settings, live native Sony parameter mapping, dynamic Video/Look mod
 * integration, full-palette theme selection, and verified MlModsApi adapter. */
#include "astra_ui.h"
#include "astra_telemetry.h"
#include "../ui_test_common/pr_hub.h"
#include "../cinema_common/astra_mbox.h"

/* Weak fallbacks for host-only renderer builds that do not link astra_telemetry.c. */
__attribute__((weak)) int astra_sony_get(const struct astra_state *s, unsigned slot, int32_t *out, int *grayed)
{ (void)s; (void)slot; (void)out; (void)grayed; return 0; }
__attribute__((weak)) int astra_sony_step(struct astra_state *s, unsigned slot, int direction)
{ (void)s; (void)slot; (void)direction; return 0; }
__attribute__((weak)) unsigned astra_sony_options(const struct astra_state *s, unsigned slot,
    uint32_t values[32], uint8_t locked[32], unsigned *selected)
{ (void)s; (void)slot; (void)values; (void)locked; (void)selected; return 0u; }
__attribute__((weak)) int astra_sony_select(struct astra_state *s, unsigned slot, uint32_t value)
{ (void)s; (void)slot; (void)value; return 0; }
__attribute__((weak)) uint32_t astra_sony_fps(const struct astra_state *s)
{ (void)s; return 0u; }
__attribute__((weak)) unsigned astra_anim_ease(const struct astra_state *s, unsigned kind,
                                               int *dir_out, int *amp_out)
{ (void)s; (void)kind; if (dir_out) *dir_out = 0; if (amp_out) *amp_out = 0; return 0u; }
__attribute__((weak)) void astra_menu_focus_pos(const struct astra_state *s, int *rail_y, int *fx, int *fy)
{
    unsigned tab = (s && s->tab < ASTRA_TABS) ? s->tab : 0u;
    unsigned row = s ? s->row : 0u;
    int ty = (tab == ASTRA_SETTINGS) ? 426 : (int)(28u + tab * 62u);
    int tx, tfy;
    if (tab == ASTRA_VIDEO || tab == ASTRA_CAMERA || tab == ASTRA_LOOK) {
        unsigned local = row & 7u;
        tx = (int)ASTRA_GRID_X + (int)(local & 1u) * (int)(ASTRA_GRID_W + ASTRA_GRID_GAP);
        tfy = (int)ASTRA_GRID_Y + (int)(local >> 1) * (int)(ASTRA_GRID_H + ASTRA_GRID_GAP);
    } else {
        unsigned vis = row >= 8u ? 7u : row;
        tx = (int)ASTRA_LIST_X;
        tfy = (int)ASTRA_LIST_Y + (int)vis * (int)ASTRA_LIST_H;
    }
    if (rail_y) *rail_y = ty;
    if (fx) *fx = tx;
    if (fy) *fy = tfy;
}
__attribute__((weak)) const struct astra_theme *astra_custom_theme_ro(const struct astra_state *s)
{ (void)s; return (const struct astra_theme *)0; }
__attribute__((weak)) int astra_core_sub_value_name(const struct astra_state *s, unsigned index,
                                                    unsigned sub, unsigned val, char out[32])
{ (void)s; (void)index; (void)sub; (void)val; (void)out; return 0; }
__attribute__((weak)) void astra_shutter_sync_reset(struct astra_state *s) { (void)s; }
__attribute__((weak)) void astra_telemetry_note_conflict(struct astra_state *s, const char *msg)
{ (void)s; (void)msg; }
__attribute__((weak)) int astra_telemetry_conflict_toast(const struct astra_state *s, char out[36])
{ (void)s; if (out) out[0] = 0; return 0; }
__attribute__((weak)) void astra_shutter_angle_info(const struct astra_state *s, unsigned *deg_x10, int *locked)
{ (void)s; if (deg_x10) *deg_x10 = 0u; if (locked) *locked = 0; }
__attribute__((weak)) int astra_cfg_load(struct astra_state *s, unsigned profile)
{ (void)s; (void)profile; return 0; }
__attribute__((weak)) int astra_cfg_save(struct astra_state *s, unsigned profile)
{ (void)s; (void)profile; return 0; }
__attribute__((weak)) void astra_cfg_mark_dirty(struct astra_state *s) { (void)s; }

#define SONY_NONE 0xffu
#define VIDEO_NATIVE_COUNT 13u
#define CAMERA_NATIVE_COUNT 17u
#define LOOK_NATIVE_COUNT 5u
#define LOCAL_SETTINGS_COUNT 10u
#define SETTINGS_TOTAL_COUNT 42u
#define MOD_BIND 0x80000000u
#define MOD_LIMIT 64u
#define SUB_LIMIT 16u

static const char video_items[VIDEO_NATIVE_COUNT][24] = {
    "File format", "Record setting", "Movie exposure", "Proxy recording",
    "Audio rec", "Audio level", "Audio out timing", "Wind noise",
    "Auto slow shutter", "Movie SteadyShot", "AF drive speed", "AF track sens",
    "Shutter angle"
};
static const uint8_t video_slots[VIDEO_NATIVE_COUNT] = {
    ASTRA_SONY_MFMT, ASTRA_SONY_MREC, ASTRA_SONY_MEXP, ASTRA_SONY_PROXY,
    ASTRA_SONY_AUDIO_REC, ASTRA_SONY_AUDIO, ASTRA_SONY_AUDIO_OUT, ASTRA_SONY_WIND,
    ASTRA_SONY_SLOWSHT, ASTRA_SONY_STEADY_M, ASTRA_SONY_AF_SPEED, ASTRA_SONY_AF_TRACK,
    SONY_NONE
};

static const char camera_items[CAMERA_NATIVE_COUNT][20] = {
    "Image quality", "RAW file type", "Aspect ratio", "Focus mode",
    "Focus area", "Face / Eye AF", "Subject detect", "Drive mode",
    "Metering", "Silent shooting", "e-Front curtain", "SteadyShot",
    "APS-C / S35", "ISO", "High ISO NR", "Long exp. NR", "Auto review"
};
static const uint8_t camera_slots[CAMERA_NATIVE_COUNT] = {
    ASTRA_SONY_SQUAL, ASTRA_SONY_RAW_TYPE, ASTRA_SONY_ASPECT, ASTRA_SONY_FMODE,
    ASTRA_SONY_FAREA, ASTRA_SONY_FACE, ASTRA_SONY_SUBJECT, ASTRA_SONY_DRIVE,
    ASTRA_SONY_METER, ASTRA_SONY_SILENT, ASTRA_SONY_EFCS, ASTRA_SONY_STEADY_S,
    ASTRA_SONY_APSC, ASTRA_SONY_ISO, ASTRA_SONY_HI_ISO_NR, ASTRA_SONY_LONG_NR,
    ASTRA_SONY_AUTO_REV
};

static const char look_items[LOOK_NATIVE_COUNT][20] = {
    "Picture profile", "Creative style", "Gamma assist", "Color space", "DRO / HDR"
};
static const uint8_t look_slots[LOOK_NATIVE_COUNT] = {
    ASTRA_SONY_PP, ASTRA_SONY_CSTYLE, ASTRA_SONY_GAMMA, ASTRA_SONY_CSPACE, ASTRA_SONY_DRO
};

static const char settings_items[SETTINGS_TOTAL_COUNT][20] = {
    "Theme", "Custom accent", "Grid overlay", "Aspect guide",
    "Safe area", "Center marker", "Histogram", "Rec tally",
    "Tally style", "HUD opacity",
    "Fn slot 1", "Fn slot 2", "Fn slot 3", "Fn slot 4",
    "Fn slot 5", "Fn slot 6", "Fn slot 7", "Fn slot 8",
    "C1 button", "C2 button", "C3 button", "AEL button",
    "Stock menu", "About",
    "Peaking level", "Peaking color", "Zebra", "Power save time",
    "Pet enabled", "Open pet",
    "Touch operation", "Rec media", "Finder / Monitor",
    "Stop meter", "USB screen",
    "Matte mask", "Anamorphic", "Clip alert",
    "Safe guard", "Save profile", "Load profile", "Fn key"
};

static const char theme_names[ASTRA_THEME_COUNT][16] = {
    "Obsidian", "Liquid Glass", "Polar White", "Custom"
};
static const char custom_acc_names[8][10] = {
    "Emerald", "Cobalt", "Orange", "Cyan", "Amber", "Rose", "Violet", "Ice"
};
static const char grid_names[4][10]    = {"Off", "Thirds", "Square", "Cross"};
static const char aspect_names[8][12]  = {
    "Off", "2.39:1", "1.85:1", "4:5", "9:16", "16:9+9:16", "2.39+4:5", "2.39+9:16"
};
static const char matte_names[4][10]   = {"65%", "Lines", "40%", "95%"};
static const char ana_names[5][8]      = {"Off", "1.33x", "1.5x", "1.8x", "2.0x"};
static const char clip_names[3][10]    = {"Off", "Hist", "Border"};
static const char sh_angle_names[5][10]= {"Off", "180 deg", "90 deg", "360 deg", "172.8"};
static const char profile_names[4][12] = {"Default", "Profile 1", "Profile 2", "Profile 3"};
static const char quick_names[ASTRA_QUICK_COUNT][18] = {
    "Next Film Look", "Film Picker", "Next Recipe", "Recipe Picker",
    "Shutter Angle", "Anamorphic", "Clip Alert"
};
static const char safe_names[3][10]    = {"Off", "90%", "80%"};
static const char center_names[4][10]  = {"Off", "Cross", "Box", "Dot"};
static const char tally_names[3][10]   = {"Border", "Corners", "Bar"};
static const char opacity_names[4][10] = {"Low", "Medium", "High", "Full"};

static void copy_text(char dst[32], const char *src)
{
    unsigned i = 0;
    while (i < 31u && src[i]) { dst[i] = src[i]; ++i; }
    dst[i] = 0;
}

static void fmt_u32(char dst[32], uint32_t v)
{
    static const uint32_t places[10] = {
        1000000000u, 100000000u, 10000000u, 1000000u, 100000u,
        10000u, 1000u, 100u, 10u, 1u
    };
    unsigned n = 0, started = 0;
    for (unsigned i = 0; i < 10u; ++i) {
        unsigned d = 0;
        while (v >= places[i]) { v -= places[i]; ++d; }
        if (d || started || i == 9u) { dst[n++] = (char)('0' + d); started = 1; }
    }
    dst[n] = 0;
}

static int ci_contains(const char *hay, const char *needle)
{
    for (unsigned i = 0; hay[i]; ++i) {
        unsigned j = 0;
        while (needle[j] && hay[i + j]) {
            char a = hay[i + j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (a != needle[j]) break;
            ++j;
        }
        if (!needle[j]) return 1;
    }
    return 0;
}

static int is_video_mod_name(const char *name)
{
    return ci_contains(name, "open") || ci_contains(name, "6k") ||
           ci_contains(name, "xavc") || ci_contains(name, "422") ||
           ci_contains(name, "cine") || ci_contains(name, "nr") ||
           ci_contains(name, "120p") || ci_contains(name, "bitrate") ||
           ci_contains(name, "false color") || ci_contains(name, "steady") ||
           ci_contains(name, "wobble") || ci_contains(name, "long") ||
           ci_contains(name, "eye") || ci_contains(name, "raw") ||
           ci_contains(name, "motion") || ci_contains(name, "gyro");
}

static int is_look_mod_name(const char *name)
{
    if (ci_contains(name, "raw")) return 0;
    return ci_contains(name, "film") || ci_contains(name, "sim") ||
           ci_contains(name, "recipe") || ci_contains(name, "arri") ||
           ci_contains(name, "lut") || ci_contains(name, "color");
}

static void format_sony_val(unsigned slot, int32_t v, char out[32])
{
    switch (slot) {
    case ASTRA_SONY_MFMT:
        if (v == 5) copy_text(out, "XAVC S 4K");
        else if (v == 4 || v == 3) copy_text(out, "XAVC S HD");
        else if (v == 0 || v == 1) copy_text(out, "AVCHD");
        else if (v == 2) copy_text(out, "MP4");
        else fmt_u32(out, (uint32_t)v);
        return;
    case ASTRA_SONY_MREC:
        switch (v) {
        case 17: copy_text(out, "24p 100M"); return;
        case 16: copy_text(out, "24p 60M"); return;
        case 15: copy_text(out, "24p 50M"); return;
        case 23: copy_text(out, "30p 100M"); return;
        case 22: copy_text(out, "30p 60M"); return;
        case 21: copy_text(out, "30p 50M"); return;
        case 40: copy_text(out, "30p 16M"); return;
        case 20: copy_text(out, "25p 100M"); return;
        case 19: copy_text(out, "25p 60M"); return;
        case 18: copy_text(out, "25p 50M"); return;
        case 41: copy_text(out, "25p 16M"); return;
        case 25: copy_text(out, "60p 50M"); return;
        case 38: copy_text(out, "60p 25M"); return;
        case 24: copy_text(out, "50p 50M"); return;
        case 39: copy_text(out, "50p 25M"); return;
        case 28: copy_text(out, "120p 100M"); return;
        case 29: copy_text(out, "120p 60M"); return;
        case 27: copy_text(out, "120p 50M"); return;
        case 30: copy_text(out, "100p 100M"); return;
        case 31: copy_text(out, "100p 60M"); return;
        case 26: copy_text(out, "100p 50M"); return;
        case 6:  copy_text(out, "60p 28M"); return;
        case 7:  copy_text(out, "50p 28M"); return;
        case 0:  copy_text(out, "60i 24M"); return;
        case 1:  copy_text(out, "50i 24M"); return;
        case 2:  copy_text(out, "60i 17M"); return;
        case 3:  copy_text(out, "50i 17M"); return;
        case 8:  copy_text(out, "24p 24M"); return;
        case 9:  copy_text(out, "25p 24M"); return;
        case 10: copy_text(out, "24p 17M"); return;
        case 11: copy_text(out, "25p 17M"); return;
        default: fmt_u32(out, (uint32_t)v); return;
        }
    case ASTRA_SONY_MEXP:
        if (v == 3) copy_text(out, "Program");
        else if (v == 0) copy_text(out, "Aperture");
        else if (v == 1) copy_text(out, "Shutter");
        else if (v == 2) copy_text(out, "Manual");
        else copy_text(out, "Auto");
        return;
    case ASTRA_SONY_PROXY:
    case ASTRA_SONY_AUDIO_REC:
    case ASTRA_SONY_WIND:
    case ASTRA_SONY_SLOWSHT:
    case ASTRA_SONY_STEADY_S:
    case ASTRA_SONY_SILENT:
    case ASTRA_SONY_EFCS:
    case ASTRA_SONY_LONG_NR:
    case ASTRA_SONY_TOUCH_OP:
        copy_text(out, v == 0 ? "On" : "Off");
        return;
    case ASTRA_SONY_AUDIO_OUT:
        copy_text(out, v == 0 ? "Live" : "Lip Sync");
        return;
    case ASTRA_SONY_AF_SPEED:
        copy_text(out, v == 0 ? "Fast" : (v == 1 ? "Normal" : "Slow"));
        return;
    case ASTRA_SONY_AF_TRACK:
        copy_text(out, v == 0 ? "Responsive" : "Standard");
        return;
    case ASTRA_SONY_RAW_TYPE:
        copy_text(out, v == 0 ? "Compressed" : "Uncompressed");
        return;
    case ASTRA_SONY_SUBJECT:
        copy_text(out, v == 0 ? "Human" : "Animal");
        return;
    case ASTRA_SONY_HI_ISO_NR:
        copy_text(out, v == 0 ? "Normal" : (v == 1 ? "Low" : (v == 2 ? "Off" : "Auto")));
        return;
    case ASTRA_SONY_AUTO_REV:
        copy_text(out, v == 0 ? "10 Sec" : (v == 1 ? "5 Sec" : (v == 2 ? "2 Sec" : "Off")));
        return;
    case ASTRA_SONY_CSPACE:
        copy_text(out, v == 0 ? "sRGB" : "AdobeRGB");
        return;
    case ASTRA_SONY_PEAK_LVL:
        copy_text(out, v == 0 ? "High" : (v == 1 ? "Mid" : (v == 2 ? "Low" : "Off")));
        return;
    case ASTRA_SONY_PEAK_COL:
        copy_text(out, v == 0 ? "Red" : (v == 1 ? "Yellow" : "White"));
        return;
    case ASTRA_SONY_ZEBRA: {
        static const char zb[11][8] = {
            "Off", "70", "75", "80", "85", "90", "95", "100", "100+", "C1", "C2"
        };
        if (v >= 0 && v < 11) copy_text(out, zb[v]);
        else fmt_u32(out, (uint32_t)v);
        return;
    }
    case ASTRA_SONY_POWERSAVE: {
        static const char ps[6][8] = {"30 Min", "5 Min", "2 Min", "1 Min", "20 Sec", "10 Sec"};
        if (v >= 0 && v < 6) copy_text(out, ps[v]);
        else fmt_u32(out, (uint32_t)v);
        return;
    }
    case ASTRA_SONY_REC_MEDIA:
        copy_text(out, v == 0 ? "Slot 1" : "Slot 2");
        return;
    case ASTRA_SONY_FINDER_LCD:
        copy_text(out, v == 0 ? "Auto" : (v == 1 ? "Finder" : "Monitor"));
        return;
    case ASTRA_SONY_AUDIO:
        if (v >= 0 && v <= 31) fmt_u32(out, (uint32_t)v);
        else copy_text(out, "--");
        return;
    case ASTRA_SONY_STEADY_M:
        if (v == 0) copy_text(out, "On");
        else if (v == 1 || v == 4) copy_text(out, "Off");
        else if (v == 2) copy_text(out, "Active");
        else if (v == 3) copy_text(out, "Standard");
        else if (v == 5) copy_text(out, "Int Active");
        else fmt_u32(out, (uint32_t)v);
        return;
    case ASTRA_SONY_SQUAL: {
        static const char q[5][8] = {"RAW", "RAW+J", "X.FINE", "FINE", "STD"};
        if (v >= 0 && v < 5) copy_text(out, q[v]);
        else fmt_u32(out, (uint32_t)v);
        return;
    }
    case ASTRA_SONY_ASPECT:
        copy_text(out, v == 0 ? "3:2" : (v == 1 ? "16:9" : (v == 2 ? "4:3" : "1:1")));
        return;
    case ASTRA_SONY_FMODE:
        if (v == 0) copy_text(out, "AF-S");
        else if (v == 1) copy_text(out, "AF-A");
        else if (v == 2) copy_text(out, "AF-C");
        else if (v == 4) copy_text(out, "DMF");
        else if (v == 6) copy_text(out, "MF");
        else fmt_u32(out, (uint32_t)v);
        return;
    case ASTRA_SONY_FAREA:
        if (v == 0) copy_text(out, "Wide");
        else if (v == 1) copy_text(out, "Zone");
        else if (v == 2) copy_text(out, "Center");
        else if (v == 3) copy_text(out, "Flex Spot");
        else if (v == 4) copy_text(out, "Expand Flex");
        else if (v >= 11 && v <= 27) copy_text(out, "Flex Spot");
        else fmt_u32(out, (uint32_t)v);
        return;
    case ASTRA_SONY_FACE:
        if (v == 0) copy_text(out, "Off");
        else if (v == 1) copy_text(out, "On (Reg)");
        else if (v == 2) copy_text(out, "On");
        else fmt_u32(out, (uint32_t)v);
        return;
    case ASTRA_SONY_DRIVE:
        if (v == 0) copy_text(out, "Single");
        else if (v == 1) copy_text(out, "Cont");
        else if (v == 2) copy_text(out, "Cont Lo");
        else if (v == 3) copy_text(out, "Cont Mid");
        else if (v == 4) copy_text(out, "Cont Hi");
        else if (v == 5) copy_text(out, "Cont Hi+");
        else fmt_u32(out, (uint32_t)v);
        return;
    case ASTRA_SONY_METER:
        if (v == 0 || v == 2) copy_text(out, "Multi");
        else if (v == 1 || v == 3) copy_text(out, "Center");
        else if (v == 6 || v == 4) copy_text(out, "Spot");
        else if (v == 7) copy_text(out, "Spot Large");
        else if (v == 8) copy_text(out, "Entire Avg");
        else if (v == 9) copy_text(out, "Highlight");
        else fmt_u32(out, (uint32_t)v);
        return;
    case ASTRA_SONY_APSC:
        copy_text(out, v == 0 ? "Auto" : (v == 1 ? "Manual" : "Off"));
        return;
    case ASTRA_SONY_ISO: {
        static const uint32_t tbl[60] = {
            0u, 0u, 50u, 64u, 80u, 80u, 100u, 100u, 125u, 125u,
            160u, 200u, 250u, 320u, 400u, 500u, 640u, 800u, 1000u, 1250u,
            1600u, 2000u, 2500u, 3200u, 4000u, 5000u, 6400u, 8000u, 10000u, 12800u,
            16000u, 20000u, 25600u, 32000u, 40000u, 51200u, 64000u, 80000u, 102400u, 128000u,
            160000u, 204800u, 256000u, 320000u, 409600u, 16000u, 20000u, 25600u, 32000u, 40000u,
            51200u, 64000u, 80000u, 102400u, 128000u, 160000u, 204800u, 256000u, 320000u, 409600u
        };
        if (v == 1) copy_text(out, "AUTO");
        else if (v >= 2 && v < 60) fmt_u32(out, tbl[v]);
        else fmt_u32(out, (uint32_t)v);
        return;
    }
    case ASTRA_SONY_PP:
        if (v >= 0 && v <= 9) {
            out[0] = 'P'; out[1] = 'P';
            if (v == 9) { out[2] = '1'; out[3] = '0'; out[4] = 0; }
            else { out[2] = (char)('1' + v); out[3] = 0; }
        } else {
            copy_text(out, "Off");
        }
        return;
    case ASTRA_SONY_CSTYLE: {
        static const char cs[14][12] = {
            "Standard", "Vivid", "Neutral", "Clear", "Deep", "Light",
            "Portrait", "Landscape", "Sunset", "Night", "Autumn", "B&W",
            "Real", "Sepia"
        };
        if (v >= 0 && v < 14) copy_text(out, cs[v]);
        else fmt_u32(out, (uint32_t)v);
        return;
    }
    case ASTRA_SONY_GAMMA: {
        static const char gm[6][10] = {"Off", "Auto", "S-Log2", "S-Log3", "HLG 2020", "HLG 709"};
        if (v >= 0 && v < 6) copy_text(out, gm[v]);
        else fmt_u32(out, (uint32_t)v);
        return;
    }
    case ASTRA_SONY_DRO: {
        static const char dr[8][10] = {
            "Off", "DRO Auto", "DRO Lv1", "DRO Lv2", "DRO Lv3", "DRO Lv4", "DRO Lv5", "HDR Auto"
        };
        if (v >= 0 && v < 8) copy_text(out, dr[v]);
        else if (v >= 8 && v <= 13) copy_text(out, "Auto HDR");
        else fmt_u32(out, (uint32_t)v);
        return;
    }
    default:
        if (v >= 0) fmt_u32(out, (uint32_t)v);
        else copy_text(out, "--");
        return;
    }
}

static int self_name(const char *p)
{
    const char name[] = "astraui";
    for (unsigned i = 0; name[i]; ++i) {
        char c = p[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != name[i]) return 0;
    }
    return p[7] == 0;
}

static int mod_info(const struct astra_state *s, unsigned index, struct astra_mod_info *out)
{
    if (!s || !s->mod_api || index >= MOD_LIMIT || !s->mod_api->info(index, out)) return 0;
    out->name[31] = 0;
    if (!out->name[0] || self_name(out->name)) return 0;
    if (out->sub_count > SUB_LIMIT) out->sub_count = SUB_LIMIT;
    return 1;
}

static unsigned mod_total(const struct astra_state *s)
{
    if (!s || !s->mod_api) return 0;
    unsigned n = s->mod_api->count();
    return n < MOD_LIMIT ? n : MOD_LIMIT;
}

static unsigned visible_mods(const struct astra_state *s, unsigned row, unsigned *index)
{
    unsigned n = mod_total(s), visible = 0;
    for (unsigned i = 0; i < n; ++i) {
        struct astra_mod_info info;
        if (!mod_info(s, i, &info)) continue;
        if (visible == row && index) *index = i;
        ++visible;
    }
    return visible;
}

static unsigned filtered_mods(const struct astra_state *s, int look_mode, unsigned row, unsigned *index)
{
    unsigned n = mod_total(s), matched = 0;
    for (unsigned i = 0; i < n; ++i) {
        struct astra_mod_info info;
        if (!mod_info(s, i, &info)) continue;
        int ok = look_mode ? is_look_mod_name(info.name) : is_video_mod_name(info.name);
        if (!ok) continue;
        if (matched == row && index) *index = i;
        ++matched;
    }
    return matched;
}

int astra_registry_bind(struct astra_state *s, const struct astra_mod_provider *api)
{
    if (!s) return 0;
    if (!api) { s->mod_api = 0; s->mod_detail = 0; return 1; }
    if (api->magic != ASTRA_PROVIDER_MAGIC || api->version != 1u ||
        api->size != sizeof(*api) || !api->count || !api->info || !api->sub_info ||
        !api->toggle || !api->set_sub || !api->action) return 0;
    s->mod_api = api; s->mod_detail = 0; return 1;
}

unsigned astra_registry_count(const struct astra_state *s, unsigned tab)
{
    switch (tab) {
    case ASTRA_VIDEO:
        return VIDEO_NATIVE_COUNT + (s && s->mod_api ? filtered_mods(s, 0, MOD_LIMIT, 0) : 0u);
    case ASTRA_CAMERA:
        return CAMERA_NATIVE_COUNT;
    case ASTRA_LOOK:
        return LOOK_NATIVE_COUNT + (s && s->mod_api ? filtered_mods(s, 1, MOD_LIMIT, 0) : 0u);
    case ASTRA_MODS:
        if (s && s->mod_detail) {
            struct astra_mod_info info;
            if (!mod_info(s, s->mod_index, &info)) return 0;
            return 1u + info.sub_count + ((info.flags & ASTRA_MOD_ACTION) ? 1u : 0u);
        }
        return s && s->mod_api ? visible_mods(s, MOD_LIMIT, 0) : 1u;
    case ASTRA_SETTINGS:
        return SETTINGS_TOTAL_COUNT;
    default:
        return 0;
    }
}

static void populate_sony_item(const struct astra_state *s, uint8_t slot, struct astra_item *out)
{
    out->backend = ASTRA_SONY_PARAM;
    out->key = (uint32_t)slot;
    int32_t v = 0;
    int gray = 0;
    if (slot != SONY_NONE && astra_sony_get(s, slot, &v, &gray)) {
        format_sony_val(slot, v, out->value);
        if (gray) out->key |= 0x1000u;
    } else {
        copy_text(out->value, "--");
    }
}

static int activate_mod(struct astra_state *s, unsigned index);

static unsigned picker_kind(const char *name)
{
    if (ci_contains(name,"film") && ci_contains(name,"3d")) return 2u;
    if (ci_contains(name,"recipe") && ci_contains(name,"lab")) return 1u;
    return 0u;
}
static volatile struct astra_mbox *registry_mbox(const struct astra_state *s)
{
    if (!s || !s->ge) return 0;
    return astra_mbox_find(pr_hub_find((uint8_t *)(uintptr_t)s->ge));
}
static void copy_mbox_name(char out[32], const volatile char *name)
{
    unsigned n=0;
    while (n<31u && name[n]) { out[n]=name[n]; ++n; }
    out[n]=0;
}

/* Fallback POC pack metadata used while FilmSims3D/RecipeLab is OFF (before AST1
 * publishes dynamic pack_info_fn). Fixed inline arrays -> zero R_ARM_ABS32 relocs. */
struct astra_fallback_pack {
    char     name[20];
    char     desc[36];
    uint8_t  count;
    uint8_t  flags;
};
static const struct astra_fallback_pack fs3d_fallback_packs[8] = {
    { "Fuji Film",      "Chrome, Eterna, Velvia",    11u, 0u },
    { "Cinema & ARRI",  "Vision, Eastman, Bleach",   10u, 0u },
    { "Sony Creative",  "ST, VV, FL, IN, SH, BW",    12u, 0u },
    { "Ricoh GR",       "Positive, Negative, Mono",   7u, 0u },
    { "Leica & Hassy",  "Leica M8, Hassy HNCS",       4u, 0u },
    { "Lumix & Pentax", "G9 CineD2, Pentax PX",      12u, 0u },
    { "SD Card LUTs",   "Custom LUTs on SD:/LUTS",    0u, ASTRA_PACK_FLAG_SD },
    { "All Looks",      "All installed 3D LUTs",     56u, ASTRA_PACK_FLAG_ALL },
};
static const struct astra_fallback_pack rl_fallback_packs[8] = {
    { "Fuji Film",      "Provia, Chrome, Pro 400H",  21u, 0u },
    { "Kodak Film",     "Portra, Gold 200, Tri-X",   14u, 0u },
    { "Cinema & GR",    "Cinestill 800T, GR Pos",    12u, 0u },
    { "Leica & Sony",   "Leica Classic, Sony FL",    12u, 0u },
    { "Ilford B&W",     "HP5, FP4, Delta, Pan F",     5u, 0u },
    { "Classic Color",  "Canon, Nikon, Agfa, Pola",  12u, 0u },
    { "SD Presets",     "Custom on SD:/PRESETS",      0u, ASTRA_PACK_FLAG_SD },
    { "All Recipes",    "All installed recipes",     76u, ASTRA_PACK_FLAG_ALL },
};

static void copy_cap(char *dst, const char *src, unsigned cap)
{
    unsigned i = 0u;
    if (src) while (i + 1u < cap && src[i]) { dst[i] = src[i]; ++i; }
    if (cap) dst[i] = 0;
}

static int pack_mod_is_on(const struct astra_state *s, unsigned kind)
{
    volatile struct astra_mbox *m = registry_mbox(s);
    if (m) {
        if (kind == 2u && m->fs3d_on) return 1;
        if (kind == 1u && m->rl_on) return 1;
    }
    struct astra_mod_info info;
    if (s && s->mod_api && mod_info(s, s->mod_index, &info) && (info.flags & ASTRA_MOD_ENABLED))
        return 1;
    return 0;
}

unsigned astra_pack_count(const struct astra_state *s, unsigned kind)
{
    if (kind != 1u && kind != 2u) return 0u;
    volatile struct astra_mbox *m = registry_mbox(s);
    if (m) {
        if (kind == 2u && m->fs3d_on && m->fs3d_pack_count && (m->fs3d_pack_info_fn & 1u))
            return (unsigned)m->fs3d_pack_count;
        if (kind == 1u && m->rl_on && m->rl_pack_count && (m->rl_pack_info_fn & 1u))
            return (unsigned)m->rl_pack_count;
    }
    return 8u;
}

int astra_pack_item(const struct astra_state *s, unsigned kind, unsigned index,
                    char name[24], char desc[44], char badge[16],
                    int *is_active, int *is_empty)
{
    if (!s || (kind != 1u && kind != 2u)) return 0;
    if (name) name[0] = 0;
    if (desc) desc[0] = 0;
    if (badge) badge[0] = 0;
    if (is_active) *is_active = 0;
    if (is_empty) *is_empty = 0;

    unsigned n = astra_pack_count(s, kind);
    int on = pack_mod_is_on(s, kind);
    if (index == n && on) {
        if (name) copy_cap(name, "Turn Off", 24u);
        if (desc) copy_cap(desc, kind == 2u ? "Return to stock camera color" : "Disable Recipe Lab presets", 44u);
        if (badge) copy_cap(badge, "Off", 16u);
        return 1;
    }
    if (index >= n) return 0;

    volatile struct astra_mbox *m = registry_mbox(s);
    uint32_t fn = 0u;
    unsigned cur = 255u;
    if (m) {
        if (kind == 2u && m->fs3d_on && (m->fs3d_pack_info_fn & 1u)) {
            fn = m->fs3d_pack_info_fn; cur = m->fs3d_pack_idx;
        } else if (kind == 1u && m->rl_on && (m->rl_pack_info_fn & 1u)) {
            fn = m->rl_pack_info_fn; cur = m->rl_pack_idx;
        }
    }
    if (fn) {
        struct astra_pack_info pi;
        for (unsigned i = 0u; i < sizeof(pi); ++i) ((uint8_t *)&pi)[i] = 0u;
        if (!((int (*)(uint32_t, struct astra_pack_info *))(uintptr_t)fn)(index, &pi)) return 0;
        if (name) copy_cap(name, pi.name, 24u);
        if (desc) copy_cap(desc, pi.desc, 44u);
        int act = (index == cur);
        int emp = (pi.count == 0u);
        if (is_active) *is_active = act;
        if (is_empty) *is_empty = emp;
        if (badge) {
            if (act) copy_cap(badge, "Active", 16u);
            else if (emp) copy_cap(badge, "Empty", 16u);
            else fmt_u32(badge, pi.count);
        }
        return 1;
    }
    const struct astra_fallback_pack *fb = (kind == 2u) ? &fs3d_fallback_packs[index] : &rl_fallback_packs[index];
    if (name) copy_cap(name, fb->name, 24u);
    if (desc) copy_cap(desc, fb->desc, 44u);
    if (badge) {
        if (fb->flags & ASTRA_PACK_FLAG_SD) copy_cap(badge, "SD", 16u);
        else if (fb->flags & ASTRA_PACK_FLAG_ALL) copy_cap(badge, "All", 16u);
        else fmt_u32(badge, fb->count);
    }
    return 1;
}

int astra_pack_open_mod(struct astra_state *s, unsigned mod_index, unsigned tab, unsigned keep_group)
{
    struct astra_mod_info info;
    if (!s || !s->mod_api || !mod_info(s, mod_index, &info)) return 0;
    unsigned kind = picker_kind(info.name);
    if (!kind) return 0;

    s->mod_index = mod_index;
    if (!keep_group) s->group = 0u;
    s->mod_detail = 0u;
    s->popup_parent = keep_group ? 1u : 0u;
    s->popup_tab = tab;
    s->popup_row = kind;
    unsigned n = astra_pack_count(s, kind);
    int on = pack_mod_is_on(s, kind);
    s->popup_count = n + (on ? 1u : 0u);
    volatile struct astra_mbox *m = registry_mbox(s);
    unsigned cur = 0u;
    if (on && m) {
        unsigned p = (kind == 2u) ? m->fs3d_pack_idx : m->rl_pack_idx;
        if (p < n) cur = p;
    }
    s->popup_current = on ? cur : 255u;
    s->popup_sel = cur;
    s->popup_first = cur >= ASTRA_PACK_ROWS ? cur - ASTRA_PACK_ROWS + 1u : 0u;
    s->popup = ASTRA_POP_PACK;
    s->flash = 0u;
    s->anim_active = 0u;
    return 1;
}

int astra_pack_open_menu(struct astra_state *s, unsigned tab, unsigned row)
{
    struct astra_item item;
    if (!s || !s->mod_api || (tab != ASTRA_LOOK && tab != ASTRA_MODS)) return 0;
    if (tab == ASTRA_MODS) {
        if (!astra_registry_mod_item(s, row, &item)) return 0;
    } else {
        if (!astra_registry_item(s, tab, row, &item)) return 0;
    }
    if (item.backend != ASTRA_MLV2_MOD) return 0;
    return astra_pack_open_mod(s, item.key >> 8, tab, 0u);
}

int astra_pack_select(struct astra_state *s, unsigned index)
{
    if (!s || !s->mod_api || s->popup != ASTRA_POP_PACK) return 0;
    unsigned kind = s->popup_row;
    if (kind != 1u && kind != 2u) return 0;
    unsigned n = astra_pack_count(s, kind);
    int on = pack_mod_is_on(s, kind);
    volatile struct astra_mbox *m = registry_mbox(s);

    if (index == n && on) {
        if (m) {
            if (kind == 2u) m->fs3d_want_pack = 0u;
            else m->rl_want_pack = 0u;
        }
        (void)activate_mod(s, s->mod_index);
        if (s->popup_parent && s->group) {
            s->popup = ASTRA_POP_GROUP;
            s->popup_tab = ASTRA_MODS;
            s->popup_parent = 0u;
            s->popup_sel = s->group_sel;
            s->popup_first = s->popup_sel >= ASTRA_POP_ROWS ? s->popup_sel - ASTRA_POP_ROWS + 1u : 0u;
        } else {
            s->popup = ASTRA_POP_NONE;
            s->group = 0u;
        }
        s->mod_detail = 0u;
        __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
        return 1;
    }
    if (index >= n) return 0;

    if (!on) {
        if (m) {
            if (kind == 2u) m->fs3d_want_pack = (uint8_t)(index + 1u);
            else m->rl_want_pack = (uint8_t)(index + 1u);
        }
        if (!activate_mod(s, s->mod_index)) {
            if (m) {
                if (kind == 2u) m->fs3d_want_pack = 0u;
                else m->rl_want_pack = 0u;
            }
            return 0;
        }
    } else if (m) {
        uint32_t sp = (kind == 2u) ? m->fs3d_set_pack_fn : m->rl_set_pack_fn;
        unsigned cur = (kind == 2u) ? m->fs3d_pack_idx : m->rl_pack_idx;
        if ((sp & 1u) && index != cur) {
            ((int (*)(uint32_t))(uintptr_t)sp)(index);
        }
    }

    uint32_t open_fn = m ? (kind == 2u ? m->fs3d_open_fn : m->rl_open_fn) : 0u;
    s->popup = ASTRA_POP_NONE;
    s->mod_detail = 0u;
    astra_menu_exit(s);
    if (open_fn && (open_fn & 1u)) {
        ((void (*)(void))(uintptr_t)open_fn)();
    }
    return 1;
}
int astra_registry_open_picker(struct astra_state *s,unsigned row)
{
    struct astra_item item;
    if (!s || !s->mod_api || !astra_registry_item(s,ASTRA_LOOK,row,&item) ||
        item.backend!=ASTRA_MLV2_MOD) return 0;
    unsigned kind=picker_kind(item.label);
    volatile struct astra_mbox *m=registry_mbox(s);
    if (!kind || !m) return 0;
    uint32_t fn=kind==1u?m->rl_open_fn:m->fs3d_open_fn;
    if (!fn) {
        struct astra_mod_info info;
        unsigned index=item.key>>8;
        if (!mod_info(s,index,&info)) return 1;
        if (info.flags & ASTRA_MOD_ACTION) s->mod_api->action(index);
        else s->mod_api->toggle(index);
        fn=kind==1u?m->rl_open_fn:m->fs3d_open_fn;
    }
    if (fn && (fn&1u)) {
        astra_menu_exit(s);
        ((void (*)(void))(uintptr_t)fn)();
    }
    return 1;
}

static int populate_mod_card(const struct astra_state *s, unsigned index, struct astra_item *out)
{
    struct astra_mod_info info;
    if (!mod_info(s, index, &info)) return 0;
    out->backend = ASTRA_MLV2_MOD;
    out->key = index << 8;
    copy_text(out->name, info.name);
    copy_text(out->value, (info.flags & ASTRA_MOD_ACTION) ? "Run" :
              (info.flags & ASTRA_MOD_ENABLED) ? "On" : "Off");
    unsigned kind=picker_kind(info.name);
    volatile struct astra_mbox *m=registry_mbox(s);
    if (kind) {
        if (m && kind==1u && m->rl_on) copy_mbox_name(out->value,m->rl_name);
        else if (m && kind==2u && m->fs3d_on) copy_mbox_name(out->value,m->fs3d_name);
        else copy_text(out->value,"Off");
    } else if ((info.flags & ASTRA_MOD_ENABLED) && m &&
               (ci_contains(info.name,"opengate") || ci_contains(info.name,"open gate"))) {
        if (m->og_live) copy_text(out->value, "On 3:2");
        else if (m->og_on) copy_text(out->value, "Play/Photo");
    }
    out->label = out->name;
    return 1;
}

unsigned astra_registry_mod_count(const struct astra_state *s)
{
    return s && s->mod_api ? visible_mods(s,MOD_LIMIT,0) : 1u;
}

int astra_registry_mod_item(const struct astra_state *s, unsigned row, struct astra_item *out)
{
    if (!s || !out) return 0;
    if (!s->mod_api) {
        if (row) return 0;
        out->label="Mods API Offline"; out->backend=ASTRA_UNAVAILABLE;
        out->key=0u; out->value[0]=0; return 1;
    }
    unsigned index=0u;
    if (row>=visible_mods(s,MOD_LIMIT,&index)) return 0;
    visible_mods(s,row,&index);
    return populate_mod_card(s,index,out);
}

static const char mod_cat_names[4][16] = {
    "Video & Codec", "Color & Look", "Focus & IBIS", "Photo & Tools"
};

static unsigned classify_mod_cat(const char *name)
{
    if (ci_contains(name, "false color")) return 0u;
    if (ci_contains(name, "steady") || ci_contains(name, "wobble") ||
        ci_contains(name, "gyro") || ci_contains(name, "eye") ||
        ci_contains(name, "face") || ci_contains(name, "focus"))
        return 2u;
    if (ci_contains(name, "open") || ci_contains(name, "6k") ||
        ci_contains(name, "sixk") || ci_contains(name, "xavc") ||
        ci_contains(name, "422") || ci_contains(name, "bitrate") ||
        ci_contains(name, "long") || ci_contains(name, "raw") ||
        ci_contains(name, "motion") || ci_contains(name, "cine"))
        return 0u;
    if (ci_contains(name, "film") || ci_contains(name, "sim") ||
        ci_contains(name, "recipe") || ci_contains(name, "arri") ||
        ci_contains(name, "lut") || ci_contains(name, "color"))
        return 1u;
    return 3u;
}

unsigned astra_mod_cat_items(const struct astra_state *s, unsigned cat)
{
    if (!s || !s->mod_api || cat >= 4u) return 0u;
    unsigned n = mod_total(s), matched = 0u;
    for (unsigned i = 0u; i < n; ++i) {
        struct astra_mod_info info;
        if (mod_info(s, i, &info) && classify_mod_cat(info.name) == cat) ++matched;
    }
    return matched;
}

int astra_mod_cat_item(const struct astra_state *s, unsigned cat, unsigned row, struct astra_item *out)
{
    if (!s || !s->mod_api || !out || cat >= 4u) return 0;
    unsigned n = mod_total(s), matched = 0u;
    for (unsigned i = 0u; i < n; ++i) {
        struct astra_mod_info info;
        if (!mod_info(s, i, &info) || classify_mod_cat(info.name) != cat) continue;
        if (matched == row) return populate_mod_card(s, i, out);
        ++matched;
    }
    return 0;
}

unsigned astra_mod_cat_count(const struct astra_state *s)
{
    if (!s || !s->mod_api) return 0u;
    unsigned cats = 0u;
    for (unsigned c = 0u; c < 4u; ++c) {
        if (astra_mod_cat_items(s, c) > 0u) ++cats;
    }
    return cats;
}

int astra_mod_cat_header(const struct astra_state *s, unsigned row, struct astra_item *out)
{
    if (!s || !s->mod_api || !out) return 0;
    unsigned vis = 0u;
    for (unsigned c = 0u; c < 4u; ++c) {
        unsigned total_c = 0u, on_c = 0u, n = mod_total(s);
        for (unsigned i = 0u; i < n; ++i) {
            struct astra_mod_info info;
            if (!mod_info(s, i, &info) || classify_mod_cat(info.name) != c) continue;
            ++total_c;
            if (info.flags & ASTRA_MOD_ENABLED) ++on_c;
        }
        if (!total_c) continue;
        if (vis == row) {
            out->label = mod_cat_names[c];
            out->backend = ASTRA_LOCAL;
            out->key = c;
            if (on_c) {
                fmt_u32(out->value, on_c);
                unsigned l = 0u; while (out->value[l] && l < 27u) ++l;
                out->value[l++] = ' '; out->value[l++] = 'o'; out->value[l++] = 'n'; out->value[l] = 0;
            } else {
                fmt_u32(out->value, total_c);
            }
            return 1;
        }
        ++vis;
    }
    return 0;
}

int astra_mod_sub_count(const struct astra_state *s, unsigned mod_index)
{
    struct astra_mod_info info;
    if (!mod_info(s, mod_index, &info)) return -1;
    return (int)info.sub_count + ((info.flags & ASTRA_MOD_ACTION) ? 1 : 0);
}

int astra_mod_sub_binary(const struct astra_state *s, unsigned mod_index, unsigned sub)
{
    if (!s || !s->mod_api) return 0;
    struct astra_sub_info info;
    if (!s->mod_api->sub_info(mod_index, sub, &info)) return 0;
    return info.count == 2u;
}

int astra_is_direct_toggle(const struct astra_state *s, unsigned tab, unsigned row)
{
    (void)s;
    if (tab == ASTRA_SETTINGS) {
        return row == 6u || row == 7u || row == 28u || row == 30u ||
               row == 33u || row == 34u || row == 38u || row == 41u;
    }
    if (tab == ASTRA_VIDEO) {
        return row == 3u || row == 4u || row == 7u || row == 8u;
    }
    if (tab == ASTRA_CAMERA) {
        return row == 9u || row == 10u || row == 11u || row == 15u;
    }
    return 0;
}

int astra_direct_toggle(struct astra_state *s, unsigned tab, unsigned row)
{
    if (!s || !astra_is_direct_toggle(s, tab, row)) return 0;
    struct astra_item item;
    if (!astra_registry_item(s, tab, row, &item)) return 0;
    if (item.backend == ASTRA_SONY_PARAM) {
        unsigned slot = item.key & 255u, sel = 0u;
        unsigned n = astra_sony_options(s, slot, s->option_value, s->option_locked, &sel);
        if (n != 2u || sel >= 2u) return 0;
        unsigned other = sel ^ 1u;
        if (s->option_locked[other]) return 0;
        if (!astra_sony_select(s, slot, s->option_value[other])) return 0;
        __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
        return 1;
    }
    if (item.backend == ASTRA_LOCAL && tab == ASTRA_SETTINGS) {
        switch (row) {
        case 6u:  s->waveform ^= 1u; break;
        case 7u:  s->red_frame ^= 1u; break;
        case 28u: s->pet_enabled = s->pet_enabled ? 0u : 1u; s->pet_dirty = 1u;
                  astra_pet_save(s, s->tick_ms, 1); break;
        case 33u: s->ev_meter ^= 1u; break;
        case 34u: s->opacity ^= (1u << 16); break;
        case 38u: s->opacity ^= (1u << 17); break;
        case 41u: s->opacity ^= (1u << 20); break;
        default: return 0;
        }
        astra_cfg_mark_dirty(s);
        __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
        return 1;
    }
    return 0;
}

int astra_registry_item(const struct astra_state *s, unsigned tab, unsigned row, struct astra_item *out)
{
    if (!out || row >= astra_registry_count(s, tab)) return 0;
    out->key = row; out->value[0] = 0; out->backend = ASTRA_SONY_PARAM;
    switch (tab) {
    case ASTRA_VIDEO:
        if (row < VIDEO_NATIVE_COUNT) {
            out->label = video_items[row];
            if (row == 12u) {
                out->backend = ASTRA_LOCAL;
                out->key = 0x200u; /* Shutter Angle local video control */
                copy_text(out->value, sh_angle_names[ASTRA_SHUTTER_ANGLE(s)]);
            } else {
                populate_sony_item(s, video_slots[row], out);
            }
            return 1;
        } else {
            unsigned index = 0;
            filtered_mods(s, 0, row - VIDEO_NATIVE_COUNT, &index);
            return populate_mod_card(s, index, out);
        }
    case ASTRA_CAMERA:
        out->label = camera_items[row];
        populate_sony_item(s, camera_slots[row], out);
        return 1;
    case ASTRA_LOOK:
        if (row < LOOK_NATIVE_COUNT) {
            out->label = look_items[row];
            populate_sony_item(s, look_slots[row], out);
            return 1;
        } else {
            unsigned index = 0;
            filtered_mods(s, 1, row - LOOK_NATIVE_COUNT, &index);
            return populate_mod_card(s, index, out);
        }
    case ASTRA_MODS: {
        unsigned index = 0;
        struct astra_mod_info info;
        if (!s || !s->mod_api) {
            out->label = "Mods API Offline";
            out->backend = ASTRA_UNAVAILABLE;
            return 1;
        }
        if (s->mod_detail) index = s->mod_index;
        else visible_mods(s, row, &index);
        if (!mod_info(s, index, &info)) return 0;
        out->backend = ASTRA_MLV2_MOD;
        out->key = index << 8;
        if (!s->mod_detail || row == 0u) {
            copy_text(out->name, s->mod_detail ? "Power" : info.name);
            volatile struct astra_mbox *m = registry_mbox(s);
            if ((info.flags & ASTRA_MOD_ENABLED) && m &&
                (ci_contains(info.name,"opengate") || ci_contains(info.name,"open gate")) &&
                (m->og_live || m->og_on)) {
                copy_text(out->value, m->og_live ? "On 3:2" : "Play/Photo");
            } else {
                copy_text(out->value, (info.flags & ASTRA_MOD_ACTION) ? "Action" :
                          (info.flags & ASTRA_MOD_ENABLED) ? "On" : "Off");
            }
        } else if (row <= info.sub_count) {
            struct astra_sub_info sub;
            if (!s->mod_api->sub_info(index, row - 1u, &sub) || !sub.count || sub.value >= sub.count) return 0;
            sub.label[31] = 0;
            copy_text(out->name, sub.label);
            if (!astra_core_sub_value_name(s, index, row - 1u, sub.value, out->value)) {
                out->value[0] = (char)('1' + (sub.value < 9u ? sub.value : 0u));
                out->value[1] = 0;
            }
            out->key |= row;
        } else {
            copy_text(out->name, "Run Action");
            copy_text(out->value, "Run");
            out->key |= 255u;
        }
        out->label = out->name;
        return 1;
    }
    case ASTRA_SETTINGS:
        out->label = settings_items[row];
        if (row < LOCAL_SETTINGS_COUNT) {
            out->backend = ASTRA_LOCAL;
            out->key = row;
        } else if (row < LOCAL_SETTINGS_COUNT + 12u) {
            unsigned bidx = row - LOCAL_SETTINGS_COUNT;
            uint32_t binding = bidx < 8u ? s->fn_slots[bidx] : s->custom_buttons[bidx - 8u];
            struct astra_item bound;
            out->backend = ASTRA_LOCAL;
            out->key = 0x100u + bidx;
            copy_text(out->value, astra_registry_binding(s, binding, &bound) ? bound.label : "Unassigned");
        } else if (row == 28u || row == 29u || row == 33u || row == 34u || row >= 35u) {
            out->backend = ASTRA_LOCAL;
            out->key = row;
        } else if (row >= 24u && row <= 27u) {
            populate_sony_item(s, (uint8_t)(ASTRA_SONY_PEAK_LVL + (row - 24u)), out);
        } else if (row >= 30u && row <= 32u) {
            populate_sony_item(s, (uint8_t)(ASTRA_SONY_TOUCH_OP + (row - 30u)), out);
        } else {
            out->backend = ASTRA_UNAVAILABLE;
            out->key = 0x100u + (row - LOCAL_SETTINGS_COUNT);
        }
        return 1;
    default:
        return 0;
    }
}

int astra_registry_binding(const struct astra_state *s, uint32_t binding, struct astra_item *out)
{
    if (!binding || !out) return 0;
    if (binding & ASTRA_QUICK_BIND) {
        unsigned q = binding & 0xffu;
        if (q < 1u || q > ASTRA_QUICK_COUNT) return 0;
        copy_text(out->name, quick_names[q - 1u]);
        out->label = out->name;
        out->backend = ASTRA_LOCAL;
        out->key = 0x300u + q;
        if (q == 5u) copy_text(out->value, sh_angle_names[ASTRA_SHUTTER_ANGLE(s)]);
        else if (q == 6u) copy_text(out->value, ana_names[ASTRA_ANAMORPHIC(s)]);
        else if (q == 7u) copy_text(out->value, clip_names[ASTRA_CLIP_ALERT(s)]);
        else {
            volatile struct astra_mbox *m = registry_mbox(s);
            if ((q == 1u || q == 2u) && m && m->fs3d_on && m->fs3d_name[0]) copy_mbox_name(out->value, m->fs3d_name);
            else if ((q == 3u || q == 4u) && m && m->rl_on && m->rl_name[0]) copy_mbox_name(out->value, m->rl_name);
            else copy_text(out->value, "Go");
        }
        return 1;
    }
    if (binding & MOD_BIND) {
        unsigned index = (binding & ~MOD_BIND) - 1u;
        struct astra_mod_info info;
        if (index >= mod_total(s) || !mod_info(s, index, &info)) return 0;
        copy_text(out->name, info.name);
        copy_text(out->value, (info.flags & ASTRA_MOD_ACTION) ? "Action" :
                  (info.flags & ASTRA_MOD_ENABLED) ? "On" : "Off");
        out->label = out->name; out->backend = ASTRA_MLV2_MOD; out->key = index << 8;
        return 1;
    }
    uint32_t code = binding - 1u;
    if ((code >> 8) != ASTRA_SETTINGS || (code & 255u) >= LOCAL_SETTINGS_COUNT) return 0;
    return astra_registry_item(s, ASTRA_SETTINGS, code & 255u, out);
}

static uint32_t settings_binding(unsigned row) { return 1u + (ASTRA_SETTINGS << 8) + row; }

void astra_registry_init(struct astra_state *s)
{
    s->grid = 0u;
    s->waveform = 1u;
    s->red_frame = 1u;
    s->ev_meter = 1u; /* Bit 0 = Stop meter ON; bits 8..9 = Center Marker */
    s->opacity = 2u;  /* High HUD opacity, Obsidian Blue theme (0), Emerald custom accent (0) */
    s->fn_slots[0] = settings_binding(2u); /* Grid Overlay */
    s->fn_slots[1] = settings_binding(3u); /* Aspect Guide */
    s->fn_slots[2] = settings_binding(4u); /* Safe Area */
    s->fn_slots[3] = settings_binding(5u); /* Center Marker */
    s->fn_slots[4] = settings_binding(6u); /* Histogram */
    s->fn_slots[5] = settings_binding(7u); /* Rec Tally */
    s->fn_slots[6] = settings_binding(0u); /* Theme */
    s->fn_slots[7] = 0u;
    for (unsigned i = 0; i < 4u; ++i) s->custom_buttons[i] = 0u;
    s->mod_api = 0; s->mod_detail = 0; s->mod_index = 0;
}

const char *astra_registry_value(const struct astra_state *s, const struct astra_item *item)
{
    if (!s || !item) return "--";
    if (item->backend == ASTRA_MLV2_MOD || item->backend == ASTRA_SONY_PARAM)
        return item->value[0] ? item->value : "--";
    if (item->key == 28u && item->backend == ASTRA_LOCAL) return s->pet_enabled ? "On" : "Off";
    if (item->key == 29u && item->backend == ASTRA_LOCAL) return "View";
    if (item->key == 33u && item->backend == ASTRA_LOCAL) return ASTRA_STOP_METER_ON(s) ? "On" : "Off";
    if (item->key == 34u && item->backend == ASTRA_LOCAL) return ASTRA_USB_CUSTOM_ON(s) ? "Astra" : "Stock";
    if (item->key == 35u && item->backend == ASTRA_LOCAL) return matte_names[ASTRA_MATTE_OPACITY(s)];
    if (item->key == 36u && item->backend == ASTRA_LOCAL) return ana_names[ASTRA_ANAMORPHIC(s)];
    if (item->key == 37u && item->backend == ASTRA_LOCAL) return clip_names[ASTRA_CLIP_ALERT(s)];
    if (item->key == 38u && item->backend == ASTRA_LOCAL) return ASTRA_SAFE_GUARD_ON(s) ? "On" : "Off";
    if (item->key == 39u && item->backend == ASTRA_LOCAL) return profile_names[ASTRA_ACTIVE_PROFILE(s)];
    if (item->key == 40u && item->backend == ASTRA_LOCAL) return profile_names[ASTRA_ACTIVE_PROFILE(s)];
    if (item->key == 41u && item->backend == ASTRA_LOCAL) return ASTRA_FN_ASTRA_ON(s) ? "Astra" : "Stock";
    if (item->key == 0x200u && item->backend == ASTRA_LOCAL) return sh_angle_names[ASTRA_SHUTTER_ANGLE(s)];
    if ((item->key & 0xff00u) == 0x300u && item->backend == ASTRA_LOCAL) return item->value[0] ? item->value : "Go";
    if (item->key == 0x10cu) return "Open";
    if (item->key == 0x10du) return "Info";
    if (item->backend != ASTRA_LOCAL) return "--";
    if (item->key < LOCAL_SETTINGS_COUNT) {
        switch (item->key) {
        case 0: return theme_names[ASTRA_THEME(s)];
        case 1: return custom_acc_names[ASTRA_CUSTOM_ACC(s)];
        case 2: return grid_names[ASTRA_GRID_MODE(s)];
        case 3: { unsigned v = ASTRA_ASPECT_GUIDE(s); return aspect_names[v < 8u ? v : 0u]; }
        case 4: { unsigned v = ASTRA_SAFE_AREA(s); return safe_names[v < 3u ? v : 0u]; }
        case 5: return center_names[ASTRA_CENTER_MARK(s)];
        case 6: return ASTRA_WAVE_ON(s) ? "On" : "Off";
        case 7: return ASTRA_TALLY_ON(s) ? "On" : "Off";
        case 8: { unsigned v = ASTRA_TALLY_STYLE(s); return tally_names[v < 3u ? v : 0u]; }
        default: return opacity_names[ASTRA_HUD_OPACITY(s)];
        }
    }
    return item->value;
}

static unsigned cycle_n(unsigned cur, unsigned count, int dir)
{
    if (!count) return 0u;
    if (dir < 0) return cur ? cur - 1u : count - 1u;
    return cur + 1u >= count ? 0u : cur + 1u;
}

/* ---------------- Safe-Mode / Mod Conflict Guard ---------------- */
static int is_mod_tag(const char *nm, unsigned kind)
{
    switch (kind) {
    case 0u: return ci_contains(nm, "opengate") || ci_contains(nm, "open gate");
    case 1u: return ci_contains(nm, "6k") || ci_contains(nm, "sixk");
    case 2u: return ci_contains(nm, "raw") && ci_contains(nm, "film");
    case 3u: return ci_contains(nm, "422") || ci_contains(nm, "xavc");
    case 4u: return ci_contains(nm, "film") && ci_contains(nm, "3d");
    case 5u: return ci_contains(nm, "arri");
    case 6u: return ci_contains(nm, "pre") && ci_contains(nm, "cap");
    case 7u: return ci_contains(nm, "bracket") || ci_contains(nm, "shot lab");
    default: return 0;
    }
}

static int any_enabled_tag(const struct astra_state *s, unsigned kind, unsigned skip_idx)
{
    unsigned n = mod_total(s);
    for (unsigned i = 0u; i < n; ++i) {
        if (i == skip_idx) continue;
        struct astra_mod_info info;
        if (!mod_info(s, i, &info) || !(info.flags & ASTRA_MOD_ENABLED)) continue;
        if (is_mod_tag(info.name, kind)) return 1;
    }
    return 0;
}

int astra_conflict_check(const struct astra_state *s, unsigned mod_index, char out[32])
{
    if (out) out[0] = 0;
    if (!s || !s->mod_api) return 0;
    struct astra_mod_info info;
    if (!mod_info(s, mod_index, &info)) return 0;
    const char *nm = info.name;
    /* OpenGate vs 6K / RawFilm */
    if (is_mod_tag(nm, 0u) && (any_enabled_tag(s, 1u, mod_index) || any_enabled_tag(s, 2u, mod_index))) {
        if (out) copy_text(out, "CONFLICT: OPENGATE / 6K / RAW");
        return 1;
    }
    if (is_mod_tag(nm, 1u) && (any_enabled_tag(s, 0u, mod_index) || any_enabled_tag(s, 2u, mod_index) || any_enabled_tag(s, 3u, mod_index))) {
        if (out) copy_text(out, "CONFLICT: 6K + OG/422/RAW");
        return 1;
    }
    if (is_mod_tag(nm, 3u) && any_enabled_tag(s, 1u, mod_index)) {
        if (out) copy_text(out, "CONFLICT: 422/SI + 6K");
        return 1;
    }
    if (is_mod_tag(nm, 2u)) {
        if (any_enabled_tag(s, 0u, mod_index) || any_enabled_tag(s, 1u, mod_index)) {
            if (out) copy_text(out, "CONFLICT: RAWFILM + OG/6K");
            return 1;
        }
        uint32_t fps = astra_sony_fps(s);
        if (fps >= 50u) {
            if (out) copy_text(out, "RAWFILM UNSAFE AT 50P+");
            return 1;
        }
    }
    /* Color pipeline mutual exclusion: FilmSims3D vs ArriCurves */
    if ((is_mod_tag(nm, 4u) && any_enabled_tag(s, 5u, mod_index)) ||
        (is_mod_tag(nm, 5u) && any_enabled_tag(s, 4u, mod_index))) {
        if (out) copy_text(out, "CONFLICT: FILMSIMS + ARRI");
        return 1;
    }
    /* Shutter control mutual exclusion: PreCapture vs BracketLab/ShotLab */
    if ((is_mod_tag(nm, 6u) && any_enabled_tag(s, 7u, mod_index)) ||
        (is_mod_tag(nm, 7u) && any_enabled_tag(s, 6u, mod_index))) {
        if (out) copy_text(out, "CONFLICT: PRECAP + BRACKET");
        return 1;
    }
    return 0;
}

int astra_active_warning(const struct astra_state *s, char out[36])
{
    if (!s || !out) return 0;
    out[0] = 0;
    if (astra_telemetry_conflict_toast(s, out)) return 1;
    if (!s->mod_api) return 0;
    unsigned n = mod_total(s);
    for (unsigned i = 0u; i < n; ++i) {
        struct astra_mod_info info;
        if (!mod_info(s, i, &info) || !(info.flags & ASTRA_MOD_ENABLED)) continue;
        char msg[32];
        if (astra_conflict_check(s, i, msg)) {
            copy_text(out, msg);
            return 1;
        }
    }
    return 0;
}

static int activate_mod(struct astra_state *s, unsigned index)
{
    struct astra_mod_info info;
    if (index < mod_total(s) && mod_info(s, index, &info)) {
        if (!(info.flags & ASTRA_MOD_ENABLED) && ASTRA_SAFE_GUARD_ON(s)) {
            char msg[32];
            if (astra_conflict_check(s, index, msg)) {
                astra_telemetry_note_conflict(s, msg);
                return 0;
            }
        }
        if (info.flags & ASTRA_MOD_ACTION) s->mod_api->action(index);
        else s->mod_api->toggle(index);
        return 1;
    }
    return 0;
}

static uint32_t next_binding(const struct astra_state *s, uint32_t current, int direction)
{
    uint32_t list[LOCAL_SETTINGS_COUNT + ASTRA_QUICK_COUNT + MOD_LIMIT];
    unsigned count = 0u, at = 0u;
    for (unsigned i = 0u; i < ASTRA_QUICK_COUNT; ++i) list[count++] = ASTRA_QUICK_BIND | (i + 1u);
    for (unsigned i = 0u; i < LOCAL_SETTINGS_COUNT; ++i) list[count++] = settings_binding(i);
    unsigned n = mod_total(s);
    for (unsigned i = 0u; i < n; ++i) {
        struct astra_mod_info info;
        if (mod_info(s, i, &info)) list[count++] = MOD_BIND | (i + 1u);
    }
    for (unsigned i = 0u; i < count; ++i) if (list[i] == current) { at = i + 1u; break; }
    if (direction < 0) return at ? (at == 1u ? 0u : list[at - 2u]) : list[count - 1u];
    return at == count ? 0u : list[at];
}

/* Popup values are captured when the card opens. Sony checks are repeated
 * when committing, since the camera can change mode while the popup is open. */
unsigned astra_registry_options(struct astra_state *s, unsigned tab, unsigned row, unsigned *selected)
{
    struct astra_item item;
    if (selected) *selected = 0u;
    if (!s || !astra_registry_item(s, tab, row, &item)) return 0u;
    unsigned n = 0u, cur = 0u;
    if (item.backend == ASTRA_SONY_PARAM)
        return astra_sony_options(s, item.key & 255u, s->option_value, s->option_locked, selected);
    if (item.backend == ASTRA_LOCAL && tab == ASTRA_VIDEO && row == 12u) {
        n = 5u; cur = ASTRA_SHUTTER_ANGLE(s);
    } else if (item.backend == ASTRA_MLV2_MOD && tab == ASTRA_MODS && s->mod_detail) {
        unsigned index = item.key >> 8, sub = item.key & 255u;
        if (!sub) {
            struct astra_mod_info info;
            if (!mod_info(s, index, &info) || (info.flags & ASTRA_MOD_ACTION)) return 0u;
            n = 2u; cur = !!(info.flags & ASTRA_MOD_ENABLED);
        } else if (sub != 255u) {
            struct astra_sub_info info;
            if (!s->mod_api->sub_info(index, sub - 1u, &info)) return 0u;
            n = info.count < 32u ? info.count : 32u; cur = info.value;
        }
    } else if (item.backend == ASTRA_LOCAL && tab == ASTRA_SETTINGS) {
        if (row >= 10u && row < 22u) {
            unsigned b = row - 10u;
            uint32_t current = b < 8u ? s->fn_slots[b] : s->custom_buttons[b - 8u];
            uint32_t v = 0u;
            do {
                s->option_value[n] = v; s->option_locked[n] = 0u;
                if (v == current) cur = n;
                ++n;
                if (n >= 32u) break;
                v = next_binding(s, v, 1);
            } while (v);
            if (selected) *selected = cur;
            return n;
        }
        switch (row) {
        case 0: n = ASTRA_THEME_COUNT; cur = ASTRA_THEME(s); break;
        case 1: n = 8u; cur = ASTRA_CUSTOM_ACC(s); break;
        case 2: n = 4u; cur = ASTRA_GRID_MODE(s); break;
        case 3: n = 8u; cur = ASTRA_ASPECT_GUIDE(s); break;
        case 4: n = 3u; cur = ASTRA_SAFE_AREA(s); break;
        case 5: n = 4u; cur = ASTRA_CENTER_MARK(s); break;
        case 6: n = 2u; cur = ASTRA_WAVE_ON(s); break;
        case 7: n = 2u; cur = ASTRA_TALLY_ON(s); break;
        case 8: n = 3u; cur = ASTRA_TALLY_STYLE(s); break;
        case 9: n = 4u; cur = ASTRA_HUD_OPACITY(s); break;
        case 28: n = 2u; cur = !!s->pet_enabled; break;
        case 33: n = 2u; cur = !!ASTRA_STOP_METER_ON(s); break;
        case 34: n = 2u; cur = !!ASTRA_USB_STOCK(s); break;
        case 35: n = 4u; cur = ASTRA_MATTE_OPACITY(s); break;
        case 36: n = 5u; cur = ASTRA_ANAMORPHIC(s); break;
        case 37: n = 3u; cur = ASTRA_CLIP_ALERT(s); break;
        case 38: n = 2u; cur = ASTRA_SAFE_GUARD_ON(s) ? 1u : 0u; break;
        case 39: case 40: n = 4u; cur = ASTRA_ACTIVE_PROFILE(s); break;
        case 41: n = 2u; cur = ASTRA_FN_ASTRA_ON(s); break;
        default: return 0u;
        }
    }
    for (unsigned i = 0; i < n; ++i) { s->option_value[i] = i; s->option_locked[i] = 0u; }
    if (selected) *selected = cur < n ? cur : 0u;
    return n;
}

int astra_registry_option_label(const struct astra_state *s, unsigned tab, unsigned row,
                                unsigned index, char out[32])
{
    if (!s || !out || index >= s->popup_count || index >= 32u) return 0;
    uint32_t v = s->option_value[index];
    struct astra_item item;
    if (!astra_registry_item(s, tab, row, &item)) return 0;
    if (item.backend == ASTRA_SONY_PARAM) { format_sony_val(item.key & 255u, (int32_t)v, out); return 1; }
    if (item.backend == ASTRA_LOCAL && tab == ASTRA_VIDEO && row == 12u) {
        if (v >= 5u) return 0;
        copy_text(out, sh_angle_names[v]);
        return 1;
    }
    if (item.backend == ASTRA_MLV2_MOD && tab == ASTRA_MODS && s->mod_detail) {
        unsigned sub = item.key & 255u;
        if (!sub) copy_text(out, v ? "On" : "Off");
        else if (!astra_core_sub_value_name(s, item.key >> 8, sub - 1u, v, out)) fmt_u32(out, v + 1u);
        return 1;
    }
    if (tab != ASTRA_SETTINGS) return 0;
    const char *name = 0;
    switch (row) {
    case 0: if (v < ASTRA_THEME_COUNT) name = theme_names[v]; break;
    case 1: if (v < 8u) name = custom_acc_names[v]; break;
    case 2: if (v < 4u) name = grid_names[v]; break;
    case 3: if (v < 8u) name = aspect_names[v]; break;
    case 4: if (v < 3u) name = safe_names[v]; break;
    case 5: if (v < 4u) name = center_names[v]; break;
    case 6: case 7: case 28: case 33: case 38: name = v ? "On" : "Off"; break;
    case 34: name = v ? "Stock" : "Astra"; break;
    case 41: name = v ? "Astra" : "Stock"; break;
    case 35: if (v < 4u) name = matte_names[v]; break;
    case 36: if (v < 5u) name = ana_names[v]; break;
    case 37: if (v < 3u) name = clip_names[v]; break;
    case 39: case 40: if (v < 4u) name = profile_names[v]; break;
    case 8: if (v < 3u) name = tally_names[v]; break;
    case 9: if (v < 4u) name = opacity_names[v]; break;
    default:
        if (row >= 10u && row < 22u) {
            struct astra_item bound;
            name = astra_registry_binding(s, v, &bound) ? bound.label : "Unassigned";
            copy_text(out, name); return 1;
        }
    }
    if (!name) return 0;
    copy_text(out, name); return 1;
}

int astra_registry_select(struct astra_state *s, unsigned tab, unsigned row, unsigned index)
{
    struct astra_item item;
    if (!s || index >= s->popup_count || index >= 32u || s->option_locked[index] ||
        !astra_registry_item(s, tab, row, &item)) return 0;
    uint32_t v = s->option_value[index];
    if (item.backend == ASTRA_SONY_PARAM) return astra_sony_select(s, item.key & 255u, v);
    if (item.backend == ASTRA_LOCAL && tab == ASTRA_VIDEO && row == 12u) {
        s->red_frame = (s->red_frame & ~(7u << 12)) | ((v & 7u) << 12);
        astra_shutter_sync_reset(s);
        astra_cfg_mark_dirty(s);
        return 1;
    }
    if (item.backend == ASTRA_MLV2_MOD && tab == ASTRA_MODS && s->mod_detail) {
        unsigned idx = item.key >> 8, sub = item.key & 255u;
        if (!sub) {
            struct astra_mod_info info;
            if (!mod_info(s, idx, &info)) return 0;
            if (!!(info.flags & ASTRA_MOD_ENABLED) != !!v) {
                if (v && ASTRA_SAFE_GUARD_ON(s)) {
                    char msg[32];
                    if (astra_conflict_check(s, idx, msg)) {
                        astra_telemetry_note_conflict(s, msg);
                        return 0;
                    }
                }
                return s->mod_api->toggle(idx);
            }
            return 1;
        }
        return sub != 255u && s->mod_api->set_sub(idx, sub - 1u, v);
    }
    if (tab != ASTRA_SETTINGS || item.backend != ASTRA_LOCAL) return 0;
    if (row >= 10u && row < 22u) {
        unsigned b = row - 10u;
        if (b < 8u) s->fn_slots[b] = v; else s->custom_buttons[b - 8u] = v;
        astra_cfg_mark_dirty(s);
        return 1;
    }
    switch (row) {
    case 0: s->opacity = (s->opacity & ~(7u << 8)) | (v << 8); break;
    case 1: s->opacity = (s->opacity & ~(7u << 12)) | (v << 12); break;
    case 2: s->grid = (s->grid & ~3u) | v; break;
    case 3: s->grid = (s->grid & ~(7u << 8)) | ((v & 7u) << 8); break;
    case 4: s->waveform = (s->waveform & ~(3u << 8)) | (v << 8); break;
    case 5: s->ev_meter = (s->ev_meter & ~(3u << 8)) | (v << 8); break;
    case 6: s->waveform = (s->waveform & ~1u) | v; break;
    case 7: s->red_frame = (s->red_frame & ~1u) | v; break;
    case 8: s->red_frame = (s->red_frame & ~(3u << 8)) | (v << 8); break;
    case 9: s->opacity = (s->opacity & ~3u) | v; break;
    case 28: s->pet_enabled = v; s->pet_dirty = 1u; break;
    case 33: s->ev_meter = (s->ev_meter & ~1u) | (v & 1u); break;
    case 34: s->opacity = (s->opacity & ~(1u << 16)) | ((v & 1u) << 16); break;
    case 35: s->grid = (s->grid & ~(3u << 12)) | ((v & 3u) << 12); break;
    case 36: s->grid = (s->grid & ~(7u << 16)) | ((v & 7u) << 16); break;
    case 37: s->waveform = (s->waveform & ~(3u << 12)) | ((v & 3u) << 12); break;
    case 38: s->opacity = (s->opacity & ~(1u << 17)) | (((v ? 0u : 1u) & 1u) << 17); break;
    case 39: return astra_cfg_save(s, v & 3u);
    case 40: return astra_cfg_load(s, v & 3u);
    case 41: s->opacity = (s->opacity & ~(1u << 20)) | ((v & 1u) << 20); break;
    default: return 0;
    }
    astra_cfg_mark_dirty(s);
    return 1;
}

void astra_registry_activate(struct astra_state *s, unsigned tab, unsigned row, int direction)
{
    struct astra_item item;
    if (!s || !astra_registry_item(s, tab, row, &item)) return;
    if (item.backend == ASTRA_SONY_PARAM) {
        unsigned slot = item.key & 0xffu;
        if (slot == SONY_NONE || !astra_sony_step(s, slot, direction)) return;
    } else if (item.backend == ASTRA_MLV2_MOD) {
        unsigned index = item.key >> 8, sub = item.key & 255u;
        if (tab != ASTRA_MODS) {
            /* Dynamic video/look mod cards toggle/run directly on Video & Look tabs. */
            activate_mod(s, index);
        } else if (!s->mod_detail) {
            s->mod_index = index; s->mod_detail = 1u; s->row = 0;
        } else if (sub == 255u) {
            s->mod_api->action(index);
        } else if (!sub) {
            activate_mod(s, index);
        } else {
            struct astra_sub_info info;
            if (s->mod_api->sub_info(index, sub - 1u, &info) && info.count && info.value < info.count) {
                unsigned val = cycle_n(info.value, info.count, direction);
                s->mod_api->set_sub(index, sub - 1u, val);
            }
        }
    } else if (tab == ASTRA_SETTINGS) {
        if (row < LOCAL_SETTINGS_COUNT) {
            switch (row) {
            case 0: {
                unsigned v = cycle_n(ASTRA_THEME(s), ASTRA_THEME_COUNT, direction);
                s->opacity = (s->opacity & ~(7u << 8)) | (v << 8);
                break;
            }
            case 1: {
                unsigned v = cycle_n(ASTRA_CUSTOM_ACC(s), 8u, direction);
                s->opacity = (s->opacity & ~(7u << 12)) | (v << 12);
                break;
            }
            case 2: {
                unsigned v = cycle_n(ASTRA_GRID_MODE(s), 4u, direction);
                s->grid = (s->grid & ~3u) | v;
                break;
            }
            case 3: {
                unsigned v = cycle_n(ASTRA_ASPECT_GUIDE(s), 8u, direction);
                s->grid = (s->grid & ~(7u << 8)) | (v << 8);
                break;
            }
            case 4: {
                unsigned v = cycle_n(ASTRA_SAFE_AREA(s), 3u, direction);
                s->waveform = (s->waveform & ~(3u << 8)) | (v << 8);
                break;
            }
            case 5: {
                unsigned v = cycle_n(ASTRA_CENTER_MARK(s), 4u, direction);
                s->ev_meter = (s->ev_meter & ~(3u << 8)) | (v << 8);
                break;
            }
            case 6: s->waveform ^= 1u; break;
            case 7: s->red_frame ^= 1u; break;
            case 8: {
                unsigned v = cycle_n(ASTRA_TALLY_STYLE(s), 3u, direction);
                s->red_frame = (s->red_frame & ~(3u << 8)) | (v << 8);
                break;
            }
            case 9: {
                unsigned v = cycle_n(ASTRA_HUD_OPACITY(s), 4u, direction);
                s->opacity = (s->opacity & ~3u) | v;
                break;
            }
            default: return;
            }
        } else if (row < LOCAL_SETTINGS_COUNT + 12u) {
            unsigned bidx = row - LOCAL_SETTINGS_COUNT;
            uint32_t *p = bidx < 8u ? &s->fn_slots[bidx] : &s->custom_buttons[bidx - 8u];
            uint32_t current = __atomic_load_n(p, __ATOMIC_ACQUIRE);
            __atomic_store_n(p, next_binding(s, current, direction), __ATOMIC_RELEASE);
        } else {
            return;
        }
    } else {
        return;
    }
    __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
}

void astra_registry_activate_binding(struct astra_state *s, uint32_t binding)
{
    if (!binding) return;
    if (binding & ASTRA_QUICK_BIND) {
        unsigned q = binding & 0xffu;
        volatile struct astra_mbox *m = registry_mbox(s);
        if (q == 1u && m && m->fs3d_set_fn && (m->fs3d_set_fn & 1u) && m->fs3d_count) {
            uint32_t nxt = (uint32_t)m->fs3d_idx + 1u;
            if (nxt >= (uint32_t)m->fs3d_count) nxt = 0u;
            ((void (*)(uint32_t))(uintptr_t)m->fs3d_set_fn)(nxt);
        } else if (q == 2u && m && m->fs3d_open_fn && (m->fs3d_open_fn & 1u)) {
            astra_menu_exit(s);
            ((void (*)(void))(uintptr_t)m->fs3d_open_fn)();
        } else if (q == 3u && m && m->rl_set_fn && (m->rl_set_fn & 1u) && m->rl_count) {
            uint32_t nxt = (uint32_t)m->rl_idx + 1u;
            if (nxt >= (uint32_t)m->rl_count) nxt = 0u;
            ((void (*)(uint32_t))(uintptr_t)m->rl_set_fn)(nxt);
        } else if (q == 4u && m && m->rl_open_fn && (m->rl_open_fn & 1u)) {
            astra_menu_exit(s);
            ((void (*)(void))(uintptr_t)m->rl_open_fn)();
        } else if (q == 5u) {
            unsigned v = cycle_n(ASTRA_SHUTTER_ANGLE(s), 5u, 1);
            s->red_frame = (s->red_frame & ~(7u << 12)) | (v << 12);
            astra_shutter_sync_reset(s);
            astra_cfg_mark_dirty(s);
        } else if (q == 6u) {
            unsigned v = cycle_n(ASTRA_ANAMORPHIC(s), 5u, 1);
            s->grid = (s->grid & ~(7u << 16)) | (v << 16);
            astra_cfg_mark_dirty(s);
        } else if (q == 7u) {
            unsigned v = cycle_n(ASTRA_CLIP_ALERT(s), 3u, 1);
            s->waveform = (s->waveform & ~(3u << 12)) | (v << 12);
            astra_cfg_mark_dirty(s);
        }
        __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
        return;
    }
    if (binding & MOD_BIND) { activate_mod(s, (binding & ~MOD_BIND) - 1u); return; }
    uint32_t code = binding - 1u;
    astra_registry_activate(s, code >> 8, code & 255u, 1);
}
