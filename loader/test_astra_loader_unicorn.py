#!/usr/bin/env python3
"""Unicorn ARMv7 verification for AstraLoader v2:
  1. astra_loader.so DT_INIT_ARRAY constructor across 3 PIC load bases (target filtering,
     kill switches, rt_sigprocmask + mmap2 + clone(0x10f00) + signal mask restore).
  2. All 4 emitted Thumb-2 trampolines (set_root, refresh, open_item, one-shot PRH1 Slot 7
     auto_boot) — Capstone disassembly + full branch-by-branch Unicorn Thumb execution.
  3. astra_core.bin (48-mod core) across 3 bases — core_init, MlModsApi "MAPI",
     AstraBootApi "A2BT", 20-mod rescan (>16 cap!), and AUTO.CFG auto-enable!
"""
import os
import pathlib
import struct
import subprocess
import sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_MODE_THUMB, UC_HOOK_INTR
from unicorn.arm_const import (
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4,
    UC_ARM_REG_R5, UC_ARM_REG_R7, UC_ARM_REG_R9, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC,
)

HERE = pathlib.Path(__file__).resolve().parent
BUILD = HERE / "build"
LOADER_SO = BUILD / "astra_loader.so"
CORE_BIN = BUILD / "astra_core.bin"

STACK_TOP = 0x50400000
RET_SENTINEL = 0x50500000


def fnv1a_32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


# ---------------------------------------------------------------------------
# Part 1: astra_loader.so DT_INIT_ARRAY constructor (ARM mode)
# ---------------------------------------------------------------------------

def load_so(path: pathlib.Path):
    with path.open("rb") as f:
        elf = ELFFile(f)
        segs = []
        for seg in elf.iter_segments():
            if seg["p_type"] == "PT_LOAD":
                segs.append((seg["p_vaddr"], seg["p_memsz"], seg.data()))
        init_arr = elf.get_section_by_name(".init_array")
        assert init_arr is not None and len(init_arr.data()) >= 4
        ctor_off = struct.unpack_from("<I", init_arr.data(), 0)[0]
        for sec in elf.iter_sections():
            if sec["sh_type"] == "SHT_REL":
                for rel in sec.iter_relocations():
                    assert rel["r_info_type"] in (23,), f"Unexpected reloc {rel['r_info_type']}"
    return segs, ctor_off


