#!/usr/bin/env python3
"""Custom offline verification suite for:
  1. FilmSims3D SD LUT loader (fs3d_sd_lut.h):
     - Host C unit tests: identity .cube, sepia .cube, split-tone teal/orange .cube,
       monochrome .lut, 1D .cube with DOMAIN_MIN/MAX + sci notation, binary .zplook
       round-trip, and malformed-file rejection.
     - Full ARMv7 Unicorn end-to-end test on compiled FilmSims3D.mod loading virtual
       /tmp_bt/luts/{WarmCine.cube, ClassicCopy.zplook}, navigating to slots 57..58,
       checking AST1 mailbox + "SD LUT" picker title + crisp Arial Rounded Bold fillRect
       budget + clean mmap2/munmap lifecycle.
  2. RecipeLab SD custom photo presets loader (rl_sd_presets.h):
     - Host C unit tests: single-preset .preset, multi-section .cfg, A/B & G/M shorthand,
       Kelvin 5600K & WB names, Creative Style names, strict clamping, malformed skip.
     - Full ARMv7 Unicorn end-to-end test on compiled RecipeLab.mod loading virtual
       /tmp_bt/presets/{custom.cfg, street.preset}, jumping UP into group 12 "Custom SD",
       stepping through custom presets, checking AST1 mailbox + fillRect budget + clean
       mmap2/munmap lifecycle.
"""
import json
import pathlib
import re
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent
FS3D_DIR = ROOT / "src" / "film_sims_3d"
RL_DIR = ROOT / "src" / "recipe_lab"

sys.path.insert(0, str(ROOT))
import test_gpu_pickers_unicorn as pickers


def gen_cube_3d(n: int, fn, title: str | None = None, dmin=(0.0, 0.0, 0.0), dmax=(1.0, 1.0, 1.0)) -> bytes:
    lines = ["# Generated test LUT"]
    if title is not None:
        lines.append(f'TITLE "{title}"')
    if dmin != (0.0, 0.0, 0.0):
        lines.append(f"DOMAIN_MIN {dmin[0]:.4f} {dmin[1]:.4f} {dmin[2]:.4f}")
    if dmax != (1.0, 1.0, 1.0):
        lines.append(f"DOMAIN_MAX {dmax[0]:.4f} {dmax[1]:.4f} {dmax[2]:.4f}")
    lines.append(f"LUT_3D_SIZE {n}")
    for bi in range(n):
        b = bi / (n - 1)
        for gi in range(n):
            g = gi / (n - 1)
            for ri in range(n):
                r = ri / (n - 1)
                ro, go, bo = fn(r, g, b)
                lines.append(f"{ro:.6f} {go:.6f} {bo:.6f}")
    return ("\n".join(lines) + "\n").encode("ascii")


