#!/usr/bin/env python3
"""End-to-end offline tests for AstraLoader v2:
  1. Exact astra_sd.h compiled on host (-DASTRA_HOST_TEST=1) tested against real FAT32 & exFAT
     disk images (both FAT-chained and contiguous no_fat_chain) containing ALL 12 real .mod files:
       - Dual-slot priority (Slot 1 /dev/mmcb1 preferred; automatic fallback to Slot 2 /dev/mmca1)
       - Loose /MODS/*.mod + /MODS/AUTO.CFG (and root AUTO.CFG) extraction
       - Legacy MLV2.TAR + MLV2.SHA (built-in pure-C SHA-256!) fallback & bad-SHA rejection
       - Kill switches (MODS.OFF, MLV2.OFF, disable_hook, disable.txt)
       - Non-SMOD / corrupt .mod filtering
       - Presence check for hot-eject watchdog
  2. install_astra_loader_v2.sh syntax, FW 4.04 busybox compliance, and full install --disable-wbi
     -> status -> uninstall WBI1 -> WBI_ -> WBI1 round-trip against FW 4.04 real nflasha5!
"""
import hashlib
import io
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
BUILD = HERE / "build"
MODS_TESTING = HERE.parents[2] / "mods-testing"
REAL_TAR = MODS_TESTING / "MLV2.TAR"
REAL_NFLASH5 = pathlib.Path("/Users/brennanprice/a7iii/fw_unpacked/firmware.tar_unpacked/0700_part_image/dev/nflasha5")

FW404_FORBIDDEN_PATTERNS = [
    (r"\bawk\b", "awk is NOT compiled into FW 4.04 busybox"),
    (r"\bhexdump\b", "hexdump is NOT compiled into FW 4.04 busybox"),
    (r"conv=notrunc", "dd conv=notrunc is NOT compiled into FW 4.04 busybox"),
]


# ---------------------------------------------------------------------------
# FAT32 & exFAT builders supporting both root files AND subdirectories (/MODS/)
# ---------------------------------------------------------------------------

