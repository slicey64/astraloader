#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A simulated camera (../cinema_common/kit_sim.py) that also has a stabiliser chip. Real, running on their own code: Sony's sending of
changed settings (av-cam 0x6386d6fc, once per picture, on the very memory that the mod writes), the chip's receiver (0x8eaa) and
the chip's choice and loading of a set of motor numbers (0x9486). Played: when they run, and the chip's packets, which are those that
Motion Log recorded on the real camera (six clips), or made up."""
import math
import pathlib
import struct
import sys

ME = pathlib.Path(__file__).resolve().parent
LABDIR = ME.parents[2]
sys.path[:0] = [str(ME.parent / "cinema_common")]
from kit_sim import *  # noqa: E402,F403
from kit_tests import *  # noqa: E402,F403
from kit_sim import Kit  # noqa: E402
import kit_tests  # noqa: E402
import camera_sim  # noqa: E402
import unicorn as uc  # noqa: E402
from unicorn.arm_const import *  # noqa: E402,F403

sys.path[:0] = [str(LABDIR / p) for p in ("t/gyro_fast", "t/gyro_rate", "t/wobfix")]
import bk  # noqa: E402
from h8x import H8  # noqa: E402

MOD = pathlib.Path(os.environ.get("MOD_PATH", ME / "build/WobbleFix.mod"))
PICTURE = 1001 / 60                                                    # ms
VA = 0x60000000
LIST = 0x046FB9F4                                                      # copies, one word per page; what was sent: +0x5c
PLACE = 0x0475128E                                                     # offset, page
CHIP = {1: 0x13100, 4: 0x13100, 2: 0x13200, 5: 0x13200, 3: 0x13500, 6: 0x13500, 15: 0x13300, 16: 0x13300, 19: 0x13400}
PAGES = {n: bk.item(0x170000 + n)[1] for n in range(22)}
COPY = {n: struct.unpack_from("<I", RAM, LIST - RAM_LO + 4 * n)[0] - VA for n in range(22)}
SENT = {n: struct.unpack_from("<I", RAM, LIST - RAM_LO + 0x5C + 4 * n)[0] - VA for n in range(22)}
CALM, SONY = bytes((6, 6, 4, 14, 14, 10)), bytes((20, 22, 15, 10, 8, 6))
PACKETS = 0x040BD9B0


class Sender:
    """Sony's program, on the camera's own memory."""
    def __init__(self, ram):
        u = self.u = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        u.mem_map_ptr(RAM_LO + VA, RAM_HI - RAM_LO, uc.UC_PROT_ALL, ctypes.addressof(ram))
        u.mem_map(0x70000000, 0x30000)

    def picture(self):
        """None, or (page, offset, four bytes): what goes to the chip with this picture."""
        u, out = self.u, 0x70000000
        u.mem_write(out, bytes(16))
        for r, v in ((UC_ARM_REG_R0, out), (UC_ARM_REG_R1, out + 1), (UC_ARM_REG_R2, out + 2), (UC_ARM_REG_R3, out + 6), (UC_ARM_REG_SP, 0x70018000), (UC_ARM_REG_LR, 0x70020001)):
            u.reg_write(r, v)
        u.emu_start(0x6386D6FD, 0x70020000, count=400000)
        assert u.reg_read(UC_ARM_REG_PC) == 0x70020000
        o = bytes(u.mem_read(out, 7))
        return (o[0], o[1], o[2:6]) if o[6] == 0xFF else None


class Chip:
    """The stabiliser chip's own program with Sony's settings."""
    WORDS = range(0xFF3FB000, 0xFF3FC000)                              # the motors' control loop: its numbers and its program

    def __init__(self, copies):
        self.start(copies)

    def start(self, copies):
        """Power on: Sony's program sends its copies of all pages (0x6387d1c0)."""
        h = self.h = H8()
        for i, b in enumerate(h.rom[0x109AC:0x10D3A]):                 # the chip's own start-up copies this (0x10998)
            h.mem[0x11E9C + i] = b
        for n, at in sorted(CHIP.items()):
            for i, b in enumerate(copies[n]):
                h.mem[at + i] = b
        h.mem[0x12145] = 4
        self.wants, self.seen = 2, []                                  # the set that Sony's program asks for: 2, 1 for the jump to the centre, 0 long lens
        self.step()

    def told(self, page, off, four):
        for i, b in enumerate((page, off, 0xFF, *four)):
            self.h.mem[0x13880 + 0x2D + i] = b
        self.h.call(0x8EAA)
        self.h.mem[0x13880 + 0x2F] = 0

    def step(self):
        self.h.p("r0l", self.wants)
        self.h.call(0x9486)
        n = self.numbers()
        if not self.seen or self.seen[-1] != n:
            self.seen.append(n)

    def numbers(self):
        """What the motors run with now: strength, integral, forward, damping, as the settings page writes them."""
        h, s = self.h, lambda v: v - 2 ** 32 if v >> 31 else v
        f = lambda a, k: tuple(round(s(h.rd(a + 4 * i, 4)) / k) for i in range(3))
        return f(0xFF3FB130, 4096) + f(0xFF3FB140, 16) + f(0xFF3FB160, 65536) + f(0xFF3FB170, 65536)

    def loop(self): return {a: self.h.mem[a] for a in self.WORDS if a in self.h.mem}
    def page(self, n): return bytes(self.h.rb(CHIP[n] + i) for i in range(256))


