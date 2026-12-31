#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Builds and packs one mod on lab_kit.h (SMOD v2, RLC1, no hooks) for the Sony A7 III (ILCE-7M3, firmware 4.04).

A mod's own build script calls build(). It needs a Python with ziglang and pyelftools and two public source trees:
  BIONZ_ROOT  github.com/AlexAzarcoya97/bionz-x-research      (tools/research/pack_mod_v2.py)
  MLV2_ROOT   github.com/AlphaPrism-dev/prism-research         (tools/native_camera/mlv2: mod_v2.ld, reference layout)

  lab_kit_build.py --prints    writes lab_kit_prints.h anew: needs FW_LIB = folder with libObj.so and viewUnified2.so from
                               firmware 4.04, and libInfraFsys.so there or in ../lib2 (only when lab_kit_table.h changes)
"""
import hashlib
import json
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys

from elftools.elf.elffile import ELFFile

HERE = pathlib.Path(__file__).resolve().parent
BAD_RELOCS = {2, 21, 22, 24, 25, 26, 27, 38, 96}   # ABS32, GLOB_DAT, JUMP_SLOT, GOTOFF32, GOTPC, GOT32, PLT32, TARGET1, GOT_PREL
LIBS = {"libObj.so": (0x062C0000, 0x07F00000), "viewUnified2.so": (0x1436C000, 0x15000000), "libInfraFsys.so": (0x04C50000, 0x04E00000)}
PARTS = ("BASE", "FILES", "CAMERA", "HISTO", "FOCUS")
KIT_BSS = int(re.search(r"#define KIT_BSS (\d+)u", (HERE / "lab_kit.h").read_text())[1])
CC = [sys.executable, "-m", "ziglang", "cc", "-target", "thumb-linux-gnueabi", "-mthumb", "-mcpu=cortex_a5-neon-vfp4-vfp3-vfp2-d32",
      "-mfloat-abi=soft", "-mfpu=none", "-Os", "-ffreestanding", "-fno-builtin", "-nostdlib",
      "-fno-stack-protector", "-fomit-frame-pointer", "-fno-jump-tables", "-Wall", "-Wextra", "-Werror", "-fpie", "-fvisibility=hidden"]


def run(cmd, cwd=None):
    r = subprocess.run([str(c) for c in cmd], cwd=cwd, capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"{' '.join(map(str, cmd))}\n{r.stdout}{r.stderr}")
    return r.stdout


def fnv(data):
    h = 0x811C9DC5
    for b in data:
        h = (h ^ b) * 0x01000193 & 0xFFFFFFFF
    return h


def table(*parts):
    """[(kind, name, address)] of lab_kit_table.h, in its order"""
    out, src = [], (HERE / "lab_kit_table.h").read_text()
    for part in parts or PARTS:
        block = re.search(rf"#define KIT_T_{part}\(F, D\) \\\n(.*?[^\\])\n(?!\s+[FD]\()", src, re.S)[1]
        out += [(k, n, int(a, 16)) for k, n, a in re.findall(r"\b([FD])\((\w+),\s*(0x[0-9a-f]+)\)", block)]
    assert len({n for _, n, _ in out}) == len(out)
    return out


def fw_bytes(at, n):
    name, (base, _) = next((k, v) for k, v in LIBS.items() if v[0] <= at < v[1])
    lib = pathlib.Path(os.environ["FW_LIB"])
    with next(p for p in (lib / name, lib.parent / "lib2" / name) if p.exists()).open("rb") as f:
        for seg in ELFFile(f).iter_segments():
            o = (at & ~1) - base - seg["p_vaddr"]
            if seg["p_type"] == "PT_LOAD" and 0 <= o < seg["p_filesz"] - n:
                return seg.data()[o:o + n]
    sys.exit(f"{at:#x} is in no segment of {name}")


def prints():
    out = ["/* SPDX-License-Identifier: GPL-3.0-only */",
           "/* Written by lab_kit_build.py --prints: FNV-1a of the first 16 bytes of each function in lab_kit_table.h (firmware 4.04). */"]
    seen = set()
    for kind, name, at in table():
        if kind == "F":
            raw = fw_bytes(at, 16)
            out.append(f"#define KIT_FP_{name} 0x{fnv(raw):08x}u   /* {raw.hex()} */")
            assert raw not in seen or name in ("PINT_CTOR", "PUINT_CTOR", "PBOOL_CTOR", "PCHAR_CTOR", "PINT_DTOR", "PUINT_DTOR", "PBOOL_DTOR", "PCHAR_DTOR"), name
            seen.add(raw)
    push = next(at for _, n, at in table() if n == "EV_PUSH")
    out.append(f"#define KIT_PUSH_TAIL 0x{fnv(fw_bytes(push, 16)[4:]):08x}u   /* its bytes 4..15 */")
    (HERE / "lab_kit_prints.h").write_text("\n".join(out) + "\n")
    print(f"lab_kit_prints.h: {len(out) - 3} functions")


def check_relocs(obj):
    with obj.open("rb") as f:
        for sec in ELFFile(f).iter_sections():
            if sec["sh_type"] == "SHT_REL" and not sec.name.startswith(".rel.debug"):
                for rel in sec.iter_relocations():
                    if rel["r_info_type"] in BAD_RELOCS:
                        sys.exit(f"{obj.name}: {sec.name}: relocation type {rel['r_info_type']} is not position independent")


def build(name, file, source, settings, uses=(), my=64, out=None, defines=()):
    """name in the MODS list, file name without .mod, the C file, its settings lines ("Label:default:opt|opt"), the parts of the
    kit it needs, bytes of its own struct my. Returns the .mod."""
    bionz, mlv2 = pathlib.Path(os.environ["BIONZ_ROOT"]), pathlib.Path(os.environ["MLV2_ROOT"])
    source = pathlib.Path(source)
    out = pathlib.Path(out or source.parent / "build")
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    assert len(settings) <= 8 and all(len(s.split(":")[0]) <= 23 and len(o) <= 17 for s in settings for o in s.split(":")[2].split("|"))
    assert all(len(s.split(":")[2].split("|")) <= 6 for s in settings) and not my & 3
    flags = [f"-DKIT_USE_{p}={int(p in uses)}" for p in ("FILES", "CAMERA", "HISTO", "FOCUS", "MOTION")] + [f"-DKIT_MY_BYTES={my}u", *defines]
    objs = []
    for src in (source, HERE / "lab_kit.S", HERE / "cinema_aeabi.S"):
        obj = out / f"{src.name.replace('.', '_')}.o"
        run(CC + flags + [f"-I{HERE}", "-c", src, "-o", obj])
        check_relocs(obj)
        objs.append(obj)
    elf, mod = out / f"{file}.elf", out / f"{file}.mod"
    run([sys.executable, "-m", "ziglang", "ld.lld", "--build-id=none", "-T", mlv2 / "mod_v2.ld", *objs, "-o", elf])
    pack = [sys.executable, "-m", "tools.research.pack_mod_v2", "--elf", elf, "--name", name, "--on", "kit_life", "--off", "kit_life",
            "--bss", KIT_BSS + my, "--submenu-bss-off", 0, "--submenu-cfg", "kit_cfg",
            "--reloc-layout", mlv2 / "reference_layout_ilce7m3.txt", "--out", mod]
    for s in settings:
        pack += ["--submenu-item", s]
    meta = json.loads(run(pack, cwd=bionz))
    words = len(table("BASE", *(p for p in uses if p in PARTS)))
    if len(meta["reloc_words"]) != words:
        sys.exit(f"{len(meta['reloc_words'])} relocated words, expected {words} (the address table): {meta['reloc_words']}")
    raw = mod.read_bytes()
    if struct.unpack_from("<I", raw, 64)[0]:
        sys.exit("a mod on the kit has no hooks")
    print(f"{mod} {len(raw)} bytes, code {struct.unpack_from('<I', raw, 44)[0]}, {words} addresses, sha256 {hashlib.sha256(raw).hexdigest()[:16]}")
    return mod


if __name__ == "__main__":
    if sys.argv[1:] != ["--prints"]:
        sys.exit(__doc__)
    prints()
