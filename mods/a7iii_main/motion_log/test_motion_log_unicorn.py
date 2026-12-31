#!/usr/bin/env python3
"""Runs the finished MotionLog.mod (ARM code, as packed) against the real 4.04 libraries and a simulated camera.

The simulated stabiliser writes its list of pictures and its four packets at their real places in time, sometimes only half
of a packet when the mod looks. What the mod saves is read back with tools/motion/motion_gyroflow.py and compared number by
number. Sony's functions are Python stand-ins at their real addresses; the mod's check of them reads the real bytes.
FW_LIB = folder(s) with libObj.so, viewUnified2.so and libInfraFsys.so of firmware 4.04, AVCAM = av-cam.bin.
"""
import math
import os
import pathlib
import random
import re
import struct
import sys

from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_MEM_INVALID, UC_HOOK_MEM_WRITE, UC_MODE_THUMB, Uc
from unicorn import arm_const as A

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools/motion"))
import motion_gyroflow as mg                              # noqa: E402

MOD = pathlib.Path(os.environ.get("MOD_PATH", HERE / "build/MotionLog.mod"))
REF = {"libObj.so": 0x062C0000, "viewUnified2.so": 0x1436C000, "libInfraFsys.so": 0x04C50000}
LIVE = {"libObj.so": 0x09000000, "viewUnified2.so": 0x18000000, "libInfraFsys.so": 0x07000000}


def lib(name):
    for d in os.environ["FW_LIB"].split(":"):
        for p in (pathlib.Path(d) / name, pathlib.Path(d + "2") / name):
            if p.exists():
                return p.read_bytes()
    sys.exit(f"{name} is not in FW_LIB")


RAW = {k: lib(k) for k in REF}
CORE_PAGE = pathlib.Path(os.environ["AVCAM"]).read_bytes()[0x2B1000:0x2B2000]          # 0x63877000 in memory
CODE, HEAP, UI_SP, WK_SP, PAGES, HALT, DEV, BIG = 0x50000000, 0x51000000, 0x52100000, 0x52200000, 0x53000000, 0x5F000000, 0x54000000, 0x60000000
R = [getattr(A, f"UC_ARM_REG_R{i}") for i in range(13)]
SP, LR, PC, TP = A.UC_ARM_REG_SP, A.UC_ARM_REG_LR, A.UC_ARM_REG_PC, A.UC_ARM_REG_C13_C0_3
SRC, DRAW = (HERE / "motion_log.c").read_text(), (HERE.parent / "cinema_common/cinema_draw.h").read_text()
API = list(dict.fromkeys(n for n in re.findall(r"\b([AD]_\w+)\b", re.search(r"enum \{ (A_GE_INST.*?)A_N \};", SRC, re.S).group(1)) if n != "A_CODE"))
REFS = [int(x, 16) for x in re.findall(r"\.word (0x[0-9a-f]+)", (HERE / "motion_log_trampoline.S").read_text())]
assert len(API) == len(REFS) == 20
ADDR = {n: next(r - REF[k] + LIVE[k] for k in sorted(REF, key=REF.get, reverse=True) if r >= REF[k]) for n, r in zip(API, REFS)}
NAMES = {ADDR[n] & ~1: n for n in API if n.startswith("A_")}
hexes = lambda t: [bytes(int(x, 16) for x in g.split(",")) for g in re.findall(r"\{((?:0x[0-9a-f]{2},?){5})\}", t)]
G = dict(zip("0123456789", hexes(DRAW[DRAW.index("g_digits"):DRAW.index("g_alpha")]))) | dict(zip("ABCDEFGHIJKLMNOPQRSTUVWXYZ", hexes(DRAW[DRAW.index("g_alpha"):])))
G |= {c: hexes(re.search(rf"g_{n}\[5\]\s*= (\{{.*?\}})", DRAW).group(1))[0] for c, n in {" ": "space", ":": "colon", "-": "dash", ".": "dot", "/": "slash"}.items()}
LETTER = {v: k for k, v in G.items()}
SHOW, ANGLES, TEST = 0, 1, 2


def parse_mod(raw):
    magic, ver, flags, name, csz, _, bss, on, off, nh = struct.unpack_from("<III32sIIIIII", raw)
    assert magic == 0x444F4D53 and ver == 2 and flags & 4 and flags & 32 and nh == 0, "no hooks, settings page"
    code, pos = bytearray(raw[68:68 + csz]), 68 + csz
    m, nlib, nrel = struct.unpack_from("<IHH", raw, pos)
    pos += 8
    libs = []
    for _ in range(nlib):
        lo, _ = struct.unpack_from("<II", raw, pos)
        libs.append(LIVE[raw[pos + 8:pos + 32].split(b"\0")[0].decode()] - lo)
        pos += 32
    for _ in range(nrel):
        e, = struct.unpack_from("<I", raw, pos)
        pos += 4
        o = e & 0xFFFFFF
        struct.pack_into("<I", code, o, (struct.unpack_from("<I", code, o)[0] + libs[e >> 24]) & 0xFFFFFFFF)
    return dict(name=name.split(b"\0")[0].decode(), code=code, bss=bss, on=on, off=off, tail=raw[pos:])


