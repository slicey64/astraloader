"""Stand-in for the helpers of bionz-x-research d4d4581 tests/test_opengate_7m3_mod.py that
src/opengate_7m3/test_opengate_7m3_unicorn.py imports (the original is not on this Mac). Written from the way that test
uses them: a 4.04 stock image, the unit table read from og_avcam_sites.h, and an ARM machine that serves the mod's
system calls. Not upstream code."""
import os
import pathlib
import re
import struct

import unicorn.arm_const as A
from unicorn import (Uc, UC_ARCH_ARM, UC_HOOK_INTR, UC_HOOK_MEM_WRITE_PROT, UC_MODE_THUMB, UC_PROT_ALL, UC_PROT_READ,
                     UC_PROT_WRITE)

SRC = pathlib.Path(os.environ["OG_SRC"])
AVCAM = pathlib.Path(os.environ["AVCAM"])
PA0, END, FILE_PA = 0x02E68000, 0x048C6000, 0x035C6000
NTSC, PAL = 1, 2
MOD_BASE, STACK, STOP, MAPS = 0x10000000, 0x20100000, 0x30000000, 0x40000000
_BIT = {"A2": 0, "A3": 1, "B": 2, "A3p": 3, "A3r": 4, "A3s": 5, "A3rL": 8, "D1": 9, "A3rL17": 11, "R739": 13, "R731": 14,
        "R726": 15}


def _table():
    t = (SRC / "og_avcam_sites.h").read_text()
    row = r"\{(0x[0-9a-f]+)u, (0x[0-9a-f]+)u, (0x[0-9a-f]+)u, (\d), (\d+), (0x[0-9a-f]+), (\d)\}"
    return [dict(zip(("pa", "stock", "target", "width", "sys", "modes", "cls"), (int(x, 0) for x in m)))
            for m in re.findall(row, t)]


_UNITS = _table()
assert len(_UNITS) == 1268


def inputs():
    return None, None, {"units": _UNITS}


def units_of(mode, sysn):
    b = _BIT[mode]
    return [u for u in _UNITS if u["modes"] >> b & 1 and u["sys"] in (0, sysn)]


_stock = None


def stock_image():
    """av-cam.bin at its place in the RTOS memory, plus the rows the camera builds at boot (the table's stock values;
    with them all 46 checksums of the table match) and the 59.94 timing rows the mod reads the TV system from."""
    global _stock
    if _stock is None:
        img = bytearray(END - PA0)
        fw = AVCAM.read_bytes()
        img[FILE_PA - PA0:FILE_PA - PA0 + len(fw)] = fw
        for u in _UNITS:
            img[u["pa"] - PA0:u["pa"] - PA0 + u["width"]] = u["stock"].to_bytes(u["width"], "little")
        struct.pack_into("<I", img, 0x04200D28 - PA0, 525)
        struct.pack_into("<I", img, 0x04200CB0 - PA0, 1)
        _stock = bytes(img)
    return bytearray(_stock)


def first_diff(a, b):
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return f"first difference at PA {PA0 + i:#x}: {x:02x} != {y:02x}"
    return "equal"


def parse_mod(blob):
    raise NotImplementedError("the test replaces this")


class ArmMachine:
    def __init__(self, blob, img, _mpr):
        self.m = parse_mod(blob)
        self.img, self.log, self.fds, self.live = img, b"", {}, {}
        self.max_live, self.prots, self.write_faults, self._next = 0, [], [], MAPS
        mu = self.mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        size = (len(self.m["code"]) + self.m["bss"] + 0xFFF) & ~0xFFF
        mu.mem_map(MOD_BASE, size)
        mu.mem_write(MOD_BASE, self.m["code"])
        mu.mem_map(STACK - 0x40000, 0x41000)
        mu.mem_map(STOP, 0x1000)
        mu.hook_add(UC_HOOK_INTR, self._svc)
        mu.hook_add(UC_HOOK_MEM_WRITE_PROT, self._wprot)

    def _wprot(self, mu, access, addr, size, value, ud):
        self.write_faults.append(addr)
        return False

    def run(self, entry, cfg, reason=1):
        mu = self.mu
        mu.mem_write(MOD_BASE + len(self.m["code"]) + 4, bytes(cfg))
        mu.reg_write(A.UC_ARM_REG_SP, STACK)
        mu.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        mu.reg_write(A.UC_ARM_REG_R0, reason)
        mu.reg_write(A.UC_ARM_REG_R1, reason)
        self.log = b""
        mu.emu_start((MOD_BASE + (entry & ~1)) | 1, STOP, count=400_000_000)
        assert mu.reg_read(A.UC_ARM_REG_PC) & ~1 == STOP, "did not return"
        assert not self.live, "a camera page stayed mapped"
        return self.log.decode()

    def _svc(self, mu, i, ud):
        nr = mu.reg_read(A.UC_ARM_REG_R7)
        r = [mu.reg_read(x) for x in (A.UC_ARM_REG_R0, A.UC_ARM_REG_R1, A.UC_ARM_REG_R2, A.UC_ARM_REG_R3,
                                      A.UC_ARM_REG_R4, A.UC_ARM_REG_R5)]
        ret = 0
        if nr == 5:
            path = bytes(mu.mem_read(r[0], 64)).split(b"\0", 1)[0].decode()
            data = {"/dev/mem": b"", "/tmp_bt/mods/opengate_7m3.log": b"", "/proc/self/maps": b"",
                    "/sys/module/mmap/parameters/debug": b"0\n"}.get(path)
            if data is None:
                ret = -2
            else:
                ret = 3
                while ret in self.fds:
                    ret += 1
                self.fds[ret] = [path, data, 0]
        elif nr == 3:
            f = self.fds[r[0]]
            assert f[0] != "/dev/mem", "read() on /dev/mem"
            b = f[1][f[2]:f[2] + min(r[2], 100)]
            f[2] += len(b)
            mu.mem_write(r[1], b)
            ret = len(b)
        elif nr == 4:
            assert self.fds[r[0]][0].endswith(".log"), self.fds[r[0]]
            self.log += bytes(mu.mem_read(r[1], r[2]))
            ret = r[2]
        elif nr == 6:
            del self.fds[r[0]]
        elif nr == 192:
            assert self.fds[r[4]][0] == "/dev/mem" and r[1] == 4096 and r[2] in (1, 3) and r[3] == 1, r
            pa = r[5] << 12
            assert PA0 <= pa < END, hex(pa)
            va, self._next = self._next, self._next + 0x2000
            mu.mem_map(va, 0x1000, UC_PROT_ALL)
            mu.mem_write(va, bytes(self.img[pa - PA0:pa - PA0 + 0x1000]))
            mu.mem_protect(va, 0x1000, UC_PROT_READ | (UC_PROT_WRITE if r[2] == 3 else 0))
            self.live[va] = (pa, r[2])
            self.prots.append(r[2])
            self.max_live = max(self.max_live, len(self.live))
            ret = va
        elif nr == 91:
            pa, prot = self.live.pop(r[0])
            assert r[1] == 4096
            if prot == 3:
                self.img[pa - PA0:pa - PA0 + 0x1000] = bytes(mu.mem_read(r[0], 0x1000))
            mu.mem_unmap(r[0], 0x1000)
        elif nr in (241, 242, 0xF0002, 125):
            pass
        else:
            raise AssertionError(f"unexpected syscall {nr}")
        mu.reg_write(A.UC_ARM_REG_R0, ret & 0xFFFFFFFF)