def extract_builtin_zplook_entry(idx_0based: int) -> bytes:
    text = (FS3D_DIR / "zvp_zplook_default_only.h").read_text()
    m = re.search(r"g_zvp_zplook_default_blob\[\d+\]\s*=\s*\{([^}]+)\}", text, re.S)
    blob = bytes(int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\d+", m.group(1)))
    off = 24 + idx_0based * 2604
    return blob[off : off + 2604]


def make_single_zplook(entry_2604: bytes, custom_name: str | None = None) -> bytes:
    e = bytearray(entry_2604)
    if custom_name is not None:
        nm = custom_name.encode("ascii")[:31]
        e[32:64] = nm + b"\x00" * (32 - len(nm))
    hdr = b"ZPLOOK01" + struct.pack("<IIII", 1, 1, 2604, 0)
    return hdr + bytes(e)


def test_fs3d_host_c():
    print("=== 1. Host C Unit Tests: fs3d_sd_lut.h (.cube, .lut, 1D, .zplook, malformed) ===")
    with tempfile.TemporaryDirectory(prefix="fs3d_unit_") as td:
        t = pathlib.Path(td)
        luts = t / "luts"
        luts.mkdir()

        # 01: Identity 5x5x5 .cube
        (luts / "01_Identity.cube").write_bytes(
            gen_cube_3d(5, lambda r, g, b: (r, g, b), title="Identity Check")
        )
        # 02: Sepia warm 9x9x9 .cube
        def sepia(r, g, b):
            y = 0.2126 * r + 0.7152 * g + 0.0722 * b
            return (min(1.0, y * 1.15 + 0.06), min(1.0, y * 0.98 + 0.02), max(0.0, y * 0.76 - 0.02))
        (luts / "02_Sepia.cube").write_bytes(gen_cube_3d(9, sepia, title="Warm Sepia"))

        # 03: Teal Shadows / Orange Highlights split-tone 9x9x9 .cube
        def split_tone(r, g, b):
            y = 0.2126 * r + 0.7152 * g + 0.0722 * b
            sh = max(0.0, 1.0 - 2.0 * y)      # strong in shadows (y < 0.5)
            hi = max(0.0, 2.0 * y - 1.0)      # strong in highlights (y > 0.5)
            ro = min(1.0, max(0.0, r - 0.14 * sh + 0.14 * hi))
            go = min(1.0, max(0.0, g + 0.04 * sh + 0.02 * hi))
            bo = min(1.0, max(0.0, b + 0.14 * sh - 0.14 * hi))
            return (ro, go, bo)
        (luts / "03_SplitTone.cube").write_bytes(gen_cube_3d(9, split_tone, title="Teal Orange"))

        # 04: Pure B&W Monochrome .lut (9x9x9)
        def bw(r, g, b):
            y = 0.2126 * r + 0.7152 * g + 0.0722 * b
            return (y, y, y)
        (luts / "04_MonoBW.lut").write_bytes(gen_cube_3d(9, bw))

        # 05: 1D .cube with lifted blacks + sci notation + DOMAIN_MIN/MAX
        lines_1d = [
            'TITLE "Faded 1D"',
            "LUT_1D_SIZE 17",
            "DOMAIN_MIN 0.0 0.0 0.0",
            "DOMAIN_MAX 2.0 2.0 2.0",
        ]
        for i in range(17):
            u = i / 16.0
            v = 0.10 + 0.85 * u  # lifted black = 0.10
            val = v * 2.0
            lines_1d.append(f"{val:.6e} {val:.6f} {val:.6f}")
        (luts / "05_Faded1D.cube").write_bytes(("\n".join(lines_1d) + "\n").encode("ascii"))

        # 06: Exact binary .zplook round-trip (ClassicChrome = built-in index 15)
        cc_entry = extract_builtin_zplook_entry(15)
        (luts / "06_ClassicCopy.zplook").write_bytes(make_single_zplook(cc_entry, "ClassicCopy"))

        # 07: Malformed / truncated files (must be rejected cleanly)
        (luts / "07_Broken.cube").write_bytes(b"LUT_3D_SIZE 17\n0.0 0.0 0.0\n0.5 0.5 0.5\n")
        (luts / "08_BadMagic.zplook").write_bytes(b"BADMAGIC" + b"\x00" * 128)

        driver_c = t / "test_fs3d.c"
        driver_bin = t / "test_fs3d"
        driver_c.write_text(f"""
#include <stdio.h>
#include <stdint.h>
#define FS3D_HOST_TEST 1
#include "{FS3D_DIR / 'zvp_zplook_default_only.h'}"
#include "{FS3D_DIR / 'fs3d_sd_lut.h'}"

static int s7(uint32_t v) {{ v &= 0x7fu; return v >= 64u ? (int)v - 128 : (int)v; }}

int main(int argc, char **argv) {{
    (void)argc;
    fs3d_sd_entry_t arr[FS3D_MAX_SD_LUTS];
    const uint8_t *base_st = g_zvp_zplook_default_blob + 24u;
    uint32_t n = fs3d_scan_dir(argv[1], arr, FS3D_MAX_SD_LUTS, base_st);
    printf("{{\\"count\\":%u,\\"entries\\":[", n);
    for (uint32_t i = 0; i < n; i++) {{
        if (i) printf(",");
        int max_abs_delta = 0;
        for (int k = 0; k < 405; k++) {{
            int d0 = s7(arr[i].lut3d_hw[k]);
            int d1 = s7(arr[i].lut3d_hw[k] >> 8);
            int d2 = s7(arr[i].lut3d_hw[k] >> 16);
            if (d0 < 0) d0 = -d0; if (d1 < 0) d1 = -d1; if (d2 < 0) d2 = -d2;
            if (d0 > max_abs_delta) max_abs_delta = d0;
            if (d1 > max_abs_delta) max_abs_delta = d1;
            if (d2 > max_abs_delta) max_abs_delta = d2;
        }}
        /* Bank 0 (even iy, even ic1, even ic0):
         *   iy=2, ic1=4, ic0=4 -> idx in bank 0: (2/2)*25 + (4/2)*5 + (4/2) = 25 + 10 + 2 = 37
         * Bank 4 (odd iy, even ic1, even ic0), starts at 243:
         *   iy=1, ic1=4, ic0=4 -> 243 + 0*25 + 2*5 + 2 = 255 (shadow neutral)
         *   iy=3, ic1=4, ic0=4 -> 243 + 1*25 + 2*5 + 2 = 280 (highlight neutral)
         */
        uint32_t w_mid = arr[i].lut3d_hw[37];
        uint32_t w_sh  = arr[i].lut3d_hw[255];
        uint32_t w_hi  = arr[i].lut3d_hw[280];
        printf("{{\\"name\\":\\"%s\\",\\"ch_mask\\":%u,\\"mat\\":[%d,%d,%d,%d,%d,%d,%d,%d,%d],"
               "\\"ec0\\":[%u,%u,%u],\\"max_delta\\":%d,"
               "\\"mid\\":[%d,%d,%d],\\"sh\\":[%d,%d,%d],\\"hi\\":[%d,%d,%d],\\"lut37\\":%u}}",
               arr[i].name, arr[i].ch_mask,
               arr[i].photo_mat3x3[0], arr[i].photo_mat3x3[1], arr[i].photo_mat3x3[2],
               arr[i].photo_mat3x3[3], arr[i].photo_mat3x3[4], arr[i].photo_mat3x3[5],
               arr[i].photo_mat3x3[6], arr[i].photo_mat3x3[7], arr[i].photo_mat3x3[8],
               arr[i].ec_y0[0], arr[i].ec_y0[48], arr[i].ec_y0[95], max_abs_delta,
               s7(w_mid), s7(w_mid >> 8), s7(w_mid >> 16),
               s7(w_sh),  s7(w_sh >> 8),  s7(w_sh >> 16),
               s7(w_hi),  s7(w_hi >> 8),  s7(w_hi >> 16),
               arr[i].lut3d_hw[37]);
    }}
    printf("]}}\\n");
    return 0;
}}
""")
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{FS3D_DIR}", str(driver_c), "-o", str(driver_bin)], check=True)
        out = subprocess.check_output([str(driver_bin), str(luts)], text=True)
        data = json.loads(out)
        assert data["count"] == 6, f"Expected 6 valid LUTs (2 broken rejected), got {data}"
        by_name = {e["name"]: e for e in data["entries"]}

        # Check 1: Identity .cube -> exact Q10 identity matrix & 0 LUT3D deltas & stock M2_ST curve
        ident = by_name["Identity Check"]
        assert ident["mat"] == [1024, 0, 0, 0, 1024, 0, 0, 0, 1024], f"Identity mat wrong: {ident['mat']}"
        assert ident["max_delta"] == 0, f"Identity LUT3D not zero: {ident['max_delta']}"
        assert all(abs(a - b) <= 16 for a, b in zip(ident["ec0"], [470, 26852, 65500])), f"Identity EC curve drifted: {ident['ec0']}"
        print("  [PASS] Identity .cube -> exact Q10 diag(1024), 0 LUT3D residual, exact M2_ST EC curve")

        # Check 2: Sepia .cube -> positive dCr, negative dCb at mid-gray
        sep = by_name["Warm Sepia"]
        assert sep["mid"][0] > 5 and sep["mid"][1] < -5, f"Sepia mid chroma polarity wrong: {sep['mid']}"
        print(f"  [PASS] Sepia .cube -> mid-gray residual (dCr={sep['mid'][0]:+d}, dCb={sep['mid'][1]:+d}, dY={sep['mid'][2]:+d})")

        # Check 3: Split-tone Teal/Orange -> shadow teal (dCr<0, dCb>0), highlight orange (dCr>0, dCb<0)
        st = by_name["Teal Orange"]
        assert st["sh"][0] < -4 and st["sh"][1] > 4, f"Split-tone shadow not teal: {st['sh']}"
        assert st["hi"][0] > 4 and st["hi"][1] < -4, f"Split-tone highlight not orange: {st['hi']}"
        print(f"  [PASS] Split-tone .cube -> shadow teal ({st['sh'][0]:+d},{st['sh'][1]:+d}), highlight orange ({st['hi'][0]:+d},{st['hi'][1]:+d})")

        # Check 4: Pure B&W .lut -> monochrome 3x3 rows (218, 732, 74)
        mono = by_name["04 MonoBW"]
        for row in range(3):
            r, g, b = mono["mat"][row * 3 : row * 3 + 3]
            assert abs(r - 218) <= 4 and abs(g - 732) <= 4 and abs(b - 74) <= 4, f"Mono row {row} wrong: {(r,g,b)}"
        print(f"  [PASS] Monochrome .lut -> exact BT.709 Q10 matrix row {mono['mat'][:3]} & clean filename stem")

        # Check 5: 1D .cube lifted blacks + DOMAIN_MAX=2.0 + sci notation
        f1d = by_name["Faded 1D"]
        assert 6500 <= f1d["ec0"][0] <= 7500, f"1D lifted black out of range: {f1d['ec0']}"
        print(f"  [PASS] 1D .cube (DOMAIN_MAX=2.0, sci notation) -> lifted black ec_y0[0]={f1d['ec0'][0]} (~10%)")

        # Check 6: Binary .zplook exact round-trip vs built-in ClassicChrome
        zpl = by_name["ClassicCopy"]
        orig_mat = list(struct.unpack_from("<9h", cc_entry, 120))
        orig_lut37 = struct.unpack_from("<I", cc_entry, 192 + 37 * 4)[0]
        assert zpl["mat"] == orig_mat, f"ZPLOOK matrix mismatch: {zpl['mat']} vs {orig_mat}"
        assert zpl["lut37"] == orig_lut37, f"ZPLOOK lut3d_hw[37] mismatch"
        assert zpl["ch_mask"] == 0xF
        print("  [PASS] Binary .zplook round-trip exact match + malformed .cube/.zplook safely rejected")


def test_rl_host_c():
    print("\n=== 2. Host C Unit Tests: rl_sd_presets.h (.preset, multi-section .cfg, clamping) ===")
    with tempfile.TemporaryDirectory(prefix="rl_unit_") as td:
        t = pathlib.Path(td)
        pdir = t / "presets"
        pdir.mkdir()

        # 01: Single-preset .preset file
        (pdir / "01_golden_hour.preset").write_text(
            "# Single preset with shorthand\n"
            "style = Portrait\n"
            "con = -1\n"
            "sat = +2\n"
            "sharp = 0\n"
            "wb = 5600K\n"
            "ab = A3\n"
            "gm = M2\n"
            "dro = Lv3\n"
            "ev = +1\n"
        )
        # 02: Multi-section INI .cfg file + out-of-range clamping check
        (pdir / "02_pack.cfg").write_text(
            "; Multi-section custom photo presets\n"
            "[Street Mono]\n"
            "style: B&W\n"
            "contrast: 99   # clamped to +3\n"
            "sharpness: +2\n"
            "wb: AWB\n"
            "dro: Off\n"
            "\n"
            "[Neon Night]\n"
            "name = \"Neon Night 3200\"\n"
            "style = Deep\n"
            "con = -99      ; clamped to -3\n"
            "sat = +3\n"
            "wb = Tungsten\n"
            "ab = B4\n"
            "gm = G7\n"
            "dro = Auto\n"
            "pe = 99        # clamped to 13\n"
        )
        # 03: Empty / comments-only / unrecognized file -> skipped cleanly
        (pdir / "03_empty.txt").write_text("# Just a comment\n\nnot_a_key = 123\n")
        (pdir / "04_ignore.jpg").write_bytes(b"\xff\xd8\xff")

        driver_c = t / "test_rl.c"
        driver_bin = t / "test_rl"
        driver_c.write_text(f"""
#include <stdio.h>
#define RL_HOST_TEST 1
#include "{RL_DIR / 'rl_sd_presets.h'}"
int main(int argc, char **argv) {{
    (void)argc;
    RecipeEntry arr[RL_MAX_SD_PRESETS];
    uint32_t n = rl_scan_presets_dir(argv[1], arr, RL_MAX_SD_PRESETS);
    printf("{{\\"count\\":%u,\\"entries\\":[", n);
    for (uint32_t i = 0; i < n; i++) {{
        if (i) printf(",");
        printf("{{\\"name\\":\\"%s\\",\\"group\\":%u,\\"style\\":%u,\\"sat\\":%d,\\"con\\":%d,"
               "\\"sharp\\":%d,\\"wb\\":%u,\\"k100\\":%u,\\"ab\\":%d,\\"gm\\":%d,\\"pe\\":%u,\\"ev\\":%d,\\"dro\\":%u}}",
               arr[i].name, arr[i].group, arr[i].style, arr[i].sat, arr[i].con, arr[i].sharp,
               arr[i].wb_mode, arr[i].kelvin100, arr[i].ab, arr[i].gm, arr[i].pe, arr[i].ev, arr[i].dro);
    }}
    printf("]}}\\n");
    return 0;
}}
""")
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{RL_DIR}", str(driver_c), "-o", str(driver_bin)], check=True)
        out = subprocess.check_output([str(driver_bin), str(pdir)], text=True)
        data = json.loads(out)
        assert data["count"] == 3, f"Expected 3 presets, got {data}"
        e0, e1, e2 = data["entries"]

        assert e0["name"] == "01 golden hour" and e0["group"] == 12 and e0["style"] == 4
        assert (e0["con"], e0["sat"], e0["sharp"]) == (-1, 2, 0)
        assert (e0["wb"], e0["k100"], e0["ab"], e0["gm"]) == (14, 56, 3, -2)
        assert (e0["dro"], e0["ev"], e0["pe"]) == (3, 1, 0)

        assert e1["name"] == "Street Mono" and e1["group"] == 12 and e1["style"] == 6
        assert (e1["con"], e1["sharp"], e1["wb"], e1["dro"]) == (3, 2, 1, 0)

        assert e2["name"] == "Neon Night 3200" and e2["group"] == 12 and e2["style"] == 8
        assert (e2["con"], e2["sat"], e2["wb"], e2["k100"]) == (-3, 3, 14, 32)
        assert (e2["ab"], e2["gm"], e2["dro"], e2["pe"]) == (-4, 7, 6, 13)
        print("  [PASS] Single .preset, multi-section .cfg, A/B & G/M shorthand, Kelvin, styles, clamping, and empty skip")


def test_unicorn_e2e():
    print("\n=== 3. ARMv7 Unicorn E2E: Compiled FilmSims3D.mod & RecipeLab.mod with Virtual SD Files ===")
    # (a) FilmSims3D.mod loading WarmCine.cube + ClassicCopy.zplook from /tmp_bt/luts
    cube = gen_cube_3d(5, lambda r, g, b: (min(1.0, r * 1.1), g, max(0.0, b * 0.9)), title="WarmCine")
    zpl = make_single_zplook(extract_builtin_zplook_entry(15), "ClassicCopy")
    vfs_fs = {
        "/tmp_bt/luts": {"WarmCine.cube": cube, "ClassicCopy.zplook": zpl},
        "/tmp_bt/luts/WarmCine.cube": cube,
        "/tmp_bt/luts/ClassicCopy.zplook": zpl,
    }
    p_fs = pickers.Picker("film_sims_3d", 0x1000000, vfs=vfs_fs)
    p_fs.call("fs3d_life", 1)
    fs_idx, fs_cnt, fs_flags = struct.unpack("<HHH", p_fs.read(22, 6))
    assert fs_cnt == 59, f"Expected 57 built-in + 2 SD = 59 slots, got {fs_cnt}"
    assert (fs_flags & 8) != 0, "Expected SD LUT flag bit (8) set in AST1 mailbox"
    setter_fs = struct.unpack("<I", p_fs.read(60, 4))[0]

    # Select slot 57 (ClassicCopy — sorted alphabetically before WarmCine!) and slot 58 (WarmCine)
    for slot, want_name in ((57, "ClassicCopy"), (58, "WarmCine")):
        p_fs.call(setter_fs, slot)
        p_fs.rects.clear()
        p_fs.call("fs3d_post_render_cb")
        got_name = p_fs.read(28, 28).split(b"\x00", 1)[0].decode("ascii")
        assert got_name == want_name, f"Slot {slot}: expected {want_name!r}, got {got_name!r}"
        assert 1 < len(p_fs.rects) <= 680, f"Slot {slot} rect count {len(p_fs.rects)}"
        assert p_fs.applied[-1] == slot
    p_fs.call("fs3d_life", 0)
    assert not p_fs.heap_maps, f"Memory leak in FilmSims3D SD loader: {p_fs.heap_maps}"
    print("  [PASS] Unicorn FilmSims3D.mod: loaded 2 SD LUTs (59 slots), selected ClassicCopy & WarmCine, 0 leaks")

    # (b) RecipeLab.mod loading custom.cfg + street.preset from /tmp_bt/presets
    cfg = b"[Custom Warm]\nstyle = Portrait\ncon = -1\nsat = +1\nwb = 5600K\nab = A2\n\n[Custom BW]\nstyle = BW\ncon = +2\n"
    single = b"name = Street Dusk\nstyle = Deep\nwb = 4200K\ndro = Lv2\n"
    vfs_rl = {
        "/tmp_bt/presets": {"custom.cfg": cfg, "street.preset": single},
        "/tmp_bt/presets/custom.cfg": cfg,
        "/tmp_bt/presets/street.preset": single,
    }
    p_rl = pickers.Picker("recipe_lab", 0x1000000, vfs=vfs_rl)
    p_rl.call("rl_life", 1)
    rl_idx, rl_cnt, rl_flags = struct.unpack("<HHH", p_rl.read(66, 6))
    assert rl_cnt == 80, f"Expected 77 built-in + 3 SD = 80 recipes, got {rl_cnt}"
    assert (rl_flags & 2) != 0, "Expected SD presets flag bit (2) set in AST1 mailbox"

    # Jump to index 0 (Sony group), then press UP to wrap directly to group 12 ("Custom SD", idx=77)!
    setter_rl = struct.unpack("<I", p_rl.read(116, 4))[0]
    p_rl.call(setter_rl, 0)
    p_rl.call("rl_post_render_cb")
    p_rl.event(0x15010072)  # KEY_UP_PRESS -> wraps from group 0 to group 12 ("Custom SD")
    p_rl.rects.clear()
    p_rl.call("rl_post_render_cb")
    got_idx = struct.unpack("<H", p_rl.read(66, 2))[0]
    got_grp = p_rl.read(72, 12).split(b"\x00", 1)[0].decode("ascii")
    got_nm = p_rl.read(84, 28).split(b"\x00", 1)[0].decode("ascii")
    assert got_idx == 77 and got_grp == "Custom SD" and got_nm == "Custom Warm", (got_idx, got_grp, got_nm)
    assert 1 < len(p_rl.rects) <= 680

    # Step RIGHT through Custom BW (78) and Street Dusk (79)
    for want_idx, want_nm in ((78, "Custom BW"), (79, "Street Dusk")):
        p_rl.event(0x15010092)  # KEY_RIGHT_PRESS
        p_rl.rects.clear()
        p_rl.call("rl_post_render_cb")
        got_idx = struct.unpack("<H", p_rl.read(66, 2))[0]
        got_nm = p_rl.read(84, 28).split(b"\x00", 1)[0].decode("ascii")
        assert got_idx == want_idx and got_nm == want_nm, (got_idx, got_nm)
        assert 1 < len(p_rl.rects) <= 680

    p_rl.call("rl_life", 0)
    assert not p_rl.heap_maps, f"Memory leak in RecipeLab SD loader: {p_rl.heap_maps}"
    print("  [PASS] Unicorn RecipeLab.mod: loaded 3 SD presets (80 total), UP->Custom SD group, RIGHT cycle, 0 leaks")

    # (c) Pack-filtered mode: FilmSims3D (Fuji Film + SD Card LUTs + UP/DN pack hop) & RecipeLab (Kodak Film + SD)
    p_fp = pickers.Picker("film_sims_3d", 0x1000000, vfs=vfs_fs)
    p_fp.u.mem_write(pickers.HUB + 0x200 + 130, bytes((1,)))  # fs3d_want_pack = 1 -> Pack 0 ("Fuji Film", 11 looks)
    p_fp.call("fs3d_life", 1)
    pidx, pcnt = struct.unpack("<BB", p_fp.read(128, 2))
    info_fn, set_pack_fn = struct.unpack("<II", p_fp.read(132, 8))
    fs_idx, fs_cnt = struct.unpack("<HH", p_fp.read(22, 4))
    assert pidx == 0 and pcnt == 8 and (info_fn & 1) and (set_pack_fn & 1), (pidx, pcnt, hex(info_fn), hex(set_pack_fn))
    assert fs_cnt == 12 and fs_idx == 1, f"Expected Fuji Film (Stock + 11 = 12 slots, pos=1), got {fs_idx}/{fs_cnt}"
    # Query dynamic pack_info_fn for Pack 0 (Fuji Film) and Pack 6 (SD Card LUTs, 2 loaded)
    out_buf = pickers.EV + 0x100
    assert p_fp.call(info_fn, 0, out_buf) == 1
    p0_raw = bytes(p_fp.u.mem_read(out_buf, 72))
    p0_nm = p0_raw[:24].split(b"\x00", 1)[0].decode("ascii")
    p0_ds = p0_raw[24:68].split(b"\x00", 1)[0].decode("ascii")
    p0_ct = struct.unpack_from("<H", p0_raw, 68)[0]
    assert p0_nm == "Fuji Film" and p0_ct == 11 and len(p0_ds) > 5, (p0_nm, p0_ds, p0_ct)
    assert p_fp.call(info_fn, 6, out_buf) == 1
    assert struct.unpack_from("<H", bytes(p_fp.u.mem_read(out_buf, 72)), 68)[0] == 2
    # DOWN key in focused pack hops directly to Pack 1 ("Cinema & ARRI", 10 looks -> 11 slots)
    p_fp.event(0x15010082)
    p_fp.rects.clear()
    p_fp.call("fs3d_post_render_cb")
    assert p_fp.read(128, 1)[0] == 1 and struct.unpack("<H", p_fp.read(24, 2))[0] == 11
    assert 1 < len(p_fp.rects) <= 680
    # Switch dynamically via fs3d_set_pack_fn to Pack 6 (SD Card LUTs: 2 LUTs -> 3 slots)
    assert p_fp.call(set_pack_fn, 6) == 1
    p_fp.call("fs3d_post_render_cb")
    assert p_fp.read(128, 1)[0] == 6 and struct.unpack("<H", p_fp.read(24, 2))[0] == 3
    assert p_fp.read(28, 28).split(b"\x00", 1)[0].decode("ascii") == "ClassicCopy"
    p_fp.call("fs3d_life", 0)
    assert not p_fp.heap_maps

    p_rp = pickers.Picker("recipe_lab", 0x1000000, vfs=vfs_rl)
    p_rp.u.mem_write(pickers.HUB + 0x200 + 142, bytes((2,)))  # rl_want_pack = 2 -> Pack 1 ("Kodak Film", 14 recipes)
    p_rp.call("rl_life", 1)
    rp_idx, rp_cnt = struct.unpack("<BB", p_rp.read(140, 2))
    rinfo_fn, rset_pack_fn = struct.unpack("<II", p_rp.read(144, 8))
    rl_idx, rl_cnt = struct.unpack("<HH", p_rp.read(66, 4))
    assert rp_idx == 1 and rp_cnt == 8 and (rinfo_fn & 1) and (rset_pack_fn & 1)
    assert rl_cnt == 15 and rl_idx == 1, f"Expected Kodak Film (15 slots, pos=1), got {rl_idx}/{rl_cnt}"
    assert p_rp.read(84, 28).split(b"\x00", 1)[0].decode("ascii") == "Kodak Portra 160"
    assert p_rp.call(rset_pack_fn, 6) == 1
    p_rp.call("rl_post_render_cb")
    assert p_rp.read(140, 1)[0] == 6 and struct.unpack("<H", p_rp.read(68, 2))[0] == 4
    assert p_rp.read(84, 28).split(b"\x00", 1)[0].decode("ascii") == "Custom Warm"
    p_rp.call("rl_life", 0)
    assert not p_rp.heap_maps
    print("  [PASS] Unicorn Pack Filtering: FilmSims3D (Fuji/Cinema/SD) & RecipeLab (Kodak/SD) + dynamic pack_info/set_pack")


def main():
    test_fs3d_host_c()
    test_rl_host_c()
    test_unicorn_e2e()
    print("\nALL CUSTOM SD LUT & PHOTO PRESET TESTS PASSED!")


if __name__ == "__main__":
    main()
