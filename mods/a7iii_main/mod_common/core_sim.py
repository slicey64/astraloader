"""The shipped loader (components/core.bin) next to a mod in that mod's Unicorn test.

Runs the loader's own machine code on a record of one mod: enable_loaded(), toggle() and state_text(), the function
that makes the MODS page's text. Two loaders are known: the one of the 2026-12-22 pack (its places are written down here and
belong to exactly one core.bin, so its SHA-256 is checked first) and src/loader_big (its build writes core.json next to core.bin).
CORE_BIN = path of core.bin (default: components/core.bin of this tree).
"""
import hashlib
import json
import os
import pathlib
import struct

import unicorn.arm_const as A

CORE_BIN = pathlib.Path(os.environ.get("CORE_BIN", pathlib.Path(__file__).resolve().parents[2] / "components" / "core.bin"))
HEADER = 20                                     # MLCR header before the code
BLOB = CORE_BIN.read_bytes()
SHA = hashlib.sha256(BLOB).hexdigest()
if SHA.startswith("3795031f"):
    ENABLE, TOGGLE, STATE = 0x1A16, 0x1ADC, 0x0866   # enable_loaded(Mod *), toggle(Mod *), state_text(Mod *)
    VERSION, REC_SIZE, STATE_SIZE, REC0 = 4, 0x644, 0x14000, 0x528     # the loader's one block: "2CTX", version, number of records, records
else:
    J = json.loads(CORE_BIN.with_suffix(".json").read_text())
    assert J["sha256"] == SHA, f"{CORE_BIN}: core.json belongs to another build"
    ENABLE, TOGGLE, STATE = J["enable_loaded"], J["toggle"], J["state_text"]
    VERSION, REC_SIZE, STATE_SIZE, REC0 = 0x4C00007, 0x650, 0x3B000, 0xB84
ROOM = (len(BLOB) + 0xFFF) & ~0xFFF


class CoreSim:
    BASE, REC, FD = 0x0D100000, 0x0D200000 + REC0, 0x60

    def __init__(self, mu, stop, sp, name, code_va, code_len, bss_len, on, off, flags, kind=2):
        self.mu, self.stop, self.sp, self.code_va = mu, stop, sp, code_va
        mu.mem_map(self.BASE, ROOM)
        mu.mem_write(self.BASE, BLOB[HEADER:])
        self.block = self.REC - REC0
        mu.mem_map(self.block, STATE_SIZE)
        mu.mem_write(self.block, struct.pack("<3I", 0x58544332, VERSION, 1))
        rec = bytearray(REC_SIZE)
        rec[0:len(name)] = name.encode()
        rec[0x8C], rec[0x8F], rec[0x91] = kind, flags & 0xFF, 1          # kind, flags, present; no hooks here
        struct.pack_into("<3I", rec, 0x94, code_len, bss_len, code_va)
        struct.pack_into("<2I", rec, 0xA8, on, off)
        mu.mem_write(self.REC, bytes(rec))
        self.log = b""

    def owns(self, pc):
        return self.BASE <= pc < self.BASE + ROOM

    def mapped(self, addr, size):
        """msync's question about the loader's block."""
        return self.block <= addr and addr + size <= self.block + STATE_SIZE

    def hook(self, addr, stock, own):
        """One hook of the mod, as load() leaves it in the record (the mod's bytes with the address already in them).
        The caller has mapped the place and written Sony's bytes there."""
        n = self.byte(0x90)
        self.mu.mem_write(self.REC + 0xB4 + 0x28 * n, struct.pack("<IBB2x16s16s", addr, len(stock), 0xFF, stock, own))
        self.mu.mem_write(self.REC + 0x90, bytes([n + 1]))

    def move(self, index, count):
        """The MODS tab was opened again and the list is in another order: our record is now number `index` of `count`."""
        raw = bytes(self.mu.mem_read(self.REC, REC_SIZE))
        self.mu.mem_write(self.REC, bytes(REC_SIZE))
        self.REC = self.block + REC0 + index * REC_SIZE
        self.mu.mem_write(self.REC, raw)
        self.mu.mem_write(self.block + 8, struct.pack("<I", count))

    def byte(self, off):
        return self.mu.mem_read(self.REC + off, 1)[0]

    def name(self):
        """The mod's name as the list shows it."""
        return bytes(self.mu.mem_read(self.REC, 32)).split(b"\0", 1)[0].decode()

    def svc(self, mu):
        """The loader's own system calls: its log file, unprotecting a place, cache flushes on every core."""
        nr = mu.reg_read(A.UC_ARM_REG_R7)
        if nr == 4:
            self.log += bytes(mu.mem_read(mu.reg_read(A.UC_ARM_REG_R1), mu.reg_read(A.UC_ARM_REG_R2)))
        elif nr not in (5, 6, 19, 125, 241, 242, 0xF0002):
            raise AssertionError(f"loader: unexpected syscall {nr}")
        mu.reg_write(A.UC_ARM_REG_R0, {5: self.FD, 4: mu.reg_read(A.UC_ARM_REG_R2)}.get(nr, 0))

    def call(self, fn):
        mu = self.mu
        mu.reg_write(A.UC_ARM_REG_R0, self.REC)
        mu.reg_write(A.UC_ARM_REG_SP, self.sp)
        mu.reg_write(A.UC_ARM_REG_LR, self.stop | 1)
        mu.ctl_flush_tb()                                                                  # two Unicorn quirks: stale blocks
        mu.reg_write(A.UC_ARM_REG_CPSR, mu.reg_read(A.UC_ARM_REG_CPSR) & ~0x0600FC00)       # and left-over IT bits
        mu.emu_start((self.BASE + fn) | 1, self.stop)
        return mu.reg_read(A.UC_ARM_REG_R0)

    def call_mod(self, off, arg):
        """A function of the mod itself, as the loader calls it (submenu cfg: arg 2)."""
        mu = self.mu
        mu.reg_write(A.UC_ARM_REG_R0, arg)
        mu.reg_write(A.UC_ARM_REG_SP, self.sp)
        mu.reg_write(A.UC_ARM_REG_LR, self.stop | 1)
        mu.emu_start((self.code_va + off) | 1, self.stop)

    def enable(self):
        self.call(ENABLE)

    def toggle(self):
        self.call(TOGGLE)

    def press(self):
        """One press on the mod's line, then what the page prints. For an ON the loader's toggle() reads the .mod file
        again before enable_loaded(); here the code is in place already, so only the second half runs."""
        (self.toggle if self.mu.mem_read(self.REC + 0x8D, 1)[0] else self.enable)()
        return self.state()

    def state(self):
        """What the MODS page prints behind the mod's name."""
        p = self.call(STATE)
        return bytes(self.mu.mem_read(p, 32)).split(b"\0", 1)[0].decode()
