#!/usr/bin/env python3
"""Build and pack PreCapture.mod (SMOD v2, settings page, RLC1) for the Sony A7 III (ILCE-7M3, firmware 4.04).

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
BSS = 8192
N_RELOC = 47                                   # 6 addresses for the hooks, 33 libObj, 8 viewUnified2
HOOKS = ["0x06d351b8:41f2030107f1a4028ef662ca:pc_hook_exposed",    # SeqStillCap's handler: ObjPin::Send of "exposed"
         "0x06d35408:41f2030107f1a4028ef63ac9:pc_hook_developed",  # ... "developed"
         "0x06d35b22:41f2020107f1a4028df6aecd:pc_hook_finished",   # ... "finished": the picture itself
         "0x06d35e34:41f2030107f1a4028df624cc:pc_hook_end",        # ... "end of the burst"
         "0x06b23fc8:2368294653f82800fef77ffb:pc_hook_event"]      # EventManager::push, the call that puts the event into the queue
SETTINGS = [                                   # label:default index:options (enum CFG_* / T_* in pre_capture.c)
    "Photos before press:1:5|10|15|20|30",
    "Photos after press:0:While I hold|1|5|10",
    "Longest wait:1:10 s|30 s|1 min|2 min|5 min",
    "Shutter:0:Silent only|Any",
    "Screen:1:Sony|Keep picture",
    "Shot timing:1:Off|White frame|White corners|Black frame|Black corners",
]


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


def main():
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir()
    cc = [sys.executable, "-m", "ziglang", "cc", "-target", "thumb-linux-gnueabi", "-mthumb", "-mcpu=cortex_a5-neon-vfp4-vfp3-vfp2-d32",
          "-mfloat-abi=soft", "-mfpu=none", "-Os", "-ffreestanding", "-fno-builtin", "-nostdlib",
          "-fno-stack-protector", "-fomit-frame-pointer", "-fno-jump-tables", "-Wall", "-Wextra", "-Werror", "-fpie", "-fvisibility=hidden"]
    objs = []
    for src in ("pre_capture.c", "pre_capture_trampoline.S"):
        obj = OUT / (src.replace(".", "_") + ".o")
        run(cc + ["-c", HERE / src, "-o", obj])
        check_relocs(obj)
        objs.append(obj)
    elf, mod = OUT / "pre_capture.elf", OUT / "PreCapture.mod"
    run([sys.executable, "-m", "ziglang", "ld.lld", "--build-id=none", "-T", MLV2 / "mod_v2.ld", *objs, "-o", elf])
    pack = [sys.executable, "-m", "tools.research.pack_mod_v2", "--elf", elf, "--name", "Pre-Capture",
            "--on", "pc_life", "--off", "pc_off", "--bss", BSS, "--submenu-bss-off", 0,
            "--reloc-layout", MLV2 / "reference_layout_ilce7m3.txt", "--out", mod]
    for h in HOOKS:
        pack += ["--hook", h]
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