def run_loader_ctor(
    segs,
    ctor_off,
    *,
    load_base: int = 0x40000000,
    exe: str = "/usr/bin/im.elf",
    uid: int = 0,
    disable_astra: bool = False,
    disable_sd: bool = False,
    core_ok: bool = True,
    clone_ret: int = 777,
):
    mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    mu.mem_map(load_base, 0x40000)
    for vaddr, memsz, data in segs:
        mu.mem_write(load_base + vaddr, data)
    mu.mem_map(STACK_TOP - 0x10000, 0x10000)
    mu.mem_map(RET_SENTINEL, 0x1000)

    next_mmap = [0x60000000]
    calls = []

    def read_cstr(addr):
        out = bytearray()
        while True:
            b = mu.mem_read(addr, 1)[0]
            if b == 0:
                break
            out.append(b)
            addr += 1
        return out.decode("ascii", errors="replace")

    def hook_intr(uc, intno, user_data):
        assert intno == 2
        nr = uc.reg_read(UC_ARM_REG_R7)
        r0 = uc.reg_read(UC_ARM_REG_R0)
        r1 = uc.reg_read(UC_ARM_REG_R1)
        r2 = uc.reg_read(UC_ARM_REG_R2)
        if nr == 85:  # readlink
            p = read_cstr(r0)
            calls.append(("readlink", p))
            b = exe.encode()[:r2]
            uc.mem_write(r1, b)
            uc.reg_write(UC_ARM_REG_R0, len(b))
        elif nr == 199:  # getuid32
            calls.append(("getuid32", uid))
            uc.reg_write(UC_ARM_REG_R0, uid)
        elif nr == 33:  # access
            p = read_cstr(r0)
            calls.append(("access", p, r1))
            if p == "/setting/disable_astra_loader":
                uc.reg_write(UC_ARM_REG_R0, 0 if disable_astra else (-2 & 0xFFFFFFFF))
            elif p == "/setting/disable_sd_boot":
                uc.reg_write(UC_ARM_REG_R0, 0 if disable_sd else (-2 & 0xFFFFFFFF))
            elif p == "/setting/astra_core.bin":
                uc.reg_write(UC_ARM_REG_R0, 0 if core_ok else (-2 & 0xFFFFFFFF))
            else:
                uc.reg_write(UC_ARM_REG_R0, -2 & 0xFFFFFFFF)
        elif nr == 192:  # mmap2
            sz = (r1 + 0xFFF) & ~0xFFF
            addr = next_mmap[0]
            next_mmap[0] += sz + 0x1000
            uc.mem_map(addr, sz)
            calls.append(("mmap2", sz, addr))
            uc.reg_write(UC_ARM_REG_R0, addr)
        elif nr == 91:  # munmap
            calls.append(("munmap", r0, r1))
            uc.reg_write(UC_ARM_REG_R0, 0)
        elif nr == 175:  # rt_sigprocmask
            calls.append(("rt_sigprocmask", r0))
            if r2:
                uc.mem_write(r2, struct.pack("<Q", 0x1234))
            uc.reg_write(UC_ARM_REG_R0, 0)
        elif nr == 120:  # clone
            entry_ptr, arg_ptr = struct.unpack("<II", uc.mem_read(r1, 8))
            calls.append(("clone", r0, r1, entry_ptr, arg_ptr))
            uc.reg_write(UC_ARM_REG_R0, clone_ret & 0xFFFFFFFF)
        else:
            raise AssertionError(f"Unexpected syscall {nr}")

    mu.hook_add(UC_HOOK_INTR, hook_intr)
    mu.reg_write(UC_ARM_REG_SP, STACK_TOP - 0x100)
    mu.reg_write(UC_ARM_REG_LR, RET_SENTINEL)
    mu.emu_start(load_base + ctor_off, RET_SENTINEL)
    return calls


def test_loader_ctor():
    print("=== 1. Unicorn ARMv7: astra_loader.so DT_INIT_ARRAY constructor ===")
    segs, ctor_off = load_so(LOADER_SO)

    non_targets = (
        "/bin/busybox", "/sbin/init", "/usr/bin/bootin.elf",
        "/usr/bin/sen.elf", "/usr/bin/net_cmdd.elf", "/usr/bin/im.elf.bak",
    )
    for other in non_targets:
        c = run_loader_ctor(segs, ctor_off, exe=other)
        assert not any(x[0] == "clone" for x in c), f"{other} spawned thread: {c}"
    print(f"  [PASS] All {len(non_targets)} non-target processes return immediately (0 threads)")

    assert not any(x[0] == "clone" for x in run_loader_ctor(segs, ctor_off, uid=1000))
    assert not any(x[0] == "clone" for x in run_loader_ctor(segs, ctor_off, disable_astra=True))
    assert not any(x[0] == "clone" for x in run_loader_ctor(segs, ctor_off, disable_sd=True))
    assert not any(x[0] == "clone" for x in run_loader_ctor(segs, ctor_off, core_ok=False))
    print("  [PASS] Non-root UID, disable_astra_loader, disable_sd_boot, missing core all return safely")

    for base in (0x40000000, 0x76E00000, 0x2A100000):
        c = run_loader_ctor(segs, ctor_off, load_base=base, clone_ret=555)
        sig_ops = [x[1] for x in c if x[0] == "rt_sigprocmask"]
        assert sig_ops == [0, 2], f"Expected SIG_BLOCK(0) then SIG_SETMASK(2): {c}"
        clones = [x for x in c if x[0] == "clone"]
        assert len(clones) == 1
        _, flags, sp_top, entry_ptr, arg_ptr = clones[0]
        assert flags == 0x10F00, f"Bad clone flags {flags:#x}"
        assert (sp_top & 7) == 0, f"Child sp {sp_top:#x} not 8-byte aligned!"
        assert base <= entry_ptr < base + 0x40000, f"Bad thread entry {entry_ptr:#x} for base {base:#x}"
    print("  [PASS] im.elf spawns signal-masked clone(0x10f00) thread across 3 PIC bases")

    # Failed clone (-ENOMEM) cleans up stack via munmap & restores signal mask
    c = run_loader_ctor(segs, ctor_off, clone_ret=-12)
    assert any(x[0] == "munmap" for x in c)
    assert [x[1] for x in c if x[0] == "rt_sigprocmask"] == [0, 2]
    print("  [PASS] Failed clone() frees stack and restores signal mask cleanly")


