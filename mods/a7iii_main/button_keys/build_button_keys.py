#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build and pack ButtonC1.mod, ButtonC2.mod, ButtonC3.mod and ButtonTrash.mod (SMOD v2, radio list, RLC1) for the
Sony A7 III (ILCE-7M3, firmware 4.04).

Run it with a Python that has ziglang and pyelftools. It needs two public source trees:
  BIONZ_ROOT  github.com/AlexAzarcoya97/bionz-x-research      (tools/research/pack_mod_v2.py)
  MLV2_ROOT   github.com/AlphaPrism-dev/prism-research         (tools/native_camera/mlv2: mod_v2.ld, reference layout)

  build_button_keys.py --prints    writes button_keys_prints.h anew: needs FW_LIB = folder with libObj.so and viewUnified2.so
                                   from firmware 4.04, FS3D_MOD and RECIPE_MOD = FilmSims3D.mod and RecipeLab.mod of the
                                   2026-12-22 pack (only when the address table or one of those two mods changes)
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
OUT = HERE / "build"
BIONZ = pathlib.Path(os.environ["BIONZ_ROOT"])
MLV2 = pathlib.Path(os.environ["MLV2_ROOT"])
BAD_RELOCS = {2, 21, 22, 24, 25, 26, 27, 38, 96}   # ABS32, GLOB_DAT, JUMP_SLOT, GOTOFF32, GOTPC, GOT32, PLT32, TARGET1, GOT_PREL
BSS = 512
N_RELOC = 22                                       # the words of bk_api
BUTTONS = [(1, "Button C1", "ButtonC1"), (2, "Button C2", "ButtonC2"), (3, "Button C3", "ButtonC3"), (4, "Button Trash", "ButtonTrash")]
LIBS = {"libObj.so": (0x062C0000, 0x07F00000), "viewUnified2.so": (0x1436C000, 0x15000000)}
SMNU_RADIO_CLOSE = 3                               # SMOD_SUBMENU_FLAG_RADIO | _AUTO_CLOSE: src/loader_big/mlv2.h
# The two mods whose key function is called: sha256, code size, the parts of the code that are checked (the rest is relocated
# words and, in Film Sims 3D, the look data, which add-look.sh may change).
FS3D = ("f7e604d1", 158656, "FS", [(0, 0x21AC), (0x21D0, 0x2E92), (0x2684E, 158656)])
RECIPE = ("9896e093", 10104, "RL", [(0, 0x15C8), (0x1604, 10104)])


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


def choices():
    """[(number, label)] and [(item, how many, its line)] out of button_keys.h"""
    src = (HERE / "button_keys.h").read_text()
    a, b = src[src.index("#define BK_CHOICES"):].split("#define BK_ITEMS")
    lines = [(int(n), t) for n, t in re.findall(r"X\((\d+),\s*\w+,\s*\"([^\"]+)\"\)", a)]
    items = [(int(i), int(n), t) for i, n, t in re.findall(r"X\((\d+), (\d+), \"([^\"]+)\"\)", b[:b.index("\n\n")])]
    assert [n for n, _ in lines] == list(range(len(lines))) and sum(n for _, n, _ in items) == len(lines)
    assert all(len(t) <= 17 for _, t in lines) and all(len(t) <= 23 for _, _, t in items), "too long for the page"
    return lines, items


def table():
    """[(address, what it is)] of bk_api"""
    src = (HERE / "button_keys_trampoline.S").read_text()
    src = src[src.index("\nbk_api:"):src.index("bk_tramp_end\n")]
    return [(int(a, 16), c.strip()) for a, c in re.findall(r"\.word (0x[0-9a-f]+)\s*/\* (.*?) \*/", src)]


def fw_bytes(at, n):
    name, (base, _) = next((k, v) for k, v in LIBS.items() if v[0] <= at < v[1])
    with (pathlib.Path(os.environ["FW_LIB"]) / name).open("rb") as f:
        for seg in ELFFile(f).iter_segments():
            o = (at & ~1) - base - seg["p_vaddr"]
            if seg["p_type"] == "PT_LOAD" and 0 <= o < seg["p_filesz"] - n:
                return seg.data()[o:o + n]
    sys.exit(f"{at:#x} is in no segment of {name}")


def prints():
    src = (HERE / "button_keys.c").read_text()
    n = len(re.findall(r"A_\w+", re.search(r"enum \{ (A_EV_CTOR.*?)A_FN,", src, re.S)[1]))
    out = ["/* SPDX-License-Identifier: GPL-3.0-only */", "/* Written by build_button_keys.py --prints: checksums (FNV-1a) of what this mod relies on. */", "#define BK_FN_PRINTS \\"]
    for i, (at, what) in enumerate(table()[:n]):
        size = 16 if what.startswith("EventManager::push") else 28
        out.append(f"    0x{fnv(fw_bytes(at, size)):08x}u /* {what} */{', ' + chr(92) if i < n - 1 else ''}")
    push = next(at for at, what in table() if what.startswith("EventManager::push"))
    out.append(f"#define BK_PUSH_TAIL 0x{fnv(fw_bytes(push, 16)[4:]):08x}u   /* its bytes 4..15 */")
    for env, (sha, size, tag, parts) in (("FS3D_MOD", FS3D), ("RECIPE_MOD", RECIPE)):
        raw = pathlib.Path(os.environ[env]).read_bytes()
        if not hashlib.sha256(raw).hexdigest().startswith(sha):
            sys.exit(f"{env} is not the file with sha256 {sha}...")
        n_hooks, code_size = struct.unpack_from("<I", raw, 64)[0], struct.unpack_from("<I", raw, 44)[0]
        code = raw[68 + 40 * n_hooks:][:code_size]
        assert code_size == size and fnv(code) == struct.unpack_from("<I", raw, 48)[0]
        moved = relocated(raw, 68 + 40 * n_hooks + code_size)
        for name, (lo, hi) in zip("ABC", parts):
            bad = [hex(o) for o in moved if lo - 3 <= o < hi]
            assert not bad, f"{env}: the loader writes {bad} inside {lo:#x}..{hi:#x}"
            out.append(f"#define {tag}_{name}_{'END' if lo == 0 else 'AT'} 0x{hi if lo == 0 else lo:x}u")
            out.append(f"#define {tag}_{name}_FP 0x{fnv(code[lo:hi]):08x}u")
    (HERE / "button_keys_prints.h").write_text("\n".join(out) + "\n")
    print(f"button_keys_prints.h: {n} functions, 2 mods")