def packet(half):
    v = 0
    for x in half[:63]:
        v ^= x & 0xFFFF
    return struct.pack(">64H", *[x & 0xFFFF for x in half[:63]], v ^ 0x0F0F)


class Made:
    """Packets of a made-up movement. swing: um at the picture's edge 47.35 mm off its middle; buzz: um to and fro."""
    def __init__(self, swing=0.0, hz=22.0, buzz=0.0, at=160.0, code=0, words=0):
        self.swing, self.hz, self.buzz, self.at, self.code, self.words = swing, hz, buzz, at, code, words

    def __call__(self, k, w):
        t, h = (k + w / 4) * PICTURE / 1000, [0] * 64
        slow = 300 * math.sin(2 * math.pi * 1.1 * t)
        turn = slow + self.swing / 0.1831 * math.sin(2 * math.pi * self.hz * t)
        fast = self.buzz / 0.1831 * math.sin(2 * math.pi * self.at * t)
        h[1] = k & 0xFFFF                                              # the running number: no packet is like the one before
        h[0x30 // 2], h[0x32 // 2] = round(200 * math.sin(5 * t) + fast), round(150 * math.cos(4 * t))
        if w == 1:
            h[0x48 // 2], h[0x4C // 2], h[2] = round(slow) + 0x8000, round(turn) + 0x8000, self.words
        if w == 3:
            h[0x1C // 2] = 0x3100 | self.code
        return packet(h)


class Clip:
    """The packets that Motion Log took down on the real camera."""
    def __init__(self, name):
        os.chdir(LABDIR)
        sys.path[:0] = [str(LABDIR / "t/follow")]
        import data
        o = data.load(name)
        self.pk = {w: {int(round(x - .25 - w / 4)): [int(q) for q in v] for x, v in zip(*o.pk[w])} for w in range(4)}     # 0, 1, 2, 3 of a picture in this order
        self.first = max(min(q) for q in self.pk.values())
        self.length = min(max(q) for q in self.pk.values()) - self.first

    def __call__(self, k, w):
        h = self.pk[w].get(self.first + k)
        if h is None:
            return None
        h = list(h)
        h[1] = k
        return packet(h)


class World(Kit):
    """rest: pictures (and with them the talk between camera and chip) stop while a menu is open. jiffy: Linux wakes a thread every 10 ms."""
    rest, dead, jiffy = False, False, 10

    def __init__(self, mods, source=None, others=None, **k):
        self.source, self.k, self.next, self.sent, self.before, self.quarter = source or Made(), 0, 1003.0, [], None, 0
        super().__init__(mods, **k)
        for n in range(22):
            self.poke(COPY[n], PAGES[n])
            self.poke(SENT[n], PAGES[n])
        self.poke(COPY[21] + 0x48, b"\1\2\3\4")                        # the one difference that Sony never sent
        self.poke(PLACE, struct.pack("<HH", 0xFFFF, 22))                # as in the virtual camera, where Sony's program really runs
        self.sony, self.chip = Sender(self.ram), Chip(PAGES)
        self.stock, self.stock_loop, self.chip.seen = self.camera_side(), self.chip.loop(), []

    def camera_side(self):
        return self.phys(0x0467E000, 0x3000), self.phys(LIST, 0xC0), self.phys(PLACE, 4)

    def _svc(self, u, intno, x):
        super()._svc(u, intno, x)
        if self.napping and u.reg_read(R[7]) == 162:
            self.napping = ((self.now + self.napping) // self.jiffy + 1) * self.jiffy - self.now

    def _others(self, ms):
        end = self.now + ms
        while self.next <= end:
            super()._others(max(0, math.ceil(self.next) - self.now))
            if not (self.dead or self.rest and self.menu_open):
                self.talk()
            self.quarter = (self.quarter + 1) % 4
            self.k += not self.quarter
            self.next += PICTURE / 4
        super()._others(end - self.now)

    def talk(self):
        b = self.source(self.k, self.quarter)
        if b:
            self.poke(PACKETS + 128 * self.quarter, b)
        if self.quarter == 0:
            if self.before:
                self.before(self)
            x = self.sony.picture()
            if x:
                self.sent.append((round(self.now), *x))
                self.chip.told(*x)
        self.chip.step()                                               # 2000 a second in the chip; only what was told can change anything

    def restart_chip(self): self.chip.start({n: self.phys(COPY[n], 256) for n in CHIP})


def camera(mod=MOD, auto=True, values=None, start=1200, others=None, **k):
    """As in kit_tests.py, with a chip."""
    return kit_tests.camera(mod, auto=auto, values=values, start=start, others=others, **k)


camera_sim.STUB_AT[VIEW + 0x2EDDB2] = lambda c: c.ret(c.phys(T_REC, 1)[0])     # WrapperSettingUtil::isMovieRecording: Motion Log asks it
kit_tests.Kit = World                                                  # everything that is tested there gets the chip too
S2_SONY, S2_CALM = (12, 14, 8, 20, 22, 15, 10, 8, 6, -17, -17, -12), (12, 14, 8, 6, 6, 4, 14, 14, 10, -17, -17, -12)
S1_SONY, S0_SONY = (15, 13, 18, 6, 6, 4, 8, 8, 8, -23, -18, -18), (5, 5, 5, 4, 3, 4, 6, 5, 5, -10, -9, -7)
