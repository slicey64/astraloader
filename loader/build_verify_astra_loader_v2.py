#!/usr/bin/env python3
"""Build, Capstone-audit, Unicorn-verify, E2E-test, and stage AstraLoader v2 (100% offline).

Usage:
  .venv/bin/python source/src/astra_loader_v2/build_verify_astra_loader_v2.py [--stage]
"""
import argparse
import hashlib
import io
import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tarfile
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB
from elftools.elf.elffile import ELFFile

HERE = pathlib.Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[2]
MODS_TESTING = REPO_ROOT / "mods-testing"
OUT = HERE / "build"
STAGE_DIR = MODS_TESTING / "astra_loader_v2"
SD_SAMPLE_DIR = STAGE_DIR / "SD_CARD_MODS"
RE_PYTHON = os.environ.get("A7M3_RE_PYTHON", sys.executable)

sys.path.insert(0, str(REPO_ROOT / "source/companion_v097/tools/mlv2_build"))
from tools.research.pack_mod import extract_elf_text, fnv1a_32

FORBIDDEN_VFP = (
    "v", "fld", "fst", "fadd", "fsub", "fmul", "fdiv", "fcmp", "fcvt", "fmr", "fms", "fcp", "fsqr", "fneg", "fabs",
)


def run(cmd):
    print("+", " ".join(str(c) for c in cmd))
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        if r.stdout:
            print(r.stdout)
        if r.stderr:
            print(r.stderr, file=sys.stderr)
        sys.exit(r.returncode)
    if r.stdout.strip():
        print(r.stdout.strip())
    return r.stdout