M = parse_mod(MOD.read_bytes())
SYM = __import__("json").loads((MOD.parent / "symbols.json").read_text())


class Chip:
    """The stabiliser: truth(kind, place among the pictures) for every number; writes the list and the packets when they are due."""

    def __init__(self, fps=59.94, seed=1, move=None, still=False, silent=(), begin=0, rate=None, focal=33):
        self.T, self.rnd, self.move, self.still, self.silent, self.first, self.focal = 1e6 / fps, random.Random(seed), move, still, silent, begin, focal
        self.rate, self.done, self.half, self.torn = rate or round(fps), -1, None, 0

    def value(self, what, x):
        """The same place gives the same number, whenever it is asked for."""
        if self.move and what in ("up", "side", "tilt"):
            return self.move(what, x)
        if self.still and what in ("V", "H", "turn"):
            return 0
        k = {"up": 1, "side": 2, "tilt": 3, "V": 4, "H": 5, "turn": 6, "gx": 7, "gy": 8, "gz": 9, "fine up": 10, "fine side": 11}[what]
        amp = {"tilt": 300, "turn": 3000, "gx": 900, "gz": 900}.get(what, 700)
        return round({"tilt": 1922, "gy": -16100}.get(what, 0) + amp * math.sin(x * 0.11 * (1 + k / 7) + k) + amp / 9 * math.sin(x * 1.9 + k))

    def packet(self, w, x):
        h = [0] * 64
        for f, n in {0: ((0x30, "V"), (0x32, "H"), (0x3A, "turn")), 1: ((0x30, "V"), (0x32, "H"), (0x4A, "tilt"), (0x5A, "gx"), (0x5C, "gy"), (0x5E, "gz")),
                     2: ((0x30, "V"), (0x32, "H")), 3: ((0x30, "V"), (0x32, "H"), (0x0C, "fine up"), (0x0E, "fine side"), (0x2A, "up"), (0x2C, "side"), (0x5C, "tilt"))}[w]:
            h[f // 2] = self.value(n, x) & 0xFFFF
        h[1] = 0x500 + 0x100 * w
        x = 0
        for v in h:
            x ^= v
        h[63] = x ^ 0x0F0F
        return struct.pack(">64H", *h)

    def go(self, cam, us):
        """Everything that came up to `us`. What the mod reads in the middle of a write is half new, half old."""
        if self.half:
            cam.u.mem_write(*self.half)
            self.half = None
        while (self.done + 1) / 4 * self.T <= us:
            self.done += 1
            n, part = divmod(self.done, 4)
            w = (3, 0, 1, 2)[part]
            if w == 3 and "list" not in self.silent:
                v = self.value
                cam.u.mem_write(DEV + 0xFB2 + 20 * (n & 15), struct.pack("<7hB5x", v("up", n), v("side", n), v("tilt", n), self.focal, v("V", n), v("H", n), 0, 0)[:14] + bytes([self.rate, 0, 1, 0, 0, 0]))
                cam.u.mem_write(DEV + 0xFAA, struct.pack("<H", n & 15))
            if "packets" not in self.silent:
                b, at = self.packet(w, self.done / 4), DEV + 0x79B0 + 128 * w
                if (self.done + 1) / 4 * self.T > us and self.rnd.random() < 0.05:
                    cam.u.mem_write(at, b[:64])
                    self.half = (at + 64, b[64:])
                    self.torn += 1
                else:
                    cam.u.mem_write(at, b)


class Dead(Exception):
    pass


class Cam:
    """The mod, Sony's UI thread, the mod's thread, the memory card."""

    def __init__(self, cfg=(1, 0, 0), chip=None, bad=None, no_thread=False, cards=("mmc",), clips=(("C0011.MP4", 100),), us=1_000_000, lag=0, full=False, no_mem=False, rec_name=True):
        u = self.u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        for base, size in ((CODE, 0x100000), (HEAP, 0x100000), (UI_SP - 0x100000, 0x100000), (WK_SP - 0x100000, 0x100000), (PAGES, 0x10000), (HALT, 0x1000), (DEV, 0x10000), (BIG, 0x800000)):
            u.mem_map(base, size)
        for k, b in RAW.items():
            u.mem_map(LIVE[k], (len(b) + 0x400000) & ~0xFFFFF)
            u.mem_write(LIVE[k], b)
        u.mem_write(DEV + 0x8000, CORE_PAGE)
        if bad == "core":
            u.mem_write(DEV + 0x8DC4, b"\0")
        elif bad:
            a = ADDR[bad] & ~1
            u.mem_write(a + 5, bytes([u.mem_read(a + 5, 1)[0] ^ 1]))
        self.chip, self.rnd, self.lag = chip or Chip(), random.Random(3), lag
        u.mem_write(DEV + 0x6D1E + 0x26, struct.pack("<HH", 108, 43))
        self.base = CODE + 0x100
        u.mem_write(self.base, bytes(M["code"]))
        self.st = self.base + ((len(M["code"]) + 3) & ~3)
        self.us0 = us - 1_000_000                          # the chip's time starts one second before
        self.us, self.log, self.maps, self.hub_pages, self.no_thread, self.full, self.no_mem = us, [], {}, PAGES, no_thread, full, no_mem
        self.paint_at, self.thread, self.in_scene, self.stray, self.madvise, self.gave, self.policy = None, None, 0, [], 0, 0, 0
        self.movie, self.files, self.open, self.clips, self.found, self.dirs = 0, {}, {}, list(clips), {}, set()
        self.ge, self.canvas, self.drives = HEAP + 0x100, HEAP + 0x1000, HEAP + 0x8000
        self.cards, self.rects, self.opened = cards, [], 0
        self.w32(ADDR["D_UI_PIPE"], 33)
        u.mem_write(ADDR["D_PAINT_N"], b"\0")
        self.w32(ADDR["D_SCREEN"], 0)
        for i, dev in enumerate(("nand",) + tuple(cards)):
            rec = self.drives + 0x1000 * i
            self.w32(ADDR["D_FSYS"] + 4 * (2 + i), rec)    # drives C, D, E
            u.mem_write(rec + 0x954, {"nand": b"/dev/nflasha10\0", "mmc": b"/dev/mmca1\0", "mmcb": b"/dev/mmcb1\0", "ms": b"/dev/msa1\0"}[dev])
        u.mem_write(self.st, bytes(M["bss"]))
        u.mem_write(self.st, bytes(cfg) + bytes(8 - len(cfg)))
        self.fb = [[0] * 640 for _ in range(480)]
        for k in LIVE:
            u.hook_add(UC_HOOK_CODE, self.sony, begin=LIVE[k], end=LIVE[k] + 0x1FFFFFF)
            u.hook_add(UC_HOOK_MEM_WRITE, self.wrote, begin=LIVE[k], end=LIVE[k] + 0x1FFFFFF)
        u.hook_add(UC_HOOK_MEM_WRITE, self.wrote, begin=HEAP, end=HEAP + 0xFFFFF)
        u.hook_add(UC_HOOK_MEM_WRITE, self.wrote, begin=DEV, end=DEV + 0xFFFF)
        u.hook_add(UC_HOOK_INTR, self.svc)
        u.hook_add(UC_HOOK_MEM_INVALID, self.oops)

    def r32(self, a): return struct.unpack("<I", self.u.mem_read(a, 4))[0]
    def w32(self, a, v): self.u.mem_write(a, struct.pack("<I", v & 0xFFFFFFFF))
    def cstr(self, a): return bytes(self.u.mem_read(a, 60)).split(b"\0")[0].decode()

    def oops(self, u, acc, a, size, val, _): raise Dead(f"{self.who}: access to {a:#x} at pc {u.reg_read(PC) - self.base:#x}")

    def wrote(self, u, acc, a, size, val, _):
        if a not in {self.ge + 0x22C, self.ge + 0x231, ADDR["D_PAINT_N"]}:
            self.stray.append((hex(a), size, val))

    # Sony's functions
    def sony(self, u, pc, size, _):
        name = NAMES.get(pc)
        if not name:
            raise Dead(f"{self.who}: ran into Sony code at {pc:#x}")
        a = [u.reg_read(R[i]) for i in range(4)]
        if self.who == "worker":
            assert name in ("A_OPEN", "A_WRITE", "A_CLOSE", "A_MKDIR", "A_FIRST", "A_NEXT", "A_DRIVES"), f"{name} from the thread"
        r = getattr(self, "f" + name[1:].lower())(*a)
        u.reg_write(R[0], (r or 0) & 0xFFFFFFFF)
        for i in (1, 2, 3, 12):
            u.reg_write(R[i], 0xDEAD0000 + i)
        u.reg_write(PC, u.reg_read(LR))

    def f_ge_inst(self, *a): return self.ge
    def f_canvas(self, *a): return self.canvas
    def f_scissor(self, *a): assert a == (0, 0, 640, 480)
    def f_begin(self, *a): self.in_scene += 1
    def f_end(self, *a): self.in_scene -= 1

    def f_fillrect(self, cv, c, r, _):
        assert cv == self.canvas and self.in_scene == 1
        col, (x, y, w, h) = bytes(self.u.mem_read(c, 4)), struct.unpack("<4h", self.u.mem_read(r, 8))
        assert w > 0 and h > 0 and x >= 0 and y >= 0 and x + w <= 640 and y + h <= 480, (x, y, w, h)
        self.rects.append((x, y, w, h, col))
        for yy in range(y, y + h):
            self.fb[yy][x:x + w] = [col[0]] * w

    def f_thread(self, th, attr, fn, arg):
        if self.no_thread:
            return 11
        self.w32(th, 0x7777)
        self.thread = dict(fn=fn, wake=self.us, regs=None, done=False)

    def f_detach(self, *a): pass
    def f_is_rec(self, a, *_): assert a == 0; return self.movie
    def f_drives(self, *a): return (1 << (3 + len(self.cards))) - 4
    def f_mkdir(self, p, *_): self.dirs.add(self.cstr(p)); return 0

    def f_first(self, pat, attr, buf, _):
        p = self.cstr(pat)
        assert attr == 0x80 and p[1:] == ":/PRIVATE/M4ROOT/CLIP/*.MP4", p
        self.found[buf] = iter([c for c in self.clips if p[0] == (c[2] if len(c) > 2 else "D")])
        return self.f_next(buf)

    def f_next(self, buf, *_):
        c = next(self.found[buf], None)
        if c is None:
            return 2
        self.u.mem_write(HEAP + 0x7000, c[0].encode() + b"\0")
        self.w32(buf, HEAP + 0x7000)
        self.u.mem_write(buf + 0x14, struct.pack("<HH", c[1] >> 16, c[1] & 0xFFFF))
        return 0

    def f_open(self, p, h, flags, _):
        assert flags == 6
        self.opened += 1
        self.open[self.opened] = self.cstr(p)
        self.files[self.cstr(p)] = bytearray()
        self.w32(h, self.opened)
        return 0

    def f_write(self, h, p, n, _):
        assert 0 < n <= 65536
        if self.full and len(self.files[self.open[h]]) + n > 5000:
            return 0xFFFFFFFF
        self.files[self.open[h]] += self.u.mem_read(p, n)
        self.extra = 3000                                  # writing takes time
        return n

    def f_close(self, h, *_): del self.open[h]; return 0

    # Linux
    def svc(self, u, no, _):
        nr, a, r = u.reg_read(R[7]), [u.reg_read(R[i]) for i in range(6)], 0
        if nr == 5:
            name = self.cstr(a[0])
            assert (name, a[1]) in (("/dev/mem", 0x80000), ("/tmp_bt/mods/motion_log.log", 0x441)), (name, hex(a[1]))
            r = 9 if name == "/dev/mem" else 7
        elif nr == 4:
            if a[0] == 7:
                self.log.append(bytes(u.mem_read(a[1], a[2])).decode().strip())
            else:
                assert a[0] == 33
                self.paint_at = self.paint_at or self.us + 8000
            r = a[2]
        elif nr == 6:
            pass
        elif nr == 192:
            if a[4] == 9:
                assert a[2] == 1, "the camera core's memory is only read"
                r = DEV + {0x0460E: 0, 0x040BD: 0x7000, 0x03877: 0x8000}[a[5]]
            elif a[3] == 0x4022:
                r, self.need = (-12, 0) if self.no_mem else (BIG, a[1])
            else:
                r = self.hub_pages
                self.hub_pages += 0x1000
            if r > 0:
                self.maps[r] = a[1]
        elif nr == 91:
            assert self.maps.pop(a[0]) == a[1]
        elif nr == 263:
            self.us += 300 if self.policy == 5 else 2      # the busy looks of the test data
            if self.policy == 5:
                self.chip.go(self, self.us - self.us0)
            t = self.us if a[0] else 1_766_600_000_000_000
            u.mem_write(a[1], struct.pack("<2i", t // 1000000, t % 1000000 * 1000))
        elif nr == 162:
            s, ns = struct.unpack("<2i", u.mem_read(a[0], 8))
            self.sleep = s * 1000000 + ns // 1000
            u.reg_write(R[0], 0)
            u.emu_stop()
            return
        elif nr == 220:
            assert a[2] == 4 and a[0] == BIG + 4096 and a[0] + a[1] <= BIG + self.need
            self.gave += 1
        elif nr == 157:
            r = 0
        elif nr == 155:
            u.mem_write(a[1], b"\0\0\0\0")
        elif nr == 156:
            self.policy = a[1]
        elif nr == 144:
            r = -12
        elif nr != 0xF0002:
            raise Dead(f"system call {nr}")
        u.reg_write(R[0], r & 0xFFFFFFFF)

    # the two threads on one clock
    def run(self, who, pc, regs, sp):
        u = self.u
        self.who, self.sleep, self.extra = who, None, 0
        if regs is None:
            u.reg_write(SP, sp)
            u.reg_write(LR, HALT | 1)
        else:
            for k, v in regs.items():
                u.reg_write(k, v)
            pc = regs[PC] | 1
        u.reg_write(TP, 0x40001000)
        u.emu_start(pc | 1, HALT, count=60_000_000)
        if self.sleep is None:
            assert u.reg_read(PC) & ~1 == HALT, f"{who} does not end"
            return True
        return False

    def save(self): return {k: self.u.reg_read(k) for k in R + [SP, LR, PC, A.UC_ARM_REG_CPSR]}

    def worker(self):
        t = self.thread
        if not t or t["done"] or t["wake"] > self.us:
            return
        self.chip.go(self, self.us - self.us0)
        if self.run("worker", t["fn"], t["regs"], WK_SP - 0x100):
            t["done"] = True
            return
        # the kernel wakes a thread only at a tick of 10 ms, sometimes later
        late = self.rnd.choice((10, 20, 30)) * 1000 if self.rnd.random() < self.lag else 0
        t["regs"], t["wake"] = self.save(), (self.us + self.extra + self.sleep) // 10000 * 10000 + 10000 + 13 + late

    def until(self, us, paint=True):
        while True:
            due = [x for x in (self.thread["wake"] if self.thread and not self.thread["done"] else None, self.paint_at if paint else None) if x is not None]
            nxt = min(due, default=us + 1)
            if nxt > us:
                self.us = max(self.us, us)
                return
            self.us = max(self.us, nxt)
            if paint and self.paint_at is not None and self.paint_at <= self.us:
                self.paint_at = None
                self.paint()
            self.worker()

    def ui(self, fn):
        done = self.run("ui", fn, None, UI_SP - 0x100)
        while not done:
            regs, t = self.save(), self.us + self.sleep
            self.until(t, paint=False)
            done = self.run("ui", 0, regs, 0)

    def paint(self):
        self.fb, self.rects = [[0] * 640 for _ in range(480)], []
        cb = self.r32(self.ge + 0x22C)
        if cb and self.u.mem_read(self.ge + 0x231, 1)[0]:
            self.u.reg_write(R[0], self.ge)
            self.ui(cb)
        assert self.in_scene == 0

    # the user
    def on(self, rec=0):
        self.u.reg_write(R[4], rec)
        self.ui(self.base + M["on"])
        return self

    def off(self): self.ui(self.base + M["off"]); self.paint_at = None; self.paint()
    def set(self, i, v): self.u.mem_write(self.st + i, bytes([v])); self.ui(self.base + SYM["ml_cfg"])

    def wait(self, ms, step=50):
        for _ in range(max(1, round(ms / step))):
            self.until(self.us + step * 1000)
            self.paint_at = None
            self.paint()                                   # Sony repaints its small clock and meters anyway
        return self

    def record(self, ms, name=None, when=None):
        self.movie = 1
        self.wait(ms)
        self.movie = 0
        if name:
            self.clips.append((name, when or max(c[1] for c in self.clips) + 5))
        return self.wait(1900)

    def line(self):
        """What is written on the screen, read from the pixels."""
        if not self.rects:
            return ""
        x, y, w, h, _ = self.rects[0]
        s = ""
        for cx in range(x + 6, x + w - 4, 12):
            s += LETTER.get(bytes(sum((self.fb[y + 4 + 2 * r][cx + 2 * c] > 128) << r for r in range(7)) for c in range(5)), "?")
        return s


bad = 0


def ok(name, good, more=""):
    global bad
    bad += not good
    print(("ok   " if good else "FAIL ") + name + ("" if good else f"  {more}"))


def compare(c, data, tag, miss=0.0, start=1.0):
    """Every number of the file against what the simulated stabiliser really sent."""
    log = mg.Log(bytes(data))
    first = None
    wrong = 0
    for n, p in zip(log.number, log.pics):                 # which of the chip's pictures is number 0 of the file?
        if first is None:
            first = next(k for k in range(int((c.t_on - c.us0) / c.chip.T) - 3, 10 ** 7) if c.chip.value("side", k) == p[mg.SIDE] and c.chip.value("up", k) == p[mg.UP] and c.chip.value("tilt", k) == p[mg.TILT])
        v = [c.chip.value(q, first + n) for q in ("up", "side", "tilt")] + [c.chip.focal] + [c.chip.value(q, first + n) for q in "VH"] + [c.chip.rate]
        wrong += list(p[1:]) != v
    total = log.number[-1] + 1
    fast = {w: (sum(list(v) != [c.chip.value(q, first + x) for q in (("V", "H", "turn"), ("V", "H", "tilt", "gx", "gy", "gz"), ("V", "H"), ("V", "H", "fine up", "fine side"))[w]] for x, v in rows), len(rows)) for w, rows in log.fast.items()}
    good = not wrong and len(log.pics) == total and all(not a and b >= (1 - miss) * total - 2 for a, b in fast.values()) and len(fast) == 4
    ok(f"{tag}: all {total} pictures right, packets {', '.join(f'{b - a}/{total}' for a, b in fast.values())}", good, (wrong, len(log.pics), total, fast))
    return log


def film(ms=6000, name="C0012.MP4", **k):
    c = Cam(**k).on()
    c.wait(1500)
    c.t_on = c.us
    c.record(ms, name)
    return c


def quiet(c, tag):
    ok(f"{tag}: nothing left (no thread, no memory, nothing on the screen, no overlay place, Sony's memory untouched)",
       (not c.thread or c.thread["done"]) and not c.maps_left() and c.line() == "" and not c.stray and not c.open, (c.maps, c.line(), c.stray[:3]))


Cam.maps_left = lambda c: {k: v for k, v in c.maps.items() if v != 4096 or k >= DEV}       # the shared overlay pages stay by design

# 1. refusals
for name in NAMES.values():
    c = Cam(bad=name).on()
    if c.thread or c.maps_left():
        ok(f"{name}: one changed byte in Sony's function: refused", False)
c = Cam(bad="core").on()
ok("one changed byte in any of Sony's 16 functions or in the camera core: refused, nothing left", not c.thread and not c.maps_left() and any("ml_refused" in x for x in c.log), c.log)
for k in ("no_thread", "no_mem"):
    c = Cam(**{k: True}).on()
    c.wait(500)
    ok(f"{k}: refused", not c.thread and any("ml_refused" in x for x in c.log) and not c.stray)
    quiet(c, k)

# 2. recording at every speed
for fps in (59.94, 23.976, 29.97, 25.0, 50.0, 119.88):
    c = film(chip=Chip(fps, seed=int(fps)), ms=6000)
    names = [k for k in c.files]
    log = compare(c, c.files.get("D:/MOTION/C0012.MLG", b""), f"{fps} pictures per second", miss=0.35 if fps > 100 else 0.0)
    ok("   the name of the clip, the folder, the time of day, the length", names == ["D:/MOTION/C0012.MLG"] and log.clip == "C0012" and c.dirs == {"D:/MOTION"} and abs(log.length - 6) < 0.2 and log.clock == 1766600000, (names, log.clip, log.length))
    ok("   the beat of the pictures", abs(log.step * fps - 1) < 2e-4 and abs(log.beat * fps - 1) < 2e-5, (log.step, log.beat))
    c.off()
    quiet(c, "   OFF")
ok("   half-written packets were looked at", c.chip.torn > 20, c.chip.torn)

# 3. a busy camera: one look in ten comes 10 to 30 ms late
c = film(chip=Chip(59.94, seed=9), ms=20000, lag=0.1)
log = compare(c, c.files["D:/MOTION/C0012.MLG"], "one look in ten comes late", miss=0.2)
ok("   the longest pause is in the file", 20000 < log.gap < 60000, log.gap)
rows = mg.speeds(log)
ok("   motion_gyroflow.py: four values per picture, with gravity", len(rows) == log.number[-1] * 4 + 1 and len(rows[0]) == 7, len(rows))

# 4. the camera's clock starts again during the clip (after 71 minutes)
c = film(chip=Chip(59.94, seed=4), ms=6000, us=(1 << 32) - 4_000_000)
compare(c, c.files["D:/MOTION/C0012.MLG"], "the clock starts again in the middle")

# 5. what the screen says
c = Cam(chip=Chip()).on()
c.wait(1000)
ok("ON, no movie: nothing on the screen, no work", c.line() == "" and c.r32(c.st + 0) & 0xFF == 1)
c.movie = 1
c.wait(3000)
t = re.fullmatch(r"MOTION (\d+)/S  (\d+)/S", c.line())
ok("while filming: pictures and packets per second", t and 58 <= int(t[1]) <= 61 and 232 <= int(t[2]) <= 243, c.line())
box = c.rects[0]
ok("   small and inside the screen", box[:2] == (100, 84) and box[3] == 22 and box[0] + box[2] < 420, box)
c.movie = 0
c.clips.append(("C0012.MP4", 200))
c.wait(400)
ok("after it: saving", c.line() == "MOTION SAVING", c.line())
c.wait(1500)
ok("   then the name and the number of pictures", re.fullmatch(r"MOTION C0012: 1\d\d", c.line()), c.line())
c.w32(ADDR["D_SCREEN"], 2)
c.wait(100)
ok("   not over a menu", c.line() == "")
c.w32(ADDR["D_SCREEN"], 0)
c.wait(100)
ok("   back after it", c.line() != "")
c.wait(6500)
ok("   gone after 6 seconds", c.line() == "")
c.set(SHOW, 0)
c.movie = 1
c.wait(1500)
ok("Show on screen Off: nothing, but it still keeps the numbers", c.line() == "")
c.movie = 0
c.clips.append(("C0013.MP4", 300))
c.wait(2000)
ok("   and saves them", "D:/MOTION/C0013.MLG" in c.files and len(mg.Log(bytes(c.files["D:/MOTION/C0013.MLG"])).pics) > 80)
ok("   the memory is given back after every file", c.gave == 2, c.gave)
c.off()
quiet(c, "OFF")

# 6. file names, cards, trouble
c = film(clips=(("C0011.MP4", 100, "D"), ("C0044.MP4", 90, "E")), cards=("mmc", "mmcb"), name=None, ms=1000)
ok("no new clip: the time of day is the name", [k for k in c.files if re.fullmatch(r"D:/MOTION/T\d{6}\.MLG", k)], list(c.files))
c.clips.append(("C0045.MP4", 400, "E"))
c.record(1000)
ok("the newest clip is on the second card: the file goes there", "E:/MOTION/C0045.MLG" in c.files, list(c.files))
c = film(cards=(), clips=(), name=None, ms=1000)
ok("no card: says so", c.line() == "MOTION - NOT SAVED" and not c.files, c.line())
c = film(full=True)
ok("full card: says so, and the file is closed", c.line() == "MOTION - NOT SAVED" and not c.open, c.line())
c = film(chip=Chip(silent=("list", "packets")), ms=1500)
ok("no numbers at all: says so", c.line() == "MOTION - NO NUMBERS CAME" and len(c.files["D:/MOTION/C0012.MLG"]) == 128, c.line())
kept = c.st + SYM.get("none", 0)
c = Cam().on()
c.movie = 1
c.wait(500)
src = re.search(r"struct ml_state \{(.*?)\n\};", re.sub(r"/\*.*?\*/", "", SRC, flags=re.S), re.S).group(1)
at = {}
off = 16
for names in re.findall(r"uint32_t\s+([^;]+);", src.split("struct turn turn;")[0]):
    for n in names.split(","):
        n, _, d = n.strip().partition("[")
        at[n] = off
        off += 4 * int(d.rstrip("]") or 1) if d else 4
c.w32(c.st + at["kept"], 6_600_000 - 700)
c.wait(1000)
c.movie = 0
c.wait(1900)
f = next(iter(c.files.values()))
h = mg.HEAD.unpack_from(bytes(f))
ok("the memory is full: it stops adding, counts what is missing, writes nothing beyond", 6_599_900 < h[3] <= 6_600_000 and h[4] > 30 and len(f) == 128 + h[3] and max(c.maps.values()) == c.need, (h[3], h[4], len(f)))
c.off()
c = Cam().on()
c.wait(300)
c.movie = 1
c.wait(1000)
c.off()
ok("OFF while filming: no file, and it ends", not c.files)
quiet(c, "   ")
c = Cam().on()
c.wait(300)
c.record(3000, "C0012.MP4")
c.record(3000, "C0013.MP4")
ok("two clips, two files", list(c.files) == ["D:/MOTION/C0012.MLG", "D:/MOTION/C0013.MLG"], list(c.files))

# 7. test data
c = film(cfg=(1, 0, 1), ms=3000)
log = mg.Log(bytes(c.files["D:/MOTION/C0012.MLG"]))
ok("Test data On: whole packets are kept too, and only good ones", len(log.packets) > 600 and all(__import__("functools").reduce(lambda a, b: a ^ b, struct.unpack(">64H", d)) == 0x0F0F for _, _, d in log.packets), len(log.packets))
ok("   the thread has its usual priority again", c.policy == 0)
c = film(ms=1000)
ok("Test data Off: none", not mg.Log(bytes(c.files["D:/MOTION/C0012.MLG"])).packets)


# 8. live angles
def path(*legs, rest=(-23, 26, 1922), noise=3, fps=59.94):
    """Turning speeds that turn the camera by the given degrees: (seconds, up, right, clockwise)."""
    r, rows, t = random.Random(2), [], 0
    ends = []
    for s, *deg in legs:
        ends.append((t, t + s, deg))
        t += s

    def move(what, x):
        i, sec, v = ("up", "side", "tilt").index(what), x / fps - 1.0, 0.0
        for a, b, deg in ends:
            if a <= sec < b:
                v = deg[i] / (b - a) * (1 - math.cos(2 * math.pi * (sec - a) / (b - a)))          # degrees per second, soft start and end
        return round(rest[i] + v * 17.8 * (108 / 43 if i == 2 else 1) + noise * math.sin(x * 2.1 + i) * r.random() ** 0)
    return move


def words(s):
    m = re.fullmatch(r"(RIGHT|LEFT) (\d+\.\d)  (UP|DOWN) (\d+\.\d)  TILT (-? ?\d+\.\d)  (P?)(\d+)/S", s)
    return (float(m[2]) * (1 if m[1] == "RIGHT" else -1), float(m[4]) * (1 if m[3] == "UP" else -1), float(m[5].replace(" ", "")), m[6], int(m[7])) if m else s


for tag, chip in (("photo mode", {}), ("the list is silent, packets come", dict(silent=("list",)))):
    c = Cam(cfg=(1, 1, 0), chip=Chip(move=path((3, 0, 0, 0), (2, 0, 90, 0), (3, 0, 0, 0), (1.5, -30, 0, 10), (9, 0, 0, 0)), **chip)).on()
    c.wait(200)
    a = c.line()
    c.wait(2300)
    b = words(c.line())
    c.wait(2600)
    d = words(c.line())
    c.wait(900)
    e = words(c.line())
    c.wait(4500)
    f = words(c.line())
    ok(f"Show angles, {tag}: first a moment, then zero", a == "ONE MOMENT" and b[:3] == (0, 0, 0), (a, b))
    ok("   90 degrees to the right are shown as 90, and stay while it is still", abs(d[0] - 90) < 0.7 and abs(d[1]) < 0.7 and abs(d[2]) < 0.7 and e[0] == d[0], (d, e))
    ok("   the next movement starts from zero: 30 down, tilted by 10", abs(f[0]) < 0.7 and abs(f[1] + 30) < 0.7 and abs(f[2] - 10) < 0.7, f)
    ok("   values per second", 58 <= f[4] <= 61 and f[3] == ("P" if chip else ""), f)
    c.w32(ADDR["D_SCREEN"], 0x10)
    c.wait(200)
    ok("   not over playback", c.line() == "")
    c.w32(ADDR["D_SCREEN"], 0)
    c.set(ANGLES, 0)
    c.wait(200)
    ok("   switched off: gone, and it stops looking", c.line() == "")
    c.off()
    quiet(c, "   OFF")
c = Cam(cfg=(1, 1, 0), chip=Chip(silent=("list", "packets"))).on()
c.wait(2500)
ok("nothing comes in this mode: says so", c.line() == "NO NUMBERS IN THIS MODE", c.line())
c = Cam(cfg=(1, 1, 0), chip=Chip(move=path((4, 0, 0, 0), (3, 0, -45, 0), (3, 0, 0, 0)))).on()
c.wait(2500)
c.movie = 1
c.wait(4600)
v = words(c.line())
ok("while filming: angles in place of the usual line", abs(v[0] + 45) < 0.8, v)
c.movie = 0
c.clips.append(("C0012.MP4", 200))
c.wait(1800)
ok("   and the file is saved as usual", "D:/MOTION/C0012.MLG" in c.files and re.fullmatch(r"MOTION C0012: \d+", c.line()), c.line())
c = Cam(cfg=(1, 1, 0), chip=Chip(move=path((2, 0, 0, 0), (8, 0, 160, 0), (2, 0, 0, 0)), seed=5)).on()
c.wait(6000)
u = words(c.line())
c.wait(4900)
v = words(c.line())
ok("a slow, even pan is not taken for standing still", abs(v[0] - 160) < 1.5, (u, v))
c = Cam(cfg=(1, 1, 0), chip=Chip(119.88, move=path((3, 0, 0, 0), (2, 0, 90, 0), (3, 0, 0, 0), fps=119.88))).on()
c.wait(5800)
v = words(c.line())
ok("120 pictures per second: the same 90 degrees", abs(v[0] - 90) < 0.7 and v[4] >= 116, v)
print("failed:", bad)
sys.exit(bool(bad))