# ---------------------------------------------------------------------------
# Part 2: Native Thumb-2 trampolines (Capstone + Unicorn Thumb execution)
# ---------------------------------------------------------------------------

def test_trampolines():
    print("\n=== 2. Capstone + Unicorn Thumb: all 4 native trampolines ===")
    # Compile a tiny host helper to emit exact bytes from astra_tramp.h
    emitter_c = BUILD / "_emit_tramp.c"
    emitter_bin = BUILD / "_emit_tramp"
    emitter_c.write_text(f"""
#include <stdio.h>
#include <stdint.h>
#define MLV2_TARGET_ILCE7M3 1
#include "{HERE / 'astra_tramp.h'}"
int main(void) {{
    uint8_t page[4096];
    a2_build_trampolines(page, 0x30000000u, 0x155e6000u, 0x31000000u);
    a2_build_auto_boot_oneshot(page, 0x32000024u, 0x33000101u);
    fwrite(page, 1, 0x240u, stdout);
    return 0;
}}
""")
    subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(HERE), str(emitter_c), "-o", str(emitter_bin)], check=True)
    tramp_bytes = subprocess.run([str(emitter_bin)], capture_output=True, check=True).stdout
    emitter_c.unlink(missing_ok=True)
    emitter_bin.unlink(missing_ok=True)

    # Disassemble all 4 trampolines with Capstone to verify valid Thumb-2 & 0 VFP/NEON
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    for name, off, sz in [
        ("tramp_set_root",  0x040, 0x38),
        ("tramp_refresh",   0x0c0, 0x2a),
        ("tramp_open_item", 0x140, 0x26),
        ("tramp_auto_boot", 0x1c0, 0x16),
    ]:
        insns = list(md.disasm(tramp_bytes[off : off + sz], 0x30000000 + off))
        assert insns, f"Capstone failed on {name}"
        for ins in insns:
            assert not ins.mnemonic.startswith(("v", "fld", "fst")), f"VFP in {name}: {ins.mnemonic}"

    # Emulate all 4 trampolines in Unicorn Thumb mode!
    TRAMP = 0x30000000
    SHIM  = 0x31000000
    HUB   = 0x32000000
    CBS   = 0x33000000
    VIEW  = 0x155e6000
    MENU  = 0x40000000
    STK   = 0x50000000

    def new_mu():
        mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        mu.mem_map(TRAMP, 0x1000)
        mu.mem_write(TRAMP, tramp_bytes)
        mu.mem_map(SHIM, 0x1000)
        mu.mem_map(HUB, 0x1000)
        mu.mem_map(CBS, 0x1000)
        mu.mem_map(VIEW + 0x582000, 0x2000)
        mu.mem_map(MENU, 0x20000)
        mu.mem_map(STK - 0x4000, 0x4000)
        return mu

    # (a) tramp_set_root non-null: before_set_root returns 0xdeadbeef -> stored at [menu+0x181ac], resumes @ view+0x5828da
    mu = new_mu()
    # Callback at CBS+0x00: movw r0,#0xbeef; movt r0,#0xdead; bx lr
    cb_set = struct.pack("<HHHHH", 0xF64B, 0x60EF, 0xF6CD, 0x60AD, 0x4770)
    mu.mem_write(CBS, cb_set)
    mu.mem_write(SHIM + 20, struct.pack("<I", (CBS) | 1))
    mu.reg_write(UC_ARM_REG_R0, MENU)
    mu.reg_write(UC_ARM_REG_R1, 0x11112222)
    mu.reg_write(UC_ARM_REG_SP, STK - 0x80)
    mu.reg_write(UC_ARM_REG_LR, 0x33000F01)
    mu.emu_start((TRAMP + 0x040) | 1, VIEW + 0x5828DA)
    stored = struct.unpack("<I", mu.mem_read(MENU + 0x181AC, 4))[0]
    assert stored == 0xDEADBEEF, f"Expected 0xdeadbeef at menu+0x181ac, got {stored:#x}"
    assert mu.reg_read(UC_ARM_REG_R4) == MENU
    assert mu.reg_read(UC_ARM_REG_R7) == STK - 0x80
    assert mu.reg_read(UC_ARM_REG_LR) == 0x33000F01

    # (b) tramp_set_root null: root == 0 -> skips callback, resumes @ view+0x5828e6
    mu = new_mu()
    mu.reg_write(UC_ARM_REG_R0, MENU)
    mu.reg_write(UC_ARM_REG_R1, 0)
    mu.reg_write(UC_ARM_REG_SP, STK - 0x80)
    mu.emu_start((TRAMP + 0x040) | 1, VIEW + 0x5828E6)
    assert mu.reg_read(UC_ARM_REG_R4) == MENU

    # (c) tramp_refresh: executes orig_refresh (jumps to view+0x582a2e where stub unwinds & returns),
    #     then invokes after_refresh(menu) which writes 0x42 to HUB+0x100, then returns to LR!
    mu = new_mu()
    # Stub at view+0x582a2e: add sp,#0x5c; pop.w {r4-fp, pc}
    mu.mem_write(VIEW + 0x582A2E, struct.pack("<HHH", 0xB017, 0xE8BD, 0x8FF0))
    # after_refresh at CBS+0x40: ldr r1,[pc,#4]; str r0,[r1,#0]; bx lr; .word HUB+0x100
    mu.mem_write(CBS + 0x40, struct.pack("<HHHHI", 0x4901, 0x6008, 0x4770, 0xBF00, HUB + 0x100))
    mu.mem_write(SHIM + 24, struct.pack("<I", (CBS + 0x40) | 1))
    mu.reg_write(UC_ARM_REG_R0, MENU)
    mu.reg_write(UC_ARM_REG_SP, STK - 0x80)
    mu.reg_write(UC_ARM_REG_LR, (CBS + 0xF00) | 1)
    mu.emu_start((TRAMP + 0x0C0) | 1, CBS + 0xF00)
    assert struct.unpack("<I", mu.mem_read(HUB + 0x100, 4))[0] == MENU
    assert mu.reg_read(UC_ARM_REG_SP) == STK - 0x80

    # (d) tramp_open_item handled (ret=0 -> returns to caller without jumping to view+0x582fd8)
    mu = new_mu()
    mu.mem_write(CBS + 0x80, struct.pack("<HH", 0x2000, 0x4770))  # movs r0,#0; bx lr
    mu.mem_write(SHIM + 28, struct.pack("<I", (CBS + 0x80) | 1))
    mu.reg_write(UC_ARM_REG_R0, MENU)
    mu.reg_write(UC_ARM_REG_R1, 0xCAFEBABE)
    mu.reg_write(UC_ARM_REG_SP, STK - 0x80)
    mu.reg_write(UC_ARM_REG_LR, (CBS + 0xF00) | 1)
    mu.emu_start((TRAMP + 0x140) | 1, CBS + 0xF00)
    assert mu.reg_read(UC_ARM_REG_SP) == STK - 0x80

    # (e) tramp_open_item pass-through (ret=-1 -> replays push+mov r5,r1+sub sp,#0x2c -> view+0x582fd8)
    mu = new_mu()
    mu.mem_write(CBS + 0x80, struct.pack("<HHH", 0xF04F, 0x30FF, 0x4770))  # mov.w r0,#-1; bx lr
    mu.mem_write(SHIM + 28, struct.pack("<I", (CBS + 0x80) | 1))
    mu.reg_write(UC_ARM_REG_R0, MENU)
    mu.reg_write(UC_ARM_REG_R1, 0xCAFEBABE)
    mu.reg_write(UC_ARM_REG_SP, STK - 0x80)
    mu.reg_write(UC_ARM_REG_LR, (CBS + 0xF00) | 1)
    mu.emu_start((TRAMP + 0x140) | 1, VIEW + 0x582FD8)
    assert mu.reg_read(UC_ARM_REG_R0) == MENU
    assert mu.reg_read(UC_ARM_REG_R5) == 0xCAFEBABE
    assert mu.reg_read(UC_ARM_REG_SP) == (STK - 0x80) - 28 - 0x2C

    # (f) tramp_auto_boot one-shot PRH1 Slot 7 callback: clears HUB+0x24 -> 0, calls auto_boot @ CBS+0x100!
    mu = new_mu()
    mu.mem_write(HUB + 0x24, struct.pack("<I", (TRAMP + 0x1C0) | 1))
    # auto_boot at CBS+0x100: writes 0x99999999 to HUB+0x200 and returns
    mu.mem_write(CBS + 0x100, struct.pack("<HHHHII", 0x4801, 0x4902, 0x6001, 0x4770, HUB + 0x200, 0x99999999))
    mu.reg_write(UC_ARM_REG_R0, 0x1111)
    mu.reg_write(UC_ARM_REG_R4, 0x4444)
    mu.reg_write(UC_ARM_REG_SP, STK - 0x80)
    mu.reg_write(UC_ARM_REG_LR, (CBS + 0xF00) | 1)
    mu.emu_start((TRAMP + 0x1C0) | 1, CBS + 0xF00)
    assert struct.unpack("<I", mu.mem_read(HUB + 0x24, 4))[0] == 0, "PRH1 Slot 7 was NOT cleared!"
    assert struct.unpack("<I", mu.mem_read(HUB + 0x200, 4))[0] == 0x99999999, "auto_boot() was NOT called!"
    assert mu.reg_read(UC_ARM_REG_R0) == 0x1111 and mu.reg_read(UC_ARM_REG_R4) == 0x4444
    print("  [PASS] All 4 native Thumb-2 trampolines (6 branch paths) passed Capstone + Unicorn!")


