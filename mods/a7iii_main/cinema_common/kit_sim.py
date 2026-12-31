#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The simulated camera of the Button mods (../button_keys/camera_sim.py), with what the mods on lab_kit.h need besides:
Sony's file library and memory cards, photos, the exposure settings, the light meter's histogram and the motion numbers.
Sony's code is real except for the functions named in STUB_AT here and there; those are played by this file."""
import os
import pathlib
import struct
import sys

FSYS = 0x05200000
os.environ["SIM_LIBS"] = f"libInfraFsys.so@{FSYS:x}"
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "button_keys"))
from camera_sim import *  # noqa: E402,F403
import camera_sim  # noqa: E402

DRIVES = WORLD + 0x30000                                               # the records of the drives, 0x1000 each
NAMES = WORLD + 0x38000
DEVICE = {"nand": b"/dev/nflasha10\0", "mmc": b"/dev/mmca1\0", "mmcb": b"/dev/mmcb1\0"}
TV = [30, 25, 20, 15, 13, 10, 8, 6, 5, 4, 3.2, 2.5, 2, 1.6, 1.3, 1, .8, .6, .5, .4] + \
     [1 / x for x in (3, 4, 5, 6, 8, 10, 13, 15, 20, 25, 30, 40, 50, 60, 80, 100, 125, 160, 200, 250, 320, 400, 500, 640, 800, 1000, 1250, 1600,
                      2000, 2500, 3200, 4000, 5000, 6400, 8000)]       # in thirds, as Sony names them


class Kit(Cam):
    """cards: device names of drive D, E; clips: (name, when, drive). when: FAT date << 16 | time."""
    def __init__(self, mods, cards=("mmc",), clips=(("C0011.MP4", 100, "D"),), **k):
        self.clips, self.cards, self.made, self.opened, self.search, self.locked = list(clips), cards, {}, {}, {}, False
        self.photos, self.takes, self.no_photo = [], [], False
        super().__init__(mods, **k)
        for i, dev in enumerate(("nand",) + tuple(cards)):
            self.w32(FSYS + 0xA99B8 + 4 * (2 + i), DRIVES + 0x1000 * i)
            self.u.mem_write(DRIVES + 0x1000 * i + 0x954, DEVICE[dev])

    # ---------------- the memory card ----------------
    def f_drives(self): return (1 << (3 + len(self.cards))) - 4         # C (inside the camera), D, E

    def f_first(self):
        p, buf = self.text(self.arg(0)), self.arg(2)
        assert self.arg(1) == 0x80 and p[1:] == ":/PRIVATE/M4ROOT/CLIP/*.MP4", p
        self.search[buf] = iter([c for c in self.clips if c[2] == p[0]])
        return self._next(buf)

    def _next(self, buf):
        c = next(self.search[buf], None)
        if c is None:
            return 2
        self.u.mem_write(NAMES, c[0].encode() + b"\0")
        self.w32(buf, NAMES)
        self.u.mem_write(buf + 0x14, struct.pack("<HH", c[1] >> 16, c[1] & 0xFFFF))
        return 0

    def f_mkdir(self): self.made[self.text(self.arg(0))] = None; return 0

    def f_open(self):
        p, flags = self.text(self.arg(0)), self.arg(2)
        assert flags == 6 and p[1:3] == ":/", (p, flags)
        if self.locked:
            return 0x80000001
        n = 100 + len(self.opened)
        self.opened[n], self.made[p] = p, b""
        self.w32(self.arg(1), n)
        return 0

    def f_write(self):
        p, n = self.opened[self.arg(0)], self.arg(2)
        self.made[p] += bytes(self.u.mem_read(self.arg(1), n))
        return n

    def f_close(self): self.opened[self.arg(0)] = None; return 0

    def film(self, ms, clip=None, when=None, drive="D"):
        """A recording: the red button, ms later the red button again; the clip stands on the card right after."""
        self.record(True)
        self.go(ms)
        self.record(False)
        if clip:
            self.clips.append((clip + ".MP4", when, drive))
        return self

    def press(self, ident, ms=80, after=0):
        self.key(ident, True)
        self.go(ms)
        self.key(ident, False)
        return self.go(after) if after else self


def _of(name): return lambda c: c.ret(getattr(c, name)())


camera_sim.STUB_AT.update({FSYS + at: _of(n) for at, n in ((0x17DD0, "f_drives"), (0x194D8, "f_first"), (0x19ECC, "f_mkdir"), (0x1BFE4, "f_open"),
                                                          (0x18810, "f_write"), (0x183E8, "f_close"))})
camera_sim.STUB_AT[FSYS + 0x19694] = lambda c: c.ret(c._next(c.arg(0)))


def tested(tests, args):
    """Runs the named tests, or all: prints one line each and ends with 1 if one failed."""
    import time
    import traceback
    bad = 0
    for t in [t for t in tests if not args or t.__name__ in args or any(a.isdigit() and tests.index(t) % 3 == int(a) - 1 for a in args)]:
        t0 = time.time()
        try:
            t()
            print(f"ok   {t.__name__}  {time.time() - t0:.1f} s", flush=True)
        except Exception:
            bad += 1
            print(f"FAIL {t.__name__}\n{traceback.format_exc(limit=-3)[-1500:]}", flush=True)
    print("ALL OK" if not bad else f"{bad} FAILED")
    sys.exit(bool(bad))
