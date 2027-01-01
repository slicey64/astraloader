#!/usr/bin/env python3
"""Render offline 640x480 PNG previews of AstraUI Rev 4 screens and themes."""
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

HERE = Path(__file__).resolve().parent
OUT = HERE / 'build'

C_HARNESS = r'''
#include "astra_ui.h"
#include "astra_telemetry.h"
#include <stdio.h>
#include <string.h>

/* Realistic hardware-captured Sony A7 III values across all 41 slots. */
static const int32_t mock_sony[ASTRA_SONY_COUNT] = {
    /* Video (0..11): MFMT, MREC, MEXP, PROXY, AUDIO_REC, AUDIO, AUDIO_OUT, WIND, SLOWSHT, STEADY_M, AF_SPEED, AF_TRACK */
    5, 17, 2, 1, 0, 26, 0, 1, 0, 3, 1, 1,
    /* Photo (12..28): SQUAL, RAW_TYPE, ASPECT, FMODE, FAREA, FACE, SUBJECT, DRIVE, METER, SILENT, EFCS, STEADY_S, APSC, ISO, HI_ISO_NR, LONG_NR, AUTO_REV */
    0, 0, 0, 2, 0, 2, 0, 0, 6, 1, 0, 0, 0, 17, 0, 0, 2,
    /* Look (29..33): PP, CSTYLE, GAMMA, CSPACE, DRO */
    7, 0, 3, 0, 0,
    /* Setup Hardware (34..40): PEAK_LVL, PEAK_COL, ZEBRA, POWERSAVE, TOUCH_OP, REC_MEDIA, FINDER_LCD */
    1, 0, 0, 2, 0, 0, 0
};
int astra_sony_get(const struct astra_state *s, unsigned slot, int32_t *out, int *grayed)
{
    (void)s;
    if (slot >= ASTRA_SONY_COUNT) return 0;
    if (out) *out = mock_sony[slot];
    if (grayed) *grayed = (slot == ASTRA_SONY_DRO) ? 1 : 0;
    return 1;
}
uint32_t astra_sony_fps(const struct astra_state *s) { (void)s; return 24u; }

static uint32_t preview_pet_flags = 0u;
static uint32_t preview_usb_seed = 0u;
uint32_t astra_pet_live_flags(const struct astra_state *s) { (void)s; return preview_pet_flags; }
uint32_t astra_usb_seed(const struct astra_state *s) { (void)s; return preview_usb_seed; }

/* Mock provider demonstrating live Video/Look/Mods integration across all 4 categories. */
static uint32_t mock_mod_count(void) { return 7u; }
static int mock_mod_info(uint32_t i, struct astra_mod_info *out)
{
    static const char names[7][32] = {
        "AstraUI", "OpenGate 7M3", "Film Sims 3D", "Recipe Lab",
        "VideoEyeAF", "SteadyPlus", "NoTvNag"
    };
    static const uint32_t flags[7] = {
        0u, ASTRA_MOD_ENABLED, ASTRA_MOD_ENABLED, 0u,
        ASTRA_MOD_ENABLED, 0u, ASTRA_MOD_ENABLED
    };
    if (i >= 7u) return 0;
    memcpy(out->name, names[i], 32);
    out->flags = flags[i];
    out->sub_count = (i == 1u) ? 1u : 0u;
    return 1;
}
static int mock_mod_sub(uint32_t i, uint32_t j, struct astra_sub_info *out)
{
    (void)i; (void)j;
    memset(out, 0, sizeof(*out));
    memcpy(out->label, "Preset", 7);
    out->value = 0u; out->count = 3u;
    return 1;
}
static int mock_mod_one(uint32_t i) { (void)i; return 1; }
static int mock_mod_set(uint32_t i, uint32_t j, uint32_t v) { (void)i; (void)j; (void)v; return 1; }

static FILE *fp;
static unsigned count;

static void record_rect(void *canvas, const struct astra_color *c, const struct astra_rect *r)
{
    (void)canvas;
    ++count;
    fprintf(fp, "%d %d %d %d %u %u %u %u\n", r->x, r->y, r->w, r->h, c->r, c->g, c->b, c->a);
}

static void dump(const char *path, const struct astra_state *s)
{
    fp = fopen(path, "w");
    count = 0;
    unsigned res = astra_draw(s, (void *)1, record_rect);
    fclose(fp);
    printf("SCENE %s rects=%u ret=%u\n", path, count, res);
}

static void fill_wave(struct astra_state *s)
{
    static const uint8_t curve[48] = {
        8,14,24,42,74,118,168,210,196,154,110,82,68,72,88,104,
        116,102,86,94,118,146,178,202,188,150,124,106,96,112,134,158,
        142,114,88,68,54,46,38,32,26,22,18,14,12,10,8,6
    };
    for (unsigned i = 0; i < ASTRA_WAVE_BINS; ++i) s->wave[i] = curve[i];
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char path[512];
    struct astra_state s;
    memset(&s, 0, sizeof(s));
    s.active = 1;
    astra_registry_init(&s);
    static const struct astra_mod_provider api = {
        ASTRA_PROVIDER_MAGIC, 1u, sizeof(api),
        mock_mod_count, mock_mod_info, mock_mod_sub,
        mock_mod_one, mock_mod_set, mock_mod_one
    };
    astra_registry_bind(&s, &api);

    s.valid = 0x3ffu;
    s.opacity = 2u;
    s.grid = 1u;
    s.waveform = 1u;
    s.ev_meter = 1u;
    s.ev_tenths = -7;
    s.red_frame = 1u;
    s.iso = 800;
    s.shutter_num = 1;
    s.shutter_den = 50;
    s.aperture_tenths = 28;
    s.battery_pct = 84;
    s.sd_seconds = 1260;
    s.rec_seconds = 247;
    fill_wave(&s);

    /* 1. Live Photo (3:2 unobstructed, EV meter removed) */
    s.view = ASTRA_LIVE; s.mode = 0; s.recording = 0; s.shutter_den = 125;
    snprintf(path, sizeof(path), "%s/live_photo.txt", dir);
    dump(path, &s);

    /* 2. Live Video (16:9 letterbox, STBY, EV meter removed) */
    s.view = ASTRA_LIVE; s.mode = 1; s.recording = 0; s.shutter_den = 50;
    s.valid &= ~ASTRA_VALID_SD;
    snprintf(path, sizeof(path), "%s/live_video.txt", dir);
    dump(path, &s);

    /* Open Gate Top (0/54) and Open Gate Centred 3:2 (26/26) previews. */
    s.og_live=1u; s.og_top=1u;
    snprintf(path,sizeof(path),"%s/opengate_top.txt",dir); dump(path,&s);
    s.og_top=2u;
    snprintf(path,sizeof(path),"%s/opengate_centered.txt",dir); dump(path,&s);
    s.og_live=0u; s.og_top=0u;

    /* 3. Fn Drawer over Live Video */
    s.view = ASTRA_FN; s.mode = 1; s.recording = 0; s.fn_slot = 1;
    snprintf(path, sizeof(path), "%s/fn_drawer.txt", dir);
    dump(path, &s);

    /* Main Menu scenes use the same renderer and geometry as the module. */
    s.view=ASTRA_MENU; s.tab=ASTRA_LOOK; s.row=0;
    s.opacity=2u | (ASTRA_THEME_OBSIDIAN << 8);
    s.rail_focus=0u; s.rail_tab=ASTRA_LOOK;
    snprintf(path,sizeof(path),"%s/menu_look.txt",dir); dump(path,&s);

    s.tab=ASTRA_VIDEO; s.row=1;
    s.rail_focus=1u; s.rail_tab=ASTRA_LOOK;
    snprintf(path,sizeof(path),"%s/rail_popout.txt",dir); dump(path,&s);
    s.rail_focus=0u; s.tab=ASTRA_CAMERA; s.row=3u;
    s.popup=ASTRA_POP_OPTIONS; s.popup_tab=ASTRA_CAMERA; s.popup_row=3u;
    s.popup_count=5u; s.popup_sel=s.popup_current=2u;
    static const unsigned focus_values[5]={0,1,2,4,6};
    for (unsigned i=0; i<5u; ++i) s.option_value[i]=focus_values[i];
    snprintf(path,sizeof(path),"%s/category_popup.txt",dir); dump(path,&s);
    s.popup=0u; s.opacity=2u | (ASTRA_THEME_POLAR_WHITE << 8);
    snprintf(path,sizeof(path),"%s/polar_white.txt",dir); dump(path,&s);
    s.tab=ASTRA_VIDEO; s.row=0u;
    s.opacity=2u | (ASTRA_THEME_LIQUID_GLASS << 8);
    snprintf(path,sizeof(path),"%s/liquid_glass.txt",dir); dump(path,&s);
    s.tab=ASTRA_SETTINGS; s.row=4u; s.popup=ASTRA_POP_PET;
    s.pet_enabled=1u; s.pet_hunger=85u; s.pet_happiness=92u; s.pet_photos=42u;
    s.pet_age_mins=12u; s.popup_sel=2u;
    s.pet_style=0u | (0u << 4) | (1u << 8); /* Cat + Mint + Crown! */
    s.opacity=2u | (ASTRA_THEME_OBSIDIAN << 8);
    snprintf(path,sizeof(path),"%s/tamagotchi.txt",dir); dump(path,&s);

    s.tab=ASTRA_SETTINGS; s.row=3u; s.popup=ASTRA_POP_ABOUT;
    snprintf(path,sizeof(path),"%s/about.txt",dir); dump(path,&s);
    s.popup=0u;

    /* Custom USB Connected previews:
     * 1) Obsidian + OpenGate Cinema hat + eating files during active transfer + random spawn!
     * 2) Polar White + Midnight Nightcap + sleepy "zZ" on 15% low battery + random spawn! */
    s.usb=1u; s.view=ASTRA_LIVE; s.battery_pct=84; s.tick_ms=2600u;
    s.pet_style=0u | (0u << 4) | (0u << 8); /* Cat + Mint + Auto hat */
    s.opacity=2u | (ASTRA_THEME_OBSIDIAN << 8);
    preview_pet_flags = ASTRA_PET_OPENGATE | ASTRA_PET_XFER;
    preview_usb_seed = 0x12345678u;
    snprintf(path,sizeof(path),"%s/usb_obsidian.txt",dir); dump(path,&s);

    s.battery_pct=15; s.tick_ms=13800u;
    s.pet_style=1u | (2u << 4) | (0u << 8); /* Robo + Gold + Auto hat */
    s.opacity=2u | (ASTRA_THEME_POLAR_WHITE << 8);
    preview_pet_flags = ASTRA_PET_NIGHT | ASTRA_PET_SLEEPY;
    preview_usb_seed = 0x9abcdef0u;
    snprintf(path,sizeof(path),"%s/usb_polar_white.txt",dir); dump(path,&s);
    s.usb=0u;

    /* Film Sims 3D & Recipe Lab Pack Submenu previews */
    s.view=ASTRA_MENU; s.tab=ASTRA_LOOK; s.row=5u; s.rail_focus=0u; s.rail_tab=ASTRA_LOOK;
    s.opacity=2u | (ASTRA_THEME_OBSIDIAN << 8);
    s.popup=ASTRA_POP_PACK; s.popup_tab=ASTRA_LOOK; s.popup_row=2u; s.popup_count=8u;
    s.popup_sel=0u; s.popup_first=0u;
    snprintf(path,sizeof(path),"%s/pack_filmsims.txt",dir); dump(path,&s);

    s.popup_row=1u; s.popup_count=8u; s.popup_sel=1u; s.popup_first=0u;
    snprintf(path,sizeof(path),"%s/pack_recipelab.txt",dir); dump(path,&s);

    /* Grouped Photo & Grouped Mods previews */
    s.view=ASTRA_MENU; s.tab=ASTRA_CAMERA; s.row=1u; s.popup=0u; s.rail_focus=0u;
    s.opacity=2u | (ASTRA_THEME_OBSIDIAN << 8);
    snprintf(path,sizeof(path),"%s/photo_groups.txt",dir); dump(path,&s);

    s.tab=ASTRA_MODS; s.row=0u; s.popup=0u;
    snprintf(path,sizeof(path),"%s/mods_groups.txt",dir); dump(path,&s);

    /* Empty Mods tab + Card-almost-full sidebar cameo preview */
    s.view=ASTRA_MENU; s.tab=ASTRA_MODS; s.popup=0u; s.mod_api=0;
    s.battery_pct=84; s.pet_style=0u | (0u << 4) | (0u << 8);
    s.opacity=2u | (ASTRA_THEME_OBSIDIAN << 8);
    preview_pet_flags = ASTRA_PET_STUFFED | ASTRA_PET_HOT;
    snprintf(path,sizeof(path),"%s/empty_mods.txt",dir); dump(path,&s);
    preview_pet_flags = 0u;

    return 0;
}
'''