# ---------------------------------------------------------------------------
# Part 3: astra_core.bin (48-mod cap + MAPI + A2BT + AUTO.CFG) in Unicorn Thumb
# ---------------------------------------------------------------------------

def make_dummy_smod_v2(name: str) -> bytes:
    # Tiny Thumb-1 on(1) / off(0) returning 0: `movs r0, #0; bx lr` (4 bytes)
    code = struct.pack("<HH", 0x2000, 0x4770)
    hdr = struct.pack(
        "<III32sIIIIII",
        0x444F4D53,  # "SMOD"
        2,           # version 2
        0,           # flags
        name.encode("ascii")[:31].ljust(32, b"\x00"),
        len(code),
        fnv1a_32(code),
        0x100,       # bss_size
        1,           # on_off (Thumb bit 0)
        1,           # off_off (Thumb bit 0)
        0,           # hook_count
    )
    return hdr + code


def test_core_48_mods_and_autoboot():
    print("\n=== 3. Unicorn Thumb: astra_core.bin (48-mod cap + MAPI + A2BT + AUTO.CFG) ===")
    blob = CORE_BIN.read_bytes()
    magic, ver, code_size, fnv, init_off = struct.unpack_from("<5I", blob, 0)
    code = blob[20:]
    assert magic == 0x52434C4D and ver == 2 and len(code) == code_size
    assert fnv1a_32(code) == fnv and (init_off & 1) == 1

    # Virtual filesystem with 20 valid SMOD v2 mods (>16 cap!) + AUTO.CFG selecting 3 of them
    vfs: dict[str, bytes] = {
        "/tmp_bt/mlv2/sd-managed": b"",
        "/tmp_bt/astra/auto.cfg": (
            b"# Auto-enable test config\n"
            b"Mod01.mod\n"
            b"  mod12  \r\n"
            b"Synthetic Mod 19\n"
        ),
        "/proc/self/maps": (
            b"05d18000-06a00000 r-xp 00000000 00:01 1 /usr/lib/libObj.so\n"
            b"155e6000-16100000 r-xp 00000000 00:01 2 /usr/lib/viewUnified2.so\n"
            b"05660000-05663000 r-xp 00000000 00:01 3 /usr/lib/libtestcmd.so\n"
        ),
    }
    mod_names = []
    for i in range(1, 21):
        fname = f"Mod{i:02d}.mod"
        dname = f"Synthetic Mod {i:02d}"
        vfs[f"/tmp_bt/mods/{fname}"] = make_dummy_smod_v2(dname)
        mod_names.append(fname)

    # Test across 3 different core load bases!
    for core_base in (0x38000000, 0x42000000, 0x61000000):
        mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        SHIM_SLOT = 0x05662800
        SHIM_VA   = 0x31000000
        V1_ANCHOR = 0x155E6000 + 0xA8DF9C
        SCRATCH   = 0x32000000
        RET       = 0x33000000
        STK       = 0x50000000

        mu.mem_map(core_base, (len(code) + 0xFFF) & ~0xFFF)
        mu.mem_write(core_base, code)
        mu.mem_map(0x05660000, 0x4000)
        mu.mem_map(0x05D18000, 0x900000)  # libObj.so (for mtl_present probe)
        mu.mem_map(SHIM_VA, 0x1000)
        mu.mem_map(V1_ANCHOR & ~0xFFF, 0x2000)
        mu.mem_map(SCRATCH, 0x4000)
        mu.mem_map(RET, 0x1000)
        mu.mem_map(STK - 0x8000, 0x8000)

        # Populate ShimState & publish pointer at SHIM_SLOT
        shim_hdr = struct.pack("<IIIIIIIII", 0x4853324D, fnv, core_base, 1, 0, 0, 0, 0, 0x3159414C)
        mu.mem_write(SHIM_VA, shim_hdr)
        mu.mem_write(SHIM_SLOT, struct.pack("<I", SHIM_VA))

        next_mmap = [0x64000000]
        fds: dict[int, tuple[str, int, bytes]] = {}
        next_fd = [10]

        def read_cstr(addr):
            out = bytearray()
            while True:
                b = mu.mem_read(addr, 1)[0]
                if b == 0:
                    break
                out.append(b)
                addr += 1
            return out.decode("ascii", errors="replace")

        def make_dirents(entries):
            out = bytearray()
            for idx, nm in enumerate(entries, 1):
                nb = nm.encode("ascii") + b"\x00"
                rec = (19 + len(nb) + 7) & ~7
                chunk = struct.pack("<QQHB", idx, idx, rec, 8) + nb
                chunk = chunk.ljust(rec, b"\x00")
                out.extend(chunk)
            return bytes(out)

        def hook_intr(uc, intno, user_data):
            nr = uc.reg_read(UC_ARM_REG_R7)
            r0 = uc.reg_read(UC_ARM_REG_R0)
            r1 = uc.reg_read(UC_ARM_REG_R1)
            r2 = uc.reg_read(UC_ARM_REG_R2)
            if nr == 5:  # open
                p = read_cstr(r0)
                if p == "/tmp_bt/mods":
                    fd = next_fd[0]; next_fd[0] += 1
                    fds[fd] = (p, 0, make_dirents(mod_names))
                    uc.reg_write(UC_ARM_REG_R0, fd)
                elif p in vfs:
                    fd = next_fd[0]; next_fd[0] += 1
                    fds[fd] = (p, 0, vfs[p])
                    uc.reg_write(UC_ARM_REG_R0, fd)
                else:
                    uc.reg_write(UC_ARM_REG_R0, -2 & 0xFFFFFFFF)
            elif nr == 3:  # read
                if r0 in fds:
                    p, pos, data = fds[r0]
                    chunk = data[pos : pos + r2]
                    mu.mem_write(r1, chunk)
                    fds[r0] = (p, pos + len(chunk), data)
                    uc.reg_write(UC_ARM_REG_R0, len(chunk))
                else:
                    uc.reg_write(UC_ARM_REG_R0, -9 & 0xFFFFFFFF)
            elif nr == 4:  # write
                uc.reg_write(UC_ARM_REG_R0, r2)
            elif nr == 6:  # close
                fds.pop(r0, None)
                uc.reg_write(UC_ARM_REG_R0, 0)
            elif nr == 19:  # lseek
                if r0 in fds:
                    p, _, data = fds[r0]
                    fds[r0] = (p, r1, data)
                    uc.reg_write(UC_ARM_REG_R0, r1)
                else:
                    uc.reg_write(UC_ARM_REG_R0, -9 & 0xFFFFFFFF)
            elif nr == 217:  # getdents64
                if r0 in fds:
                    p, pos, data = fds[r0]
                    chunk = data[pos : pos + r2]
                    mu.mem_write(r1, chunk)
                    fds[r0] = (p, pos + len(chunk), data)
                    uc.reg_write(UC_ARM_REG_R0, len(chunk))
                else:
                    uc.reg_write(UC_ARM_REG_R0, 0)
            elif nr == 192:  # mmap2
                sz = (r1 + 0xFFF) & ~0xFFF
                addr = next_mmap[0]
                next_mmap[0] += sz + 0x1000
                mu.mem_map(addr, sz)
                uc.reg_write(UC_ARM_REG_R0, addr)
            elif nr in (91, 125, 241, 242, 0x0F0002):
                uc.reg_write(UC_ARM_REG_R0, 0)
            else:
                raise AssertionError(f"Unexpected core syscall {nr:#x}")

        mu.hook_add(UC_HOOK_INTR, hook_intr)

        def call_thumb(fn_addr, a0=0, a1=0, a2=0, a3=0):
            mu.reg_write(UC_ARM_REG_R0, a0)
            mu.reg_write(UC_ARM_REG_R1, a1)
            mu.reg_write(UC_ARM_REG_R2, a2)
            mu.reg_write(UC_ARM_REG_R3, a3)
            mu.reg_write(UC_ARM_REG_SP, STK - 0x100)
            mu.reg_write(UC_ARM_REG_LR, RET | 1)
            mu.emu_start(fn_addr | 1, RET)
            return mu.reg_read(UC_ARM_REG_R0)

        # 1. core_init(ShimState*)
        rc = call_thumb(core_base + init_off, SHIM_VA)
        assert rc == 0, f"core_init failed rc={rc} at base {core_base:#x}"

        # 2. Verify MAPI ("MAPI", ver=1) & A2BT ("A2BT", ver=1)
        mapi_magic, mapi_ver, fn_count, fn_info, _, _, fn_toggle, _, _ = struct.unpack_from("<9I", mu.mem_read(SHIM_VA + 0x100, 36))
        assert mapi_magic == 0x4950414D and mapi_ver == 1
        a2_magic, a2_ver, fn_auto_boot, fn_rescan = struct.unpack_from("<4I", mu.mem_read(SHIM_VA + 0x140, 16))
        assert a2_magic == 0x54423241 and a2_ver == 1 and fn_auto_boot and fn_rescan

        # 3. Call auto_boot() -> rescans all 20 mods (>16 cap!) + auto-enables exact 3 from AUTO.CFG!
        enabled_n = call_thumb(fn_auto_boot)
        assert enabled_n == 3, f"Expected 3 auto-enabled mods, got {enabled_n}"
        cnt = call_thumb(fn_count)
        assert cnt == 20, f"Expected 20 mods (>16 cap!), got {cnt}"

        enabled_names = []
        for i in range(cnt):
            ok = call_thumb(fn_info, i, SCRATCH, SCRATCH + 0x40)
            assert ok == 1
            nm = bytes(mu.mem_read(SCRATCH, 32)).split(b"\x00", 1)[0].decode("ascii")
            en, err, flg, subc = mu.mem_read(SCRATCH + 0x40, 4)
            assert err == 0
            if en:
                enabled_names.append(nm)
        assert enabled_names == ["Synthetic Mod 01", "Synthetic Mod 12", "Synthetic Mod 19"], f"Got {enabled_names}"

        # 4. Second auto_boot() call is idempotent (returns 0)
        assert call_thumb(fn_auto_boot) == 0

    print("  [PASS] astra_core.bin verified at 3 bases: 20/48 mods, MAPI v1, A2BT v1, AUTO.CFG auto-enable!")


def main():
    test_loader_ctor()
    test_trampolines()
    test_core_48_mods_and_autoboot()
    print("\nALL ASTRALOADER V2 UNICORN ARMv7 CHECKS PASSED!")


if __name__ == "__main__":
    main()