def sha256_file(p: pathlib.Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def collect_code_ranges(elf_path: pathlib.Path, mode: str):
    """Return exact (start, end, data) code-only ranges using ARM ELF mapping symbols ($a/$t/$d)."""
    ranges = []
    with elf_path.open("rb") as f:
        elf = ELFFile(f)
        symtab = elf.get_section_by_name(".symtab")
        assert symtab is not None, f"{elf_path.name}: missing .symtab for mapping-symbol audit"
        by_sec: dict[int, list[tuple[int, str]]] = {}
        for sym in symtab.iter_symbols():
            nm = sym.name
            if nm.startswith(("$a", "$t", "$d")) and isinstance(sym["st_shndx"], int):
                by_sec.setdefault(sym["st_shndx"], []).append((sym["st_value"], nm[:2]))
        want_tag = "$t" if mode == "thumb" else "$a"
        for idx, sec in enumerate(elf.iter_sections()):
            if not (sec["sh_flags"] & 0x4) or not sec.data():
                continue
            saddr = sec["sh_addr"]
            sdata = sec.data()
            marks = sorted(by_sec.get(idx, []))
            if not marks:
                ranges.append((saddr, sdata))
                continue
            for i, (off, tag) in enumerate(marks):
                rel = off - saddr if off >= saddr else off
                nxt = marks[i + 1][0] - (saddr if marks[i + 1][0] >= saddr else 0) if i + 1 < len(marks) else len(sdata)
                if tag == want_tag and nxt > rel:
                    ranges.append((saddr + rel, sdata[rel:nxt]))
    return ranges


def audit_shared_arm(so_path: pathlib.Path, obj_path: pathlib.Path):
    with so_path.open("rb") as f:
        elf = ELFFile(f)
        assert elf["e_machine"] == "EM_ARM" and elf["e_type"] == "ET_DYN"
        assert not (elf["e_flags"] & 0x400), f"{so_path.name}: hard-float flag set!"
        needed = []
        has_init_array = False
        for sec in elf.iter_sections():
            if sec["sh_type"] == "SHT_DYNAMIC":
                for tag in sec.iter_tags():
                    if tag.entry.d_tag == "DT_NEEDED":
                        needed.append(tag.needed)
                    if tag.entry.d_tag == "DT_INIT_ARRAY":
                        has_init_array = True
            if sec["sh_type"] == "SHT_DYNSYM":
                for sym in sec.iter_symbols():
                    if sym["st_shndx"] == "SHN_UNDEF" and sym.name:
                        raise SystemExit(f"FAIL: undefined symbol {sym.name} in {so_path.name}")
        assert not needed, f"FAIL: {so_path.name} DT_NEEDED={needed}"
        assert has_init_array, f"FAIL: {so_path.name} missing DT_INIT_ARRAY"

    md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    total, bad = 0, []
    for base, chunk in collect_code_ranges(obj_path, "arm"):
        for ins in md.disasm(chunk, base):
            total += 1
            if ins.mnemonic.startswith(FORBIDDEN_VFP):
                bad.append(f"{ins.address:#x}: {ins.mnemonic} {ins.op_str}")
    assert total > 0 and not bad, f"FAIL: VFP/NEON in {so_path.name}: {bad[:5]}"
    print(f"  AUDIT OK: {so_path.name} ({so_path.stat().st_size} B, {total} ARM insns, 0 DT_NEEDED, 0 undef, 0 VFP/NEON)")


def audit_core_thumb(obj_path: pathlib.Path, elf_path: pathlib.Path, code_len: int):
    with obj_path.open("rb") as f:
        for sec in ELFFile(f).iter_sections():
            if sec["sh_type"] in ("SHT_REL", "SHT_RELA"):
                for r in sec.iter_relocations():
                    if r["r_info_type"] in (2, 24, 25, 26, 27, 21, 22, 38):
                        raise SystemExit(f"FAIL: forbidden relocation {r['r_info_type']} in {sec.name}")
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    total, bad = 0, []
    for base, chunk in collect_code_ranges(elf_path, "thumb"):
        for ins in md.disasm(chunk, base):
            total += 1
            if ins.mnemonic.startswith(FORBIDDEN_VFP):
                bad.append(f"{ins.address:#x}: {ins.mnemonic} {ins.op_str}")
    assert total > 0 and not bad, f"FAIL: VFP/NEON in astra_core.bin: {bad[:5]}"
    print(f"  AUDIT OK: astra_core.bin ({code_len + 20} B, {total} Thumb insns, 0 forbidden relocs, 0 VFP/NEON)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stage", action="store_true", help="Stage outputs to mods-testing/astra_loader_v2/")
    args = ap.parse_args()

    if OUT.exists():
        shutil.rmtree(OUT)
    OUT.mkdir(parents=True)

    # 1. Build astra_core.bin (48-mod + AUTO.CFG + MAPI + A2BT Thumb-2 PIC core)
    core_obj = OUT / "astra_core.o"
    core_elf = OUT / "astra_core.elf"
    core_bin = OUT / "astra_core.bin"
    run([
        "clang", "--target=thumbv7-linux-gnueabi",
        "-mthumb", "-mcpu=cortex-a5", "-mfloat-abi=soft", "-mfpu=none",
        "-mno-movt", "-fno-vectorize", "-fno-slp-vectorize", "-fpie",
        "-ffreestanding", "-fno-builtin", "-fvisibility=hidden",
        "-fno-stack-protector", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
        "-Os", "-DMLV2_TARGET_ILCE7M3=1",
        "-c", str(HERE / "astra_core.c"), "-o", str(core_obj),
    ])
    run([
        RE_PYTHON, "-m", "ziglang", "ld.lld",
        "--build-id=none", "-T", str(HERE / "astra_core.ld"),
        str(core_obj), "-o", str(core_elf),
    ])
    _, code, symbols = extract_elf_text(core_elf.read_bytes(), expected_code_addr=0)
    assert symbols["core_init"] == 1 and len(code) <= 65536
    audit_core_thumb(core_obj, core_elf, len(code))
    blob = struct.pack("<5I", 0x52434C4D, 2, len(code), fnv1a_32(code), 1) + code
    core_bin.write_bytes(blob)

    # 2. Build astra_loader.so (pure -nostdlib ARMv7 soft-float in-process LD_PRELOAD loader)
    loader_obj = OUT / "astra_loader.o"
    loader_so = OUT / "astra_loader.so"
    run([
        RE_PYTHON, "-m", "ziglang", "cc",
        "-target", "arm-linux-gnueabi",
        "-marm", "-mcpu=cortex_a5-neon-vfp2-vfp3-vfp4", "-mfloat-abi=soft", "-mfpu=none",
        "-fno-vectorize", "-fno-slp-vectorize",
        "-O2", "-ffreestanding", "-fno-builtin",
        "-fno-stack-protector", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
        "-Wall", "-Wextra", "-Werror", "-fPIC",
        "-c", str(HERE / "astra_loader.c"),
        "-o", str(loader_obj),
    ])
    run([
        RE_PYTHON, "-m", "ziglang", "cc",
        "-target", "arm-linux-gnueabi",
        "-marm", "-mcpu=cortex_a5-neon-vfp2-vfp3-vfp4", "-mfloat-abi=soft", "-mfpu=none",
        "-nostdlib", "-shared",
        "-Wl,-soname,astra_loader.so,-Bsymbolic,-z,defs,-z,noexecstack,--build-id=none,-z,max-page-size=4096,--hash-style=both,-s",
        str(loader_obj),
        "-o", str(loader_so),
    ])
    audit_shared_arm(loader_so, loader_obj)

    # 2b. Build astra_usb_helper.so (plain USB-C Jiritsu libJit.so installer/uninstaller helper)
    usb_obj = OUT / "astra_usb_helper.o"
    usb_so = OUT / "astra_usb_helper.so"
    run([
        RE_PYTHON, "-m", "ziglang", "cc",
        "-target", "arm-linux-gnueabi",
        "-marm", "-mcpu=cortex_a5-neon-vfp2-vfp3-vfp4", "-mfloat-abi=soft", "-mfpu=none",
        "-fno-vectorize", "-fno-slp-vectorize",
        "-O2", "-ffreestanding", "-fno-builtin",
        "-fno-stack-protector", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
        "-Wall", "-Wextra", "-Werror", "-fPIC",
        "-c", str(HERE / "astra_usb_helper.c"),
        "-o", str(usb_obj),
    ])
    run([
        RE_PYTHON, "-m", "ziglang", "cc",
        "-target", "arm-linux-gnueabi",
        "-marm", "-mcpu=cortex_a5-neon-vfp2-vfp3-vfp4", "-mfloat-abi=soft", "-mfpu=none",
        "-nostdlib", "-shared",
        "-Wl,-soname,libJit.so,-Bsymbolic,-z,defs,-z,noexecstack,--build-id=none,-z,max-page-size=4096,--hash-style=both,-s",
        str(usb_obj),
        "-o", str(usb_so),
    ])
    audit_shared_arm(usb_so, usb_obj)

    # 3. Copy installers & write checksums + manifest
    inst_sh = OUT / "install_astra_loader_v2.sh"
    shutil.copy2(HERE / "install_astra_loader_v2.sh", inst_sh)
    inst_sh.chmod(0o755)
    inst_usb = OUT / "install_astra_loader_v2_usb.py"
    shutil.copy2(HERE / "install_astra_loader_v2_usb.py", inst_usb)
    inst_usb.chmod(0o755)

    checksums = OUT / "astra_loader_v2_checksums.txt"
    checksums.write_text(
        f"{sha256_file(loader_so)}  astra_loader.so\n"
        f"{sha256_file(core_bin)}  astra_core.bin\n"
        f"{sha256_file(usb_so)}  astra_usb_helper.so\n"
    )

    manifest = {
        "target": "ILCE-7M3",
        "firmware": "4.04",
        "version": "AstraLoader v2 (native in-process)",
        "injection_method": "/setting/mode/dmode + /setting/env.txt (zero /etc writes, zero guard, zero ptrace)",
        "install_methods": [
            "Plain USB-C (install_astra_loader_v2_usb.py + astra_usb_helper.so — zero ESP32 multi-connector)",
            "Multi-connector recovery shell (install_astra_loader_v2.sh)",
        ],
        "sd_slots": ["Slot 1 (/dev/mmcb1, 250:31)", "Slot 2 (/dev/mmca1, 250:11)"],
        "sd_modes": ["Loose SD:/MODS/*.mod + optional AUTO.CFG (primary)", "Legacy SD:/MLV2.TAR + MLV2.SHA (fallback)"],
        "max_mods": 48,
        "files": {
            name: {"bytes": (OUT / name).stat().st_size, "sha256": sha256_file(OUT / name)}
            for name in (
                "astra_loader.so", "astra_core.bin", "astra_usb_helper.so",
                "install_astra_loader_v2_usb.py", "install_astra_loader_v2.sh",
                "astra_loader_v2_checksums.txt",
            )
        },
    }
    (OUT / "astra_loader_v2_manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

    # 4. Run full Unicorn ARMv7 + E2E FAT32/exFAT/WBI + USB-C Installer offline suites
    print("\n=== Running Unicorn ARMv7 Verification Suite ===")
    run([RE_PYTHON, str(HERE / "test_astra_loader_unicorn.py")])

    print("\n=== Running Dual-Slot FAT32/exFAT & Installer E2E Suite ===")
    run([RE_PYTHON, str(HERE / "test_astra_sd_e2e.py")])

    print("\n=== Running Plain USB-C Installer Offline Verification Suite ===")
    run([RE_PYTHON, str(HERE / "test_astra_usb_offline.py")])

    # 5. Stage offline deliverables + ready-to-copy SD_CARD_MODS/ folder (all 12 loose .mod + sample AUTO.CFG)
    if args.stage:
        if STAGE_DIR.exists():
            shutil.rmtree(STAGE_DIR)
        STAGE_DIR.mkdir(parents=True)
        for name in (
            "astra_loader.so", "astra_core.bin", "astra_usb_helper.so",
            "install_astra_loader_v2_usb.py", "install_astra_loader_v2.sh",
            "astra_loader_v2_checksums.txt", "astra_loader_v2_manifest.json",
        ):
            shutil.copy2(OUT / name, STAGE_DIR / name)
        (STAGE_DIR / "install_astra_loader_v2_usb.py").chmod(0o755)
        (STAGE_DIR / "install_astra_loader_v2.sh").chmod(0o755)
        if (HERE / "README.md").is_file():
            shutil.copy2(HERE / "README.md", STAGE_DIR / "README.md")

        SD_SAMPLE_DIR.mkdir(parents=True)
        real_tar = MODS_TESTING / "MLV2.TAR"
        if real_tar.is_file():
            with tarfile.open(real_tar, "r:*") as tf:
                for m in tf.getmembers():
                    if m.name.endswith(".mod"):
                        (SD_SAMPLE_DIR / m.name).write_bytes(tf.extractfile(m).read())
        fresh_astra = REPO_ROOT / "source/src/astra_ui/build/AstraUI.mod"
        if fresh_astra.is_file():
            shutil.copy2(fresh_astra, SD_SAMPLE_DIR / "AstraUI.mod")
            print(f"  Synced updated AstraUI.mod ({fresh_astra.stat().st_size} B, sha256={sha256_file(fresh_astra)[:12]}...) into SD_CARD_MODS/")
        (SD_SAMPLE_DIR / "AUTO.CFG").write_text(
            "# AstraLoader v2 auto-enable list (copy this MODS folder to Slot 1 or Slot 2 SD root)\n"
            "# Uncomment any mod filename or display name to auto-enable on boot without pressing MENU:\n"
            "# AstraUI.mod\n"
            "# NoTvNag.mod\n"
            "# OpenGate7M3.mod\n"
        )
        print(f"\n=== Staged to {STAGE_DIR} (plus ready-to-copy {SD_SAMPLE_DIR}) ===")

    print("\n=== AstraLoader v2 Build & Verification Summary ===")
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()