def write_png(path, width, height, rgb_bytes):
    def chunk(tag, data):
        return (struct.pack('>I', len(data)) + tag + data +
                struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff))

    raw = bytearray()
    stride = width * 3
    for y in range(height):
        raw.append(0)
        raw.extend(rgb_bytes[y * stride:(y + 1) * stride])
    ihdr = struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)
    png = (b'\x89PNG\r\n\x1a\n' +
           chunk(b'IHDR', ihdr) +
           chunk(b'IDAT', zlib.compress(bytes(raw), 6)) +
           chunk(b'IEND', b''))
    Path(path).write_bytes(png)


def make_sensor_bg(width, height, fy0, fy1):
    """Simulated A7 III sensor live view inside [fy0..fy1], black letterbox outside."""
    buf = bytearray(width * height * 3)
    fh = max(1, fy1 - fy0)
    for y in range(fy0, fy1):
        fy = (y - fy0) / fh
        for x in range(width):
            fx = x / width
            r = 34 + int(56 * (1.0 - fy) + 48 * fx * (1.0 - fy))
            g = 46 + int(52 * (1.0 - fy) + 30 * (1.0 - abs(fx - 0.52)))
            b = 68 + int(62 * (1.0 - fy) + 32 * (1.0 - fx))
            for bx, by, rad, cr, cg, cb in (
                (170, fy0 + int(fh * 0.62), 82, 148, 98, 62),
                (455, fy0 + int(fh * 0.40), 100, 74, 128, 176),
                (315, fy0 + int(fh * 0.52), 140, 58, 68, 84),
            ):
                dx, dy = x - bx, y - by
                d2 = dx * dx + dy * dy
                r2 = rad * rad
                if d2 < r2:
                    t = (1.0 - d2 / r2) ** 1.5
                    r = min(255, int(r + cr * t))
                    g = min(255, int(g + cg * t))
                    b = min(255, int(b + cb * t))
            idx = (y * width + x) * 3
            buf[idx] = r
            buf[idx + 1] = g
            buf[idx + 2] = b
    return buf


