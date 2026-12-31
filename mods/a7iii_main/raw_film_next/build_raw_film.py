#!/usr/bin/env python3
"""Build and pack RawFilm.mod (SMOD v2, settings page, RLC1) for the Sony A7 III (ILCE-7M3, firmware 4.04).

Run it with a Python that has ziglang and pyelftools. It needs two public source trees:
  BIONZ_ROOT  github.com/AlexAzarcoya97/bionz-x-research      (tools/research/pack_mod_v2.py)
  MLV2_ROOT   github.com/AlphaPrism-dev/prism-research         (tools/native_camera/mlv2: mod_v2.ld, reference layout)
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys

from elftools.elf.elffile import ELFFile

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE / "build"
BIONZ = pathlib.Path(os.environ["BIONZ_ROOT"])
MLV2 = pathlib.Path(os.environ["MLV2_ROOT"])
BAD_RELOCS = {2, 21, 22, 24, 25, 26, 27, 38}   # ABS32, GLOB_DAT, JUMP_SLOT, GOTOFF32, GOTPC, GOT32, PLT32, TARGET1
BSS = 512
N_RELOC = 32                                   # 27 libObj, 3 libInfraFsys, 2 viewUnified2
SETTINGS = [                                   # label:default index:options (enum CFG_* in raw_film.c)
    "Start:0:Red button|Test in standby",
    "Picture:0:Whole|2 to 1|2.4 to 1",
    "RAW format:0:Half size|Normal|Half size plain",
    "Cards:0:Both|Slot 1|Slot 2",
    "Frames:0:Every one|Every 2nd",
    "Test length:1:2 s|5 s|10 s|20 s|60 s",
]
CORE = {"PREPARE": 0x039345d8, "LOOK1": 0x0393ca30, "LOOK2": 0x0393cb40, "DONE": 0x03adfe20}    # av-cam: 32 bytes each
FW_LIB = pathlib.Path(os.environ["FW_LIB"])    # folder with libObj.so of firmware 4.04; libInfraFsys.so lies in ../lib2
STUBS = [0x1058fc, 0x10325c, 0x103f58, 0x101df8, 0x106244, 0x105068, 0x100ac8, 0x104c88,
         0x1057ac, 0x100248, 0x100f8c]          # as in rf_api from A_OPEN on
FSYS = [0x24e40, 0x24dfc, 0x16a70]             # as in rf_fs_api


def run(cmd, cwd=None):
    r = subprocess.run([str(c) for c in cmd], cwd=cwd, capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"{' '.join(map(str, cmd))}\n{r.stdout}{r.stderr}")
    return r.stdout


def check_relocs(obj):
    with obj.open("rb") as f:
        for sec in ELFFile(f).iter_sections():
            if sec["sh_type"] == "SHT_REL":
                for rel in sec.iter_relocations():
                    if rel["r_info_type"] in BAD_RELOCS:
                        sys.exit(f"{obj.name}: relocation type {rel['r_info_type']} is not position independent")


def stock_bytes():
    """The first bytes of every library function the mod calls, from the firmware's own files."""
    obj, fs = (FW_LIB / "libObj.so").read_bytes(), (FW_LIB.parent / "lib2/libInfraFsys.so").read_bytes()
    row = lambda b: "{ " + ", ".join(f"0x{x:02x}" for x in b) + " }"
    text = "/* made by build_raw_film.py */\n" + f"static const uint8_t FP_STUB[{len(STUBS)}][12] = {{\n"
    text += "".join(f"    {row(obj[a:a + 12])},\n" for a in STUBS) + "};\n"
    text += f"static const uint8_t FP_FS[{len(FSYS)}][16] = {{\n" + "".join(f"    {row(fs[a:a + 16])},\n" for a in FSYS) + "};\n"
    core = (FW_LIB.parent / "av-cam.bin").read_bytes()
    text += "".join(f"static const uint8_t FP_{n}[32] = {row(core[a - 0x035C6000:a - 0x035C6000 + 32])};\n" for n, a in CORE.items())
    (HERE / "raw_film_stubs.h").write_text(text)


def main():
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir()
    stock_bytes()
    cc = [sys.executable, "-m", "ziglang", "cc", "-target", "thumb-linux-gnueabi", "-mthumb", "-mcpu=cortex_a5-neon-vfp4-vfp3-vfp2-d32",
          "-mfloat-abi=soft", "-mfpu=none", "-Os", "-ffreestanding", "-fno-builtin", "-nostdlib",
          "-fno-stack-protector", "-fomit-frame-pointer", "-fno-jump-tables", "-Wall", "-Wextra", "-Werror", "-fpie", "-fvisibility=hidden"]
    objs = []
    for src in ("raw_film.c", "raw_film_trampoline.S", "../cinema_common/cinema_aeabi.S"):
        obj = OUT / (pathlib.Path(src).name.replace(".", "_") + ".o")
        run(cc + ["-c", HERE / src, "-o", obj])
        check_relocs(obj)
        objs.append(obj)
    elf, mod = OUT / "raw_film.elf", OUT / "RawFilm.mod"
    run([sys.executable, "-m", "ziglang", "ld.lld", "--build-id=none", "-T", MLV2 / "mod_v2.ld", *objs, "-o", elf])
    pack = [sys.executable, "-m", "tools.research.pack_mod_v2", "--elf", elf, "--name", "RAW Film",
            "--on", "rf_life", "--off", "rf_life_off", "--bss", BSS, "--submenu-bss-off", 0,
            "--reloc-layout", MLV2 / "reference_layout_ilce7m3.txt", "--out", mod]
    for s in SETTINGS:
        pack += ["--submenu-item", s]
    meta = json.loads(run(pack, cwd=BIONZ))
    n = len(meta["reloc_words"])
    if n != N_RELOC:
        sys.exit(f"{n} relocated words, expected {N_RELOC}: {meta['reloc_words']}")
    print(f"{mod} {mod.stat().st_size} bytes, {n} relocated words")
    return meta


if __name__ == "__main__":
    main()