def relocated(raw, at):
    """Places in the code the loader changes (RLC1 table behind the code)."""
    magic, libs, words = struct.unpack_from("<4sHH", raw, at)
    assert magic == b"RLC1", magic
    return [struct.unpack_from("<I", raw, at + 8 + 32 * libs + 4 * i)[0] & 0xFFFFFF for i in range(words)]


def check_relocs(obj):
    with obj.open("rb") as f:
        for sec in ELFFile(f).iter_sections():
            if sec["sh_type"] == "SHT_REL" and not sec.name.startswith(".rel.debug"):
                for rel in sec.iter_relocations():
                    if rel["r_info_type"] in BAD_RELOCS:
                        sys.exit(f"{obj.name}: {sec.name}: relocation type {rel['r_info_type']} is not position independent")


def radio(mod):
    """The packer writes plain option lines: make them one radio list whose pick closes the menu, and seal the table again."""
    raw = bytearray(mod.read_bytes())
    at = raw.rindex(b"SMNU")
    n = raw[at + 4]
    end = at + 12 + 136 * n
    assert end + 4 == len(raw) and struct.unpack_from("<I", raw, end)[0] == fnv(raw[at:end]) and raw[at + 6:at + 8] == b"\0\0"
    struct.pack_into("<H", raw, at + 6, SMNU_RADIO_CLOSE)
    struct.pack_into("<I", raw, end, fnv(raw[at:end]))
    mod.write_bytes(raw)
    return raw


CC = [sys.executable, "-m", "ziglang", "cc", "-target", "thumb-linux-gnueabi", "-mthumb", "-mcpu=cortex_a5-neon-vfp4-vfp3-vfp2-d32",
      "-mfloat-abi=soft", "-mfpu=none", "-Os", "-ffreestanding", "-fno-builtin", "-nostdlib",
      "-fno-stack-protector", "-fomit-frame-pointer", "-fno-jump-tables", "-Wall", "-Wextra", "-Werror", "-fpie", "-fvisibility=hidden"]


def build(n, name, file, out, source=HERE / "button_keys.c"):
    """One of the four; the test builds broken ones from a changed source."""
    lines, items = choices()
    objs = []
    for src in (source, HERE / "button_keys_trampoline.S", HERE.parent / "cinema_common/cinema_aeabi.S"):
        obj = out / f"{file}_{src.name.replace('.', '_')}.o"
        run(CC + [f"-DBK_N={n}", f"-I{HERE}", "-c", src, "-o", obj])
        check_relocs(obj)
        objs.append(obj)
    elf, mod = out / f"{file}.elf", out / f"{file}.mod"
    run([sys.executable, "-m", "ziglang", "ld.lld", "--build-id=none", "-T", MLV2 / "mod_v2.ld", *objs, "-o", elf])
    pack = [sys.executable, "-m", "tools.research.pack_mod_v2", "--elf", elf, "--name", name, "--on", "bk_life", "--off", "bk_life",
            "--bss", BSS, "--submenu-bss-off", 0, "--submenu-cfg", "bk_cfg", "--reloc-layout", MLV2 / "reference_layout_ilce7m3.txt", "--out", mod]
    k = 0
    for _, count, line in items:
        pack += ["--submenu-item", f"{line}:0:" + "|".join(t for _, t in lines[k:k + count])]
        k += count
    meta = json.loads(run(pack, cwd=BIONZ))
    if len(meta["reloc_words"]) != N_RELOC:
        sys.exit(f"{len(meta['reloc_words'])} relocated words, expected {N_RELOC}: {meta['reloc_words']}")
    raw = radio(mod)
    code = struct.unpack_from("<I", raw, 44)[0]
    at = raw.index(b"BKF1")
    if raw.count(b"BKF1") != 1 or not 68 <= at < 68 + code - 28 or struct.unpack_from("<I", raw, 64)[0]:
        sys.exit("the block of favourite looks must stand once, inside the code, and there must be no hooks")
    print(f"{mod} {len(raw)} bytes, code {code}, favourites at {at:#x}, sha256 {hashlib.sha256(raw).hexdigest()[:16]}")


def main():
    if "--prints" in sys.argv:
        return prints()
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir()
    for b in BUTTONS:
        build(*b, OUT)


if __name__ == "__main__":
    main()