def render_scene(rect_file, png_path, bg):
    w, h = 640, 480
    buf = bytearray(bg) if bg is not None else bytearray(w * h * 3)
    for line in Path(rect_file).read_text().splitlines():
        rx, ry, rw, rh, cr, cg, cb, ca = map(int, line.split())
        if ca == 0:
            continue
        x0, y0 = max(0, rx), max(0, ry)
        x1, y1 = min(w, rx + rw), min(h, ry + rh)
        if ca == 255:
            row_fill = bytes((cr, cg, cb)) * (x1 - x0)
            for y in range(y0, y1):
                i = (y * w + x0) * 3
                buf[i:i + len(row_fill)] = row_fill
        else:
            inv = 255 - ca
            for y in range(y0, y1):
                base = (y * w + x0) * 3
                for x in range(x1 - x0):
                    i = base + x * 3
                    buf[i] = (cr * ca + buf[i] * inv) // 255
                    buf[i + 1] = (cg * ca + buf[i + 1] * inv) // 255
                    buf[i + 2] = (cb * ca + buf[i + 2] * inv) // 255
    write_png(png_path, w, h, buf)


def main():
    OUT.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='astra-preview-') as tmp:
        tmp_path = Path(tmp)
        src = tmp_path / 'dump.c'
        exe = tmp_path / 'dump'
        src.write_text(C_HARNESS)
        subprocess.run([
            os.environ.get('CC', 'clang'), '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
            f'-I{HERE}', str(src), str(HERE / 'astra_draw.c'), str(HERE / 'astra_registry.c'), str(HERE / 'astra_menu.c'),
            '-o', str(exe),
        ], check=True)
        subprocess.run([str(exe), str(tmp_path)], check=True)

        full_bg  = make_sensor_bg(640, 480, 0, 480)    # Full live backdrop for Liquid Glass
        photo_bg = make_sensor_bg(640, 480, 0, 426)    # 3:2 full-frame photo
        video_bg = make_sensor_bg(640, 480, 60, 420)   # 16:9 cinema letterbox
        scenes = [
            ('live_photo', photo_bg), ('live_video', video_bg), ('fn_drawer', video_bg),
            ('menu_look', None), ('rail_popout', None), ('category_popup', None),
            ('polar_white', None), ('liquid_glass', full_bg), ('tamagotchi', None),
            ('about', None), ('usb_obsidian', None), ('usb_polar_white', None),
            ('empty_mods', None), ('pack_filmsims', None), ('pack_recipelab', None),
            ('photo_groups', None), ('mods_groups', None),
        ]
        # Overlay the actual ARM pickers' emitted rectangles on the host Astra renderer.
        import importlib.util
        picker_path=HERE.parents[1]/'companion_v097/test_gpu_pickers_unicorn.py'
        spec=importlib.util.spec_from_file_location('gpu_pickers',picker_path)
        pickers=importlib.util.module_from_spec(spec); spec.loader.exec_module(pickers)
        for kind,index,base,name,bg in (
            ('film_sims_3d',16,'live_video','filmsims_picker',video_bg),
            ('recipe_lab',12,'live_photo','recipelab_picker',photo_bg)):
            overlay=tmp_path/(name+'.txt')
            pickers.Picker(kind,0).preview(index,overlay)
            combined=tmp_path/(name+'_combined.txt')
            combined.write_text((tmp_path/(base+'.txt')).read_text()+overlay.read_text())
            render_scene(combined,OUT/('preview_'+name+'.png'),bg)
            print('Wrote',OUT/('preview_'+name+'.png'))
        render_scene(tmp_path/'opengate_top.txt',OUT/'preview_opengate_top_hud.png',
                     make_sensor_bg(640,480,0,426))
        print('Wrote',OUT/'preview_opengate_top_hud.png')
        render_scene(tmp_path/'opengate_centered.txt',OUT/'preview_opengate_centered_hud.png',
                     make_sensor_bg(640,480,26,454))
        print('Wrote',OUT/'preview_opengate_centered_hud.png')

        for name, bg in scenes:
            out_png = OUT / f'preview_{name}.png'
            render_scene(tmp_path / f'{name}.txt', out_png, bg)
            print(f'Wrote {out_png}')


if __name__ == '__main__':
    main()