def make_fat32_image(path: pathlib.Path, root_files: dict[str, bytes], *, subdirs: dict[str, dict[str, bytes]] | None = None, spc: int = 8):
    bps, rsvd, nfats, fatsz, total_sectors = 512, 32, 2, 64, 8192
    data_lba = rsvd + nfats * fatsz
    img = bytearray(total_sectors * bps)

    img[0:3] = b"\xeb\x58\x90"
    img[3:11] = b"MSDOS5.0"
    struct.pack_into("<H", img, 11, bps)
    img[13] = spc
    struct.pack_into("<H", img, 14, rsvd)
    img[16] = nfats
    img[21] = 0xF8
    struct.pack_into("<I", img, 32, total_sectors)
    struct.pack_into("<I", img, 36, fatsz)
    struct.pack_into("<I", img, 44, 2)
    struct.pack_into("<H", img, 510, 0xAA55)

    fat = [0] * (fatsz * bps // 4)
    fat[0] = 0x0FFFFFF8
    fat[1] = 0x0FFFFFFF
    fat[2] = 0x0FFFFFFF

    next_clu = [3]
    cluster_bytes = spc * bps

    def write_cluster(clu: int, data: bytes):
        lba = data_lba + (clu - 2) * spc
        img[lba * bps : lba * bps + len(data)] = data

    def alloc_file(content: bytes) -> int:
        if not content:
            return 0
        n_clus = (len(content) + cluster_bytes - 1) // cluster_bytes
        first = next_clu[0]
        for i in range(n_clus):
            clu = next_clu[0]
            next_clu[0] += 1
            write_cluster(clu, content[i * cluster_bytes : (i + 1) * cluster_bytes])
            fat[clu] = (clu + 1) if (i + 1 < n_clus) else 0x0FFFFFFF
        return first

    def lfn_checksum(short11: bytes) -> int:
        s = 0
        for b in short11:
            s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
        return s

    def append_dir_entry(buf: bytearray, name: str, first_clu: int, size: int, is_dir: bool):
        parts = name.split(".")
        is_83 = (
            len(parts) <= 2
            and len(parts[0]) <= 8
            and (len(parts) == 1 or len(parts[1]) <= 3)
            and all(c.isalnum() or c in "_-" for c in name.replace(".", ""))
            and name == name.upper()
        )
        if is_83:
            short11 = (parts[0].upper().ljust(8) + (parts[1].upper() if len(parts) == 2 else "").ljust(3)).encode("ascii")
        else:
            short11 = f"LFN{first_clu:04d}".ljust(11)[:11].encode("ascii")
            chk = lfn_checksum(short11)
            chars = [ord(c) for c in name] + [0]
            while len(chars) % 13 != 0:
                chars.append(0xFFFF)
            n_ent = len(chars) // 13
            offsets = (1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30)
            for seq in range(n_ent, 0, -1):
                ent = bytearray(32)
                ent[0] = seq | (0x40 if seq == n_ent else 0)
                ent[11] = 0x0F
                ent[13] = chk
                for i, ch in enumerate(chars[(seq - 1) * 13 : seq * 13]):
                    struct.pack_into("<H", ent, offsets[i], ch)
                buf.extend(ent)
        de = bytearray(32)
        de[0:11] = short11
        de[11] = 0x10 if is_dir else 0x20
        struct.pack_into("<H", de, 20, (first_clu >> 16) & 0xFFFF)
        struct.pack_into("<H", de, 26, first_clu & 0xFFFF)
        struct.pack_into("<I", de, 28, size)
        buf.extend(de)

    root_buf = bytearray()
    for dname, dfiles in (subdirs or {}).items():
        sub_buf = bytearray()
        for fname, content in dfiles.items():
            fclu = alloc_file(content)
            append_dir_entry(sub_buf, fname, fclu, len(content), False)
        sub_clu = alloc_file(bytes(sub_buf) if sub_buf else b"\x00" * 32)
        append_dir_entry(root_buf, dname, sub_clu, 0, True)

    for fname, content in root_files.items():
        fclu = alloc_file(content)
        append_dir_entry(root_buf, fname, fclu, len(content), False)

    assert len(root_buf) <= cluster_bytes
    write_cluster(2, bytes(root_buf))
    fat_bytes = struct.pack(f"<{len(fat)}I", *fat)
    for fidx in range(nfats):
        off = (rsvd + fidx * fatsz) * bps
        img[off : off + len(fat_bytes)] = fat_bytes
    path.write_bytes(img)


def make_exfat_image(path: pathlib.Path, root_files: dict[str, bytes], *, subdirs: dict[str, dict[str, bytes]] | None = None, no_fat_chain: bool = False):
    bps, spc_shift = 512, 3
    spc = 1 << spc_shift
    fat_off, fat_len, heap_off, clu_cnt = 32, 64, 128, 1024
    total_sectors = heap_off + clu_cnt * spc
    img = bytearray(total_sectors * bps)

    img[0:3] = b"\xeb\x76\x90"
    img[3:11] = b"EXFAT   "
    struct.pack_into("<Q", img, 72, total_sectors)
    struct.pack_into("<I", img, 80, fat_off)
    struct.pack_into("<I", img, 84, fat_len)
    struct.pack_into("<I", img, 88, heap_off)
    struct.pack_into("<I", img, 92, clu_cnt)
    struct.pack_into("<I", img, 96, 2)
    img[108] = 9
    img[109] = spc_shift
    img[110] = 1
    struct.pack_into("<H", img, 510, 0xAA55)

    fat = [0] * (fat_len * bps // 4)
    fat[0] = 0xFFFFFFF8
    fat[1] = 0xFFFFFFFF
    fat[2] = 0xFFFFFFFF
    next_clu = [3]
    cluster_bytes = spc * bps

    def write_cluster(clu: int, data: bytes):
        lba = heap_off + (clu - 2) * spc
        img[lba * bps : lba * bps + len(data)] = data

    def alloc_file(content: bytes, contiguous: bool) -> int:
        if not content:
            return 0
        n_clus = (len(content) + cluster_bytes - 1) // cluster_bytes
        if contiguous:
            first = next_clu[0]
            for i in range(n_clus):
                clu = next_clu[0]; next_clu[0] += 1
                write_cluster(clu, content[i * cluster_bytes : (i + 1) * cluster_bytes])
                fat[clu] = 0
            return first
        clus = []
        for _ in range(n_clus):
            clus.append(next_clu[0]); next_clu[0] += 2
        for i, clu in enumerate(clus):
            write_cluster(clu, content[i * cluster_bytes : (i + 1) * cluster_bytes])
            fat[clu] = clus[i + 1] if (i + 1 < n_clus) else 0xFFFFFFFF
        return clus[0]

    def append_exfat_entry(buf: bytearray, name: str, first_clu: int, size: int, is_dir: bool, contiguous: bool):
        n_name = (len(name) + 14) // 15
        e85 = bytearray(32)
        e85[0] = 0x85; e85[1] = 1 + n_name
        struct.pack_into("<H", e85, 4, 0x10 if is_dir else 0x20)
        buf.extend(e85)
        ec0 = bytearray(32)
        ec0[0] = 0xC0; ec0[1] = 0x03 if contiguous else 0x01; ec0[3] = len(name)
        struct.pack_into("<Q", ec0, 8, size)
        struct.pack_into("<I", ec0, 20, first_clu)
        struct.pack_into("<Q", ec0, 24, size)
        buf.extend(ec0)
        for i in range(n_name):
            ec1 = bytearray(32); ec1[0] = 0xC1
            for j, ch in enumerate(name[i * 15 : (i + 1) * 15]):
                struct.pack_into("<H", ec1, 2 + j * 2, ord(ch))
            buf.extend(ec1)

    root_buf = bytearray()
    for dname, dfiles in (subdirs or {}).items():
        sub_buf = bytearray()
        for fname, content in dfiles.items():
            fclu = alloc_file(content, no_fat_chain)
            append_exfat_entry(sub_buf, fname, fclu, len(content), False, no_fat_chain)
        sub_bytes = bytes(sub_buf) if sub_buf else b"\x00" * 32
        sub_clu = alloc_file(sub_bytes, no_fat_chain)
        append_exfat_entry(root_buf, dname, sub_clu, len(sub_bytes), True, no_fat_chain)

    for fname, content in root_files.items():
        fclu = alloc_file(content, no_fat_chain)
        append_exfat_entry(root_buf, fname, fclu, len(content), False, no_fat_chain)

    assert len(root_buf) <= cluster_bytes
    write_cluster(2, bytes(root_buf))
    fat_bytes = struct.pack(f"<{len(fat)}I", *fat)
    img[fat_off * bps : fat_off * bps + len(fat_bytes)] = fat_bytes
    path.write_bytes(img)


def test_dual_slot_sd(real_mods: dict[str, bytes], real_tar: bytes, tar_sha: str):
    print("=== 1. Host E2E: astra_sd.h dual-slot FAT32 + exFAT loose /MODS/ & legacy MLV2.TAR ===")
    driver_c = BUILD / "_test_sd.c"
    driver_bin = BUILD / "_test_sd"
    driver_c.write_text(f"""
#include <stdio.h>
#include <string.h>
#define ASTRA_HOST_TEST 1
#include "{HERE / 'astra_sd.h'}"
int main(int argc, char **argv) {{
    static struct asd_scratch sc;
    if (argc == 5 && strcmp(argv[1], "stage") == 0) {{
        struct asd_result res;
        int rc = asd_stage_dual_slot(argv[2], argv[3], argv[4], argc > 5 ? argv[5] : NULL, &sc, &res);
        printf("rc=%d slot=%d mode=%d mods=%u cfg=%d\\n", rc, res.slot_id, res.mode, res.mods_staged, res.has_auto_cfg);
        return rc;
    }}
    if (argc == 6 && strcmp(argv[1], "stage") == 0) {{
        struct asd_result res;
        int rc = asd_stage_dual_slot(argv[2], argv[3], argv[4], argv[5], &sc, &res);
        printf("rc=%d slot=%d mode=%d mods=%u cfg=%d\\n", rc, res.slot_id, res.mode, res.mods_staged, res.has_auto_cfg);
        return rc;
    }}
    if (argc == 8 && strcmp(argv[1], "stage_ext") == 0) {{
        struct asd_result res;
        int rc = asd_stage_dual_slot_ext(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7], &sc, &res);
        printf("rc=%d slot=%d mode=%d mods=%u luts=%u presets=%u cfg=%d\\n",
               rc, res.slot_id, res.mode, res.mods_staged, res.luts_staged, res.presets_staged, res.has_auto_cfg);
        return rc;
    }}
    if (argc == 4 && strcmp(argv[1], "present") == 0) {{
        int ok = asd_check_present(argv[2], 0, argv[3][0] - '0', &sc);
        printf("present=%d\\n", ok);
        return ok ? 0 : 1;
    }}
    return 99;
}}
""")
    subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", str(driver_c), "-o", str(driver_bin)], check=True)

    with tempfile.TemporaryDirectory(prefix="al2_sd_") as td:
        t = pathlib.Path(td)
        cfg_bytes = b"# Daily auto-enable\nAstraUI.mod\nNoTvNag.mod\nOpenGate7M3.mod\n"

        # (a) Slot 1 exFAT (contiguous no_fat_chain) with loose /MODS/ (all 12 real mods + AUTO.CFG + junk files)
        s1_exfat = t / "slot1_exfat.img"
        mods_dir_files = dict(real_mods)
        mods_dir_files["AUTO.CFG"] = cfg_bytes
        mods_dir_files["README.TXT"] = b"ignore me\n"
        mods_dir_files["Corrupt.mod"] = b"NOT_SMOD" * 20
        make_exfat_image(s1_exfat, {}, subdirs={"MODS": mods_dir_files}, no_fat_chain=True)

        out1 = t / "out1"
        out1.mkdir()
        cfg1 = t / "auto1.cfg"
        r = subprocess.run([str(driver_bin), "stage", str(s1_exfat), str(t / "missing_s2"), str(out1), str(cfg1)], capture_output=True, text=True)
        assert r.returncode == 0 and "slot=1 mode=1 mods=12 cfg=1" in r.stdout, f"Slot 1 exFAT failed: {r.returncode} {r.stdout}"
        assert cfg1.read_bytes() == cfg_bytes
        for nm, data in real_mods.items():
            assert (out1 / nm).read_bytes() == data, f"Byte mismatch for {nm}"
        assert not (out1 / "Corrupt.mod").exists() and not (out1 / "README.TXT").exists()
        print("  [PASS] Slot 1 exFAT (no_fat_chain) loose /MODS/: all 12 real mods + AUTO.CFG exact match")

        # (b) Slot 1 missing (ENXIO) -> automatic fallback to Slot 2 FAT32 loose /MODS/ + root AUTO.CFG!
        s2_fat32 = t / "slot2_fat32.img"
        make_fat32_image(s2_fat32, {"AUTO.CFG": cfg_bytes}, subdirs={"MODS": real_mods})
        out2 = t / "out2"
        out2.mkdir()
        cfg2 = t / "auto2.cfg"
        r = subprocess.run([str(driver_bin), "stage", str(t / "missing_s1"), str(s2_fat32), str(out2), str(cfg2)], capture_output=True, text=True)
        assert r.returncode == 0 and "slot=2 mode=1 mods=12 cfg=1" in r.stdout, f"Slot 2 FAT32 failed: {r.returncode} {r.stdout}"
        for nm, data in real_mods.items():
            assert (out2 / nm).read_bytes() == data
        print("  [PASS] Dual-slot fallback: Slot 1 absent -> Slot 2 FAT32 loose /MODS/ + root AUTO.CFG")

        # (c) Legacy MLV2.TAR + MLV2.SHA fallback (built-in pure-C SHA-256!) on exFAT fragmented chain
        s2_tar = t / "slot2_tar.img"
        make_exfat_image(s2_tar, {
            "MLV2.TAR": real_tar,
            "MLV2.SHA": f"{tar_sha.upper()}  MLV2.TAR\r\n".encode("ascii"),
        }, no_fat_chain=False)
        out3 = t / "out3"
        out3.mkdir()
        r = subprocess.run([str(driver_bin), "stage", str(t / "missing_s1"), str(s2_tar), str(out3), str(t / "auto3.cfg")], capture_output=True, text=True)
        assert r.returncode == 0 and "slot=2 mode=2 mods=12 cfg=0" in r.stdout, f"Legacy TAR failed: {r.returncode} {r.stdout}"
        for nm, data in real_mods.items():
            assert (out3 / nm).read_bytes() == data
        print("  [PASS] Legacy MLV2.TAR + MLV2.SHA fallback (pure-C SHA-256 verified, 12 real mods)")

        # (d) Bad MLV2.SHA rejected with rc=4
        s2_badsha = t / "slot2_badsha.img"
        make_fat32_image(s2_badsha, {"MLV2.TAR": real_tar, "MLV2.SHA": (b"0" * 64) + b"\n"})
        out4 = t / "out4"
        out4.mkdir()
        r = subprocess.run([str(driver_bin), "stage", str(t / "missing_s1"), str(s2_badsha), str(out4), str(t / "auto4.cfg")], capture_output=True, text=True)
        assert r.returncode == 4 and not list(out4.iterdir()), f"Expected rc=4 on bad SHA: {r.returncode} {r.stdout}"
        print("  [PASS] Corrupt/mismatched MLV2.SHA rejected (rc=4, 0 files written)")

        # (e) Kill switches (MODS.OFF, MLV2.OFF, disable_hook, disable.txt)
        for ks in ("MODS.OFF", "MLV2.OFF", "disable_hook", "disable.txt"):
            ks_img = t / f"ks_{ks}.img"
            make_fat32_image(ks_img, {ks: b""}, subdirs={"MODS": real_mods})
            r = subprocess.run([str(driver_bin), "stage", str(ks_img), str(t / "missing_s2"), str(t / "out_ks"), str(t / "cfg_ks")], capture_output=True, text=True)
            assert r.returncode == 2, f"Kill switch {ks} did not return rc=2: {r.returncode}"
            p = subprocess.run([str(driver_bin), "present", str(ks_img), "1"], capture_output=True, text=True)
            assert p.returncode == 1
        print("  [PASS] Kill switches (MODS.OFF, MLV2.OFF, disable_hook, disable.txt) block staging & presence")

        # (f) Presence checks on active card
        assert subprocess.run([str(driver_bin), "present", str(s1_exfat), "1"]).returncode == 0
        assert subprocess.run([str(driver_bin), "present", str(s2_tar), "2"]).returncode == 0
        assert subprocess.run([str(driver_bin), "present", str(t / "missing_s1"), "1"]).returncode == 1
        print("  [PASS] Hot-eject presence checks verified for loose /MODS/ and legacy MLV2.TAR")

        # (g) Extended dual-slot staging: SD:/LUTS/ (.cube, .lut, .zplook) + SD:/PRESETS/ (.preset, .cfg, .ini, .txt)
        cube_bytes = b"TITLE \"Warm Cine\"\nLUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n"
        lut_bytes = b"LUT_3D_SIZE 2\n0.0 0.0 0.0\n0.9 0.1 0.0\n0.0 0.9 0.1\n0.9 0.9 0.1\n0.0 0.1 0.9\n0.9 0.1 0.9\n0.1 0.9 0.9\n1.0 1.0 1.0\n"
        zpl_bytes = b"ZPLOOK01" + b"\x00" * 64
        preset_bytes = b"name = My Street\nstyle = Portrait\ncon = +1\nsat = -1\nwb = 5600K\nab = A2\ngm = G1\ndro = Lv3\n"
        cfg_p_bytes = b"[Custom Warm]\nstyle = Standard\nab = A3\n"

        ext_exfat = t / "ext_slot1_exfat.img"
        make_exfat_image(ext_exfat, {}, subdirs={
            "MODS": mods_dir_files,
            "LUTS": {
                "WarmCine.cube": cube_bytes,
                "CoolFade.lut": lut_bytes,
                "CustomLook.zplook": zpl_bytes,
                "ignore.jpg": b"not a lut",
            },
            "PRESETS": {
                "street.preset": preset_bytes,
                "pack.cfg": cfg_p_bytes,
                "ignore.bin": b"not a preset",
            },
        }, no_fat_chain=True)
        out_m = t / "ext_mods"; out_m.mkdir()
        out_l = t / "ext_luts"; out_l.mkdir()
        out_p = t / "ext_presets"; out_p.mkdir()
        r = subprocess.run([
            str(driver_bin), "stage_ext",
            str(ext_exfat), str(t / "missing_s2"),
            str(out_m), str(t / "ext_auto.cfg"), str(out_l), str(out_p),
        ], capture_output=True, text=True)
        assert r.returncode == 0 and "slot=1 mode=1 mods=12 luts=3 presets=2 cfg=1" in r.stdout, f"Ext exFAT failed: {r.returncode} {r.stdout}"
        assert (out_l / "WarmCine.cube").read_bytes() == cube_bytes
        assert (out_l / "CoolFade.lut").read_bytes() == lut_bytes
        assert (out_l / "CustomLook.zplook").read_bytes() == zpl_bytes
        assert not (out_l / "ignore.jpg").exists()
        assert (out_p / "street.preset").read_bytes() == preset_bytes
        assert (out_p / "pack.cfg").read_bytes() == cfg_p_bytes
        assert not (out_p / "ignore.bin").exists()

        # Also test FAT32 Slot 2 fallback with SD:/LUTS/ + SD:/PRESETS/
        ext_fat32 = t / "ext_slot2_fat32.img"
        make_fat32_image(ext_fat32, {}, subdirs={
            "MODS": real_mods,
            "LUTS": {"Daylight.cube": cube_bytes},
            "PRESETS": {"film.ini": cfg_p_bytes},
        })
        out_m2 = t / "ext2_mods"; out_m2.mkdir()
        out_l2 = t / "ext2_luts"; out_l2.mkdir()
        out_p2 = t / "ext2_presets"; out_p2.mkdir()
        r = subprocess.run([
            str(driver_bin), "stage_ext",
            str(t / "missing_s1"), str(ext_fat32),
            str(out_m2), str(t / "ext2_auto.cfg"), str(out_l2), str(out_p2),
        ], capture_output=True, text=True)
        assert r.returncode == 0 and "slot=2 mode=1 mods=12 luts=1 presets=1" in r.stdout, f"Ext FAT32 failed: {r.returncode} {r.stdout}"
        assert (out_l2 / "Daylight.cube").read_bytes() == cube_bytes
        assert (out_p2 / "film.ini").read_bytes() == cfg_p_bytes
        print("  [PASS] Extended dual-slot SD:/LUTS/ (.cube/.lut/.zplook) + SD:/PRESETS/ (.preset/.cfg/.ini) on exFAT & FAT32")

    driver_c.unlink(missing_ok=True)
    driver_bin.unlink(missing_ok=True)


def write_mock_busybox(path: pathlib.Path):
    path.write_text("""#!/bin/sh
cmd="$1"; shift
case "$cmd" in
    sha256sum)
        if [ "${1:-}" = "-c" ]; then
            while read -r want fname; do
                [ -z "$want" ] && continue
                got=$(shasum -a 256 "$fname" | cut -d' ' -f1)
                [ "$got" = "$want" ] || exit 1
            done < "$2"
            exit 0
        else
            exec shasum -a 256 "$@"
        fi
        ;;
    *) exec "$cmd" "$@" ;;
esac
""")
    path.chmod(0o755)


def test_installer():
    print("\n=== 2. Installer compliance & real nflasha5 WBI1 -> WBI_ -> WBI1 round-trip ===")
    inst = HERE / "install_astra_loader_v2.sh"
    r = subprocess.run(["sh", "-n", str(inst)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    code_only = "\n".join(l for l in inst.read_text().splitlines() if not l.lstrip().startswith("#"))
    for pat, reason in FW404_FORBIDDEN_PATTERNS:
        assert not re.search(pat, code_only), f"Installer violates FW 4.04 busybox rule: {reason}"

    assert REAL_NFLASH5.is_file(), f"Missing {REAL_NFLASH5}"
    with REAL_NFLASH5.open("rb") as f:
        real_wbi_4k = f.read(4096)
    assert real_wbi_4k[:4] == b"WBI1"

    with tempfile.TemporaryDirectory(prefix="al2_inst_") as td:
        t = pathlib.Path(td)
        bb = t / "busybox"
        write_mock_busybox(bb)
        setting = t / "setting"
        setting.mkdir()
        # Seed leftover sd_boot_v2 files to prove installer cleans them up cleanly
        (setting / "mlv2_sd_boot_hook.so").write_bytes(b"old")
        (setting / "mlv2_card_read.elf").write_bytes(b"old")
        (setting / "mlv2_sd_boot.sh").write_bytes(b"old")
        wbi = t / "nflasha5.bin"
        wbi.write_bytes(real_wbi_4k)

        env = os.environ.copy()
        env.update({
            "AL2_BB": str(bb),
            "AL2_SETTING_DIR": str(setting),
            "AL2_WBI_DEV": str(wbi),
            "AL2_WBI_ALLOW_REG": "1",
            "AL2_SKIP_PRELOAD_TEST": "1",
        })

        r = subprocess.run(["sh", str(inst), "install", str(BUILD), "--disable-wbi"], env=env, capture_output=True, text=True)
        assert r.returncode == 0, f"Install failed:\n{r.stdout}\n{r.stderr}"
        assert (setting / "env.txt").read_text() == f"LD_PRELOAD={setting}/astra_loader.so\n"
        assert (setting / "mode" / "dmode").stat().st_size == 0
        assert (setting / "astra_loader.so").read_bytes() == (BUILD / "astra_loader.so").read_bytes()
        assert (setting / "astra_core.bin").read_bytes() == (BUILD / "astra_core.bin").read_bytes()
        assert not (setting / "mlv2_sd_boot_hook.so").exists()
        patched = wbi.read_bytes()
        assert patched[:4] == b"WBI_" and patched[4:] == real_wbi_4k[4:]

        r = subprocess.run(["sh", str(inst), "status"], env=env, capture_output=True, text=True)
        assert r.returncode == 0 and "nflasha5: WBI_" in r.stdout

        r = subprocess.run(["sh", str(inst), "uninstall"], env=env, capture_output=True, text=True)
        assert r.returncode == 0, f"Uninstall failed:\n{r.stdout}\n{r.stderr}"
        assert wbi.read_bytes() == real_wbi_4k
        for gone in ("mode/dmode", "env.txt", "astra_loader.so", "astra_core.bin", "nflasha5_hdr.bak"):
            assert not (setting / gone).exists()
    print("  [PASS] install_astra_loader_v2.sh: sh -n, FW 4.04 busybox clean, exact WBI1->WBI_->WBI1")


def main():
    assert REAL_TAR.is_file(), f"Missing {REAL_TAR}"
    real_tar = REAL_TAR.read_bytes()
    tar_sha = hashlib.sha256(real_tar).hexdigest()
    real_mods = {}
    with tarfile.open(fileobj=io.BytesIO(real_tar), mode="r:*") as tf:
        for m in tf.getmembers():
            if m.name.endswith(".mod"):
                real_mods[m.name] = tf.extractfile(m).read()
    assert len(real_mods) == 12

    test_dual_slot_sd(real_mods, real_tar, tar_sha)
    test_installer()
    print("\nALL ASTRALOADER V2 END-TO-END OFFLINE TESTS PASSED!")


if __name__ == "__main__":
    main()
