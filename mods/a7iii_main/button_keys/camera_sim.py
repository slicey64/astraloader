#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A simulated camera for test_button_keys_unicorn.py: the button mods next to everything they drive.

Real, running in Unicorn: Sony's libObj.so and viewUnified2.so of firmware 4.04 (whole files, relocated), the loader's hook
code (mlv2.req) and core.bin, and every .mod of the master pack exactly as it is packed. Real too: av-cam.bin, the camera
core's memory image, as the physical memory that the mods map through /dev/mem.
Played by this file: Linux (files, threads, time), Sony's UI loop (it repaints when an event has woken it), the MODS page's
menu object, the table of button states, the word for what lies over the live view, the settings memory, the panel hardware
of False Color, and the few Sony functions named in STUB_AT.
"""
import ctypes
import hashlib
import json
import os
import pathlib
import re
import struct
import sys
import tarfile

import unicorn as uc
from unicorn import arm_const as A

HERE = pathlib.Path(__file__).resolve().parent
LAB = HERE.parents[2]
FW = pathlib.Path(os.environ.get("FW_LIB", LAB / "fw404/lib"))
AVCAM = pathlib.Path(os.environ.get("AVCAM", LAB / "fw404/av-cam.bin"))
MLV2 = pathlib.Path(os.environ.get("MLV2_ROOT", LAB / "ext/prism/tools/native_camera/mlv2"))
PACK = pathlib.Path(os.environ.get("PACK", LAB / "dev/experimental/master/MLV2.TAR"))
CORE_BIN = pathlib.Path(os.environ.get("CORE_BIN", LAB / "dev/src/loader_big/build/core.bin"))
AUTHOR_CORE = pathlib.Path(os.environ.get("AUTHOR_CORE", LAB / "dev/components/core.bin"))
if CORE_BIN.read_bytes() == AUTHOR_CORE.read_bytes():               # all suites are run with the author's loader: here one test does that by itself
    CORE_BIN = LAB / "dev/src/loader_big/build/core.bin"
FC_FIXTURE = pathlib.Path(os.environ.get("FC_FIXTURE", LAB / "dev/src/false_color/stock_fixture.json"))

R = [getattr(A, f"UC_ARM_REG_R{i}") for i in range(13)]
SP, LR, PC, CPSR, TP = A.UC_ARM_REG_SP, A.UC_ARM_REG_LR, A.UC_ARM_REG_PC, A.UC_ARM_REG_CPSR, A.UC_ARM_REG_C13_C0_3
OBJ, VIEW, TC = 0x05D00000, 0x15F00000, 0x05800000                  # where the libraries lie this time
REF = {"libObj.so": 0x062C0000, "viewUnified2.so": 0x1436C000}      # where the mods' files expect them
HEAP, WORLD, IMPORTS = 0x33000000, 0x34000000, 0x35000000
UI_SP, STACKS = 0x50000000, 0x51000000
GE, CANVAS, MGR, QUEUES, VTABLE, ZERO = (WORLD + 0x1000 * i for i in range(1, 7))
INPUT, LISTENER, KEYS, VIEW_WORD = (WORLD + 0x1000 * i for i in range(7, 11))
KIND2 = LISTENER + 0x100
MODEL = WORLD + 0xB000
CANVAS_CLASS = 0x07513398 - 0x062C0000 + OBJ                        # GraphicsContext3DMusashi

# Sony's button numbers
C1A, C1B, C2, C3, TRASH = 0x150102E0, 0x150103A0, 0x150103B0, 0x150103E0, 0x15010100
S1, S2, POWER = 0x15010020, 0x15010030, 0x15010010
RIGHT, RIGHT_UP, LEFT, LEFT_UP, ENTER, MENU_KEY, REPAINT = 0x15010092, 0x15010091, 0x150100A2, 0x150100A1, 0x15010062, 0x15010112, 0x150701A0
KEY_TABLE = [0x15010010, 0x15010020, 0x15010030, 0x15010060, 0x15010070, 0x15010080, 0x15010090, 0x150100A0, TRASH, 0x15010110, C1A, C1B, C2, C3]
# Custom Key settings: (photo, movie), and what this camera had from the factory
CUSTOM = {"C1": (0x1070C71, 0x107199C), "C2": (0x1070C72, 0x107199F), "C3": (0x10713C6, 0x107199E), "C4": (0x1071742, 0x107199B)}


def fnv(data):
    h = 0x811C9DC5
    for b in data:
        h = (h ^ b) * 0x01000193 & 0xFFFFFFFF
    return h


# ---------------- the libraries ----------------
class Lib:
    def __init__(self, name, base):
        raw = next(p for p in (FW / name, FW.parent / "lib2" / name) if p.exists()).read_bytes()
        self.name, self.base, self.symbols, self.fix = name, base, {}, []
        phoff, = struct.unpack_from("<I", raw, 28)
        phsize, phnum = struct.unpack_from("<HH", raw, 42)
        dyn, end = {}, 0
        segs = [struct.unpack_from("<8I", raw, phoff + phsize * i) for i in range(phnum)]
        load = [s for s in segs if s[0] == 1]
        self.size = max(s[2] + s[5] for s in load)
        img = self.image = bytearray(self.size + 0xFFF & ~0xFFF)
        for _, off, va, _, n, _, _, _ in load:
            img[va:va + n] = raw[off:off + n]
        self.rx = load[0][5]
        off = next(s[2] for s in segs if s[0] == 2)
        while (tag := struct.unpack_from("<II", img, off))[0]:
            dyn.setdefault(*tag)
            off += 8
        sym, strs = dyn[6], dyn[5]
        self.syms = []
        for i in range((strs - sym) // 16 if strs > sym else 0):
            n, value, size, info, _, shndx = struct.unpack_from("<IIIBBH", img, sym + 16 * i)
            end = img.index(0, strs + n)
            text = img[strs + n:end].decode()
            self.syms.append((text, value if shndx else 0))
            if shndx and value:
                self.symbols[text] = base + value
        for at, size in ((dyn[17], dyn[18]), (dyn[23], dyn[2])):       # DT_REL, DT_JMPREL
            self.fix += struct.iter_unpack("<II", img[at:at + size])


STUBS_BY_NAME = {"_ZN27CmnForUseMultipleViewStatus18getMovieModeStatusEv", "testmode_debugPrint", "_ZN13BackupManager9Bkup_ReadEiPv",
                 "_Znwj", "_Znaj", "_ZdlPv", "_ZdaPv", "malloc", "free", "calloc", "pthread_create", "pthread_detach", "pthread_join",
                 "_ZN21CmnViewModelIfWrapper19requestModelExecuteEPKcjP9ParamList"}


MORE = [(n, int(a, 16)) for n, a in (x.split("@") for x in os.environ.get("SIM_LIBS", "").split())]      # kit_sim.py: libInfraFsys.so@5200000


def link():
    """The libraries as the dynamic linker leaves them; what comes from elsewhere points at a stub of its own."""
    libs, imports = [Lib("libObj.so", OBJ), Lib("viewUnified2.so", VIEW), *(Lib(*m) for m in MORE)], {}
    known = {**libs[1].symbols, **libs[0].symbols}
    for lib in libs:
        img, base = lib.image, lib.base
        for off, info in lib.fix:
            kind = info & 0xFF
            old, = struct.unpack_from("<I", img, off)
            if kind == 23:
                new = base + old
            elif kind in (2, 21, 22):
                name, value = lib.syms[info >> 8]
                own = 0 if name in STUBS_BY_NAME else base + value if value else known.get(name, 0)
                if not own:
                    own = imports.setdefault(name, IMPORTS + 8 * len(imports)) | 1
                new = own + (old if kind == 2 else 0)
            else:
                continue                                               # thread-local offsets: not used here
            struct.pack_into("<I", img, off, new & 0xFFFFFFFF)
    return libs, imports


# ---------------- the author's test of the loader: hook code, addresses in Sony's menu ----------------
def harness():
    src = (MLV2 / "test_mlv2_ilce7m3_unicorn.py").read_text()
    argv, sys.argv = sys.argv, ["x", str(LAB / "dev/src/loader_big/build/upstream"), str(FW)]
    g = {"__name__": "harness"}
    exec(compile(src[:src.index("# ---- 1. menu opens")], "harness", "exec"), g)
    sys.argv = argv
    return g


H = harness()
MENU, NODES, STUBS, STOP = H["MENU"], H["NODES"], H["STUBS"], H["STOP"]
PAGE_AT = MENU + 0x1D4
PACKED = {m.name.split("/")[-1]: t.extractfile(m).read() for t in [tarfile.open(PACK)] for m in t.getmembers() if m.isfile()}
LIBS, IMPORT = link()
BY_STUB = {v: k for k, v in IMPORT.items()}
AV_PA = 0x035C6000
RAM_LO, RAM_HI = 0x03500000, 0x04900000                                # physical memory in one piece
RAM = bytearray(RAM_HI - RAM_LO)
RAM[AV_PA - RAM_LO:AV_PA - RAM_LO + AVCAM.stat().st_size] = AVCAM.read_bytes()
PLANE = 0xFE33A000                                                     # the movie picture's overlay plane


def false_color_pages(ram):
    """The panel tables as they are while the camera runs (its test has them from a real camera)."""
    fix = json.loads(FC_FIXTURE.read_text())
    def poke(pa, b):
        ram[pa - RAM_LO:pa - RAM_LO + len(b)] = b
    for pg, n in ((0x0462B000, 8), (0x0468B000, 1), (0x0439C000, 1), (0x0439A000, 1), (0x04394000, 1), (0x04653000, 1), (0x04399000, 1)):
        poke(pg, bytes(0x1000 * n))
    for m in range(5):
        poke(fix["rgb"][str(m)]["pa"], struct.pack("<113H", *fix["rgb"][str(m)]["u16"]))
        poke(fix["mat"][str(m)]["pa"], bytes.fromhex(fix["mat"][str(m)]["hex"]))
    poke(0x0468BC88, b"\1")
    poke(0x0468B586, b"\1")
    poke(0x0439A500, struct.pack("<I", 5))


false_color_pages(RAM)
T_PATH, T_REC = 0x04339E28, 0x043122AD


class Mod:
    """A .mod file taken apart (enough of it for the tests)."""
    def __init__(self, raw):
        self.raw = bytearray(raw)
        _, self.version, self.flags, name, self.code_size, self.fnv, self.bss, self.on, self.off, hooks = struct.unpack_from("<III32sIIIIII", raw)
        self.name, self.code_at = name.split(b"\0")[0].decode(), 68 + 40 * hooks
        self.hooks = hooks
        self.code = bytes(raw[self.code_at:self.code_at + self.code_size])
        self.items, at = [], self.raw.rfind(b"SMNU")
        self.smnu = at
        if at > 0:
            _, n, self.bss_off, self.menu_flags, self.cfg = struct.unpack_from("<IBBHI", raw, at)
            for i in range(n):
                b = raw[at + 12 + 136 * i:][:136]
                txt = [x.split(b"\0")[0].decode() for x in [b[4:28]] + [b[28 + 18 * k:46 + 18 * k] for k in range(b[0])]]
                self.items.append((txt[0], b[1], txt[1:]))

    def seal(self):
        """Both checksums anew, as a setup tool has to do it."""
        r = self.raw
        struct.pack_into("<I", r, 48, fnv(r[self.code_at:self.code_at + self.code_size]))
        if self.smnu > 0:
            struct.pack_into("<I", r, len(r) - 4, fnv(r[self.smnu:len(r) - 4]))
        return bytes(r)

    def setup(self, choice=None, auto=None, favourites=None, block=None):
        """What the setup app does: start value, "on right after loading", favourite looks."""
        if choice is not None:
            self.raw[self.smnu + 12 + 1] = choice
        if auto is not None:
            self.raw[8] = self.raw[8] & ~8 | (8 if auto else 0)
        if favourites is not None:
            block = b"BKF1" + bytes([len(favourites), 1, 0, 0]) + bytes(favourites).ljust(12, b"\0") + bytes(8)
        if block is not None:
            at = self.raw.index(b"BKF1")
            self.raw[at:at + 28] = block
        return Mod(self.seal())


BUILD = pathlib.Path(os.environ.get("BUTTON_BUILD", HERE / "build"))
BUTTONS = {n: Mod((BUILD / f"{n}.mod").read_bytes()) for n in ("ButtonC1", "ButtonC2", "ButtonC3", "ButtonTrash") if (BUILD / f"{n}.mod").is_file()}
RECORD = {"lab": (0x4C00007, 0xB84, 0x650), "author": (4, 0x528, 0x644)}


class Thread:
    def __init__(self, cam, entry, arg, n):
        self.entry, self.alive, self.wake = entry, True, cam.now
        self.pc, self.start, self.ctx = entry | 1, (arg, STACKS + 0x20000 * (n + 1) - 64, WORLD + 0x20000 + 0x1000 * n), None


class Cam:
    """One camera, switched on, with the mods on its card. mods: file name -> bytes; `threads`: whose threads run (names)."""
    def __init__(self, mods, core=None, threads=("",), movie=False):
        self.u = u = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        self.now, self.pool, self.heap, self.napping = 1000, 0x40000000, HEAP + 0x1000, None
        self.files = {"/tmp_bt/mlv2/core.bin": core or CORE_BIN.read_bytes(), "/tmp_bt/mlv2/sd-managed": b""}
        self.files.update({f"/tmp_bt/mods/{n}": bytes(b) for n, b in mods.items()})
        self.fds, self.nfd = {}, 3
        self.lab = core is None
        self.threads, self.who_runs, self.ui_busy = [], threads, False
        self.events, self.woken, self.menu_open, self.odd = [], False, False, []
        self.backup = {n: 0 for pair in CUSTOM.values() for n in pair}
        self.settings = {0x9541: 0, 0x9700: 0x30}                    # single shot, an ISO from 100 up
        self.taking, self.requests, self.lists, self.rects, self.in_scene, self.frames = 0, [], {}, [], 0, 0
        self.texts, self.modes, self.resume, self.posted_menu = [], [], {}, 0
        self.maps, self.ram, self.regs_pages, self.unknown = {}, ctypes.create_string_buffer(bytes(RAM), len(RAM)), {}, set()
        self._map()
        self.set_movie(movie)

    # ---------------- memory ----------------
    def _map(self):
        u = self.u
        for lib in LIBS:
            u.mem_map(lib.base, len(lib.image))
            u.mem_write(lib.base, bytes(lib.image))
        u.mem_write(VIEW + H["SR"], b"\x00\xbf" + bytes.fromhex("dff800f0") + struct.pack("<I", H["entries"][0]) + b"\x00\xbf" * 3)
        u.mem_write(VIEW + H["RF"], bytes.fromhex("dff800f0") + struct.pack("<I", H["entries"][1]) + b"\x00\xbf" * 3 + b"\x4f\xf0")
        u.mem_write(VIEW + H["OI"], bytes.fromhex("dff800f0") + struct.pack("<I", H["entries"][2]) + bytes.fromhex("044600af"))
        tc = bytearray(H["TC_FILE"]) + bytes(0x3000 - len(H["TC_FILE"]))
        tc[0x2800:0x2800 + H["shim_len"]] = H["shim"]
        u.mem_map(TC, 0x3000)
        u.mem_write(TC, bytes(tc))
        for at, size in ((MENU, 0x20000), (NODES, 0x10000), (STUBS, 0x1000), (STOP, 0x1000), (HEAP, 0x200000), (WORLD, 0x40000),
                         (IMPORTS, 8 * len(IMPORT) + 0xFFF & ~0xFFF), (UI_SP - 0x40000, 0x40000), (STACKS, 0x200000)):
            u.mem_map(at, size)
        u.mem_write(STUBS, b"\x00\x20\x70\x47" * 0x100)
        u.mem_write(IMPORTS, b"\x00\x20\x70\x47\x00\xbf\x00\xbf" * len(IMPORT))             # return 0
        vt = NODES + 0x1000                                                              # the menu's six tabs, as in the harness
        u.mem_write(vt, struct.pack("<72I", *[(STUBS + 4 * i) | 1 for i in range(72)]))
        tabs = [NODES + 0x3000 + 0x40 * i for i in range(6)]
        for t in tabs:
            u.mem_write(t, struct.pack("<10I", vt, 0, 0, 0, NODES, 2, 1, 0, 0, 0))
        u.mem_write(NODES + 0x2000, struct.pack("<6I", *tabs))
        u.mem_write(NODES, struct.pack("<10I", vt, NODES + 0x2000, 6, 0, 0, 1, 1, 0, 0, 0))
        nothing = [(STUBS + 4 * i) | 1 for i in range(64)]                                # Sony's objects: all methods do nothing
        u.mem_write(VTABLE, struct.pack("<64I", *nothing))
        self.w32(CANVAS, CANVAS_CLASS)
        self.w32(MODEL, VTABLE + 0x200)
        u.mem_write(VTABLE + 0x200, struct.pack("<64I", *[(STUBS + 0x200 + 4 * i) | 1 for i in range(64)]))
        u.mem_write(MGR, struct.pack("<4I", QUEUES, STUBS | 1, STUBS | 1, STUBS | 1))
        u.mem_write(QUEUES, struct.pack("<4I", *[ZERO] * 4))
        self.w32(OBJ + 0x13288B8, MGR)
        self.w32(OBJ + 0x1328D04, INPUT)
        u.mem_write(INPUT + 0x9C, struct.pack("<I", KIND2))
        u.mem_write(KIND2, struct.pack("<I", LISTENER) + bytes(0x10) + struct.pack("<I", 2))
        u.mem_write(LISTENER, bytes(0x14) + struct.pack("<I", 3) + bytes(0x10) + struct.pack("<II", len(KEY_TABLE), KEYS))
        for i, k in enumerate(KEY_TABLE):
            u.mem_write(KEYS + 0x44 * i, struct.pack("<6I", 0, k, 0, k, 0, 0))
        self.w32(VIEW + 0x8E8C88, VIEW_WORD)
        self.w8(LIBS[1].symbols["_ZN14FeatureManager15TARGET_SETS_valE"] + 0x1B8, 1)       # this model has Custom Keys of their own for movies
        u.reg_write(A.UC_ARM_REG_C1_C0_2, u.reg_read(A.UC_ARM_REG_C1_C0_2) | 0xF << 20)     # the floating point unit is on
        u.reg_write(A.UC_ARM_REG_FPEXC, 0x40000000)
        u.hook_add(uc.UC_HOOK_INTR, self._svc)
        u.hook_add(uc.UC_HOOK_MEM_INVALID, self._fault)
        u.hook_add(uc.UC_HOOK_CODE, self._import, begin=IMPORTS, end=IMPORTS + 8 * len(IMPORT) - 1)
        for at, f in STUB_AT.items():
            u.hook_add(uc.UC_HOOK_CODE, self._stub, f, begin=at, end=at + 1)

    def r32(self, a): return struct.unpack("<I", self.u.mem_read(a, 4))[0]
    def r8(self, a): return self.u.mem_read(a, 1)[0]
    def w32(self, a, v): self.u.mem_write(a, struct.pack("<I", v & 0xFFFFFFFF))
    def w8(self, a, v): self.u.mem_write(a, bytes([v]))

    def text(self, a, n=256):
        b = bytes(self.u.mem_read(a, n))
        return b[:b.index(0)].decode("latin1") if 0 in b else b.decode("latin1")

    def phys(self, pa, n=4):
        """Physical memory: a slice to read; poke() writes."""
        buf, off = self._page(pa)
        return bytes(buf[off:off + n])

    def poke(self, pa, data):
        buf, off = self._page(pa)
        ctypes.memmove(ctypes.addressof(buf) + off, bytes(data), len(data))

    def _page(self, pa):
        if RAM_LO <= pa < RAM_HI:
            return self.ram, pa - RAM_LO
        base = pa & ~0xFFFFF                                          # registers and the overlay plane: a megabyte at a time
        if base not in self.regs_pages:
            self.regs_pages[base] = ctypes.create_string_buffer(0x100000)
        return self.regs_pages[base], pa - base

    # ---------------- what Sony's side does ----------------
    def ret(self, v=0):
        self.u.reg_write(R[0], v & 0xFFFFFFFF)
        self.u.reg_write(PC, self.u.reg_read(LR))

    def arg(self, i): return self.u.reg_read(R[i])

    def _stub(self, u, at, size, f): f(self)

    def _import(self, u, at, size, _):
        if at & 7:
            return
        name = BY_STUB[at]
        f = IMPORT_DO.get(name)
        if f:
            f(self)
        else:
            self.unknown.add(name)

    def _fault(self, u, access, at, size, value, _):
        self.odd.append(f"memory fault {access} at {at:#x}, pc {u.reg_read(PC):#x}, lr {u.reg_read(LR):#x}")
        return False

    def new(self, n):
        at, self.heap = self.heap, self.heap + (n + 15 & ~7)
        assert self.heap < HEAP + 0x200000
        return at

    def set_movie(self, on):
        self.movie = on
        self.poke(T_PATH, struct.pack("<I", 8 if on else 2))
        self.poke(T_REC, b"\0")

    def record(self, on=True):
        self.poke(T_PATH, struct.pack("<I", 9 if on else 8))
        self.poke(T_REC, bytes([on]))

    def over(self, bits=0, at=0):
        """Something lies over the live view: bits of Sony's word, or a byte next to it."""
        self.u.mem_write(VIEW_WORD, bytes(0x30))
        if at:
            self.w8(VIEW_WORD + at, bits)
        else:
            self.w32(VIEW_WORD, bits)

    def key(self, ident, down):
        for k in ident if isinstance(ident, tuple) else (ident,):
            self.w32(KEYS + 0x44 * KEY_TABLE.index(k) + 0x14, 1 if down else 0)

    # ---------------- Linux ----------------
    def maps_file(self):
        rows = []
        for lib in LIBS:
            rows.append(f"{lib.base:08x}-{lib.base + (lib.rx + 0xFFF & ~0xFFF):08x} r-xp 00000000 fc:0f 2111       /usr/lib/{lib.name}")
            rows.append(f"{lib.base + (lib.rx + 0x7FFF & ~0xFFF):08x}-{lib.base + len(lib.image):08x} rw-p {lib.rx & ~0xFFF:08x} fc:0f 2111       /usr/lib/{lib.name}")
        rows.append("3f800000-3f896000 rw-s fe33a000 00:05 3          /dev/mem" if self.movie else "3f800000-3f896000 rw-s 22a80000 00:05 9          /dev/stream")
        return ("\n".join(rows) + "\n").encode()

    watch = cut_in = None                                             # a test looks in at every call to Linux; what it returns is done right after it

    def _svc(self, u, intno, _):
        self.cut_in = self.watch() if self.watch else None
        if self.cut_in:
            self.napping = 0
            u.emu_stop()
        nr, a, v = u.reg_read(R[7]), [u.reg_read(x) for x in R[:6]], 0
        if nr == 263:
            u.mem_write(a[1], struct.pack("<II", self.now // 1000, self.now % 1000 * 1000000))
        elif nr == 162:
            sec, ns = struct.unpack("<II", u.mem_read(a[0], 8))
            self.napping = max(1, sec * 1000 + ns // 1000000)
            u.reg_write(R[0], 0)
            u.emu_stop()
            return
        elif nr == 5:
            v = self._open(self.text(a[0]), a[1])
        elif nr in (3, 4, 6, 19, 217):
            v = self._file(nr, a)
        elif nr == 195:
            p = self.text(a[0])
            if p in self.files:
                b = bytearray(104)
                struct.pack_into("<Q", b, 48, len(self.files[p]))
                struct.pack_into("<2I", b, 80, 5, 7)
                struct.pack_into("<Q", b, 96, 1000 + sorted(self.files).index(p))
                u.mem_write(a[1], bytes(b))
            else:
                v = -2
        elif nr == 10:
            v = 0 if self.files.pop(self.text(a[0]), None) is not None else -2
        elif nr == 192:
            v = self._mmap(a)
        elif nr == 91:
            if a[0] in self.maps:
                n, _ = self.maps.pop(a[0])
                u.mem_unmap(a[0], n)
        elif nr == 144:
            v = 0 if any(lo <= a[0] and a[0] + a[1] <= hi + 1 for lo, hi, _ in u.mem_regions()) else -12
        elif nr in (125, 0xF0002, 241, 175):
            pass
        elif nr == 242:
            self.w32(a[2], 1)
        elif nr == 120:
            v = 4242                                                 # a thread of its own kind (clone): not run
        elif nr in (20, 224):
            v = 700
        else:
            self.odd.append(f"syscall {nr}")
            v = -38
        u.reg_write(R[0], v & 0xFFFFFFFF)

    def _open(self, p, flags):
        if p == "/proc/self/maps":
            self.files[p] = self.maps_file()
        folder = any(k.startswith(p.rstrip("/") + "/") for k in self.files)
        if p not in self.files and not folder and p not in ("/dev/mem", "/dev/stream") and not flags & 0x40:
            return -2
        if flags & 0x40 or p.startswith("/tmp_bt/mods/") and p.endswith(".log"):
            self.files.setdefault(p, b"")
        if not (p.startswith("/tmp_bt/") or p.startswith("/proc/") or p.startswith("/dev/") or p.startswith("/sys/")):
            self.odd.append(f"file {p}")
        self.nfd += 1
        self.fds[self.nfd] = [p, len(self.files[p]) if flags & 0x400 else 0]
        return self.nfd

    def _file(self, nr, a):
        u, f = self.u, self.fds.get(a[0])
        if not f:
            return -9
        if nr == 3:
            b = self.files.get(f[0], b"")[f[1]:f[1] + a[2]]
            u.mem_write(a[1], b)
            f[1] += len(b)
            return len(b)
        if nr == 4:
            self.files[f[0]] = self.files.get(f[0], b"") + bytes(u.mem_read(a[1], a[2]))
            return a[2]
        if nr == 19:
            f[1] = a[1]
            return a[1]
        if nr == 6:
            del self.fds[a[0]]
            return 0
        d, names, blob = f[0].rstrip("/") + "/", {}, b""              # getdents64
        for k in self.files:
            if k.startswith(d):
                n, _, rest = k[len(d):].partition("/")
                names[n] = 4 if rest else 8
        rows = [(".", 4), ("..", 4)] + sorted(names.items())
        while f[1] < len(rows):
            b = rows[f[1]][0].encode() + b"\0"
            n = (19 + len(b) + 7) & ~7
            if len(blob) + n > a[2]:
                break
            blob += struct.pack("<QqHB", f[1] + 1, f[1] + 1, n, rows[f[1]][1]) + b + bytes(n - 19 - len(b))
            f[1] += 1
        u.mem_write(a[1], blob)
        return len(blob)

    def _mmap(self, a):
        n, at = a[1] + 0xFFF & ~0xFFF, self.pool
        self.pool += n + 0x1000
        assert self.pool < 0x4FF00000
        f = self.fds.get(a[4], [""])[0] if a[4] != 0xFFFFFFFF else ""
        if f in ("/dev/mem", "/dev/stream"):
            pa = a[5] << 12
            buf, off = self._page(pa)
            assert off + n <= len(buf), f"{pa:#x} + {n:#x}"
            self.u.mem_map_ptr(at, n, uc.UC_PROT_READ if a[2] == 1 else uc.UC_PROT_READ | uc.UC_PROT_WRITE, ctypes.addressof(buf) + off)
            self.maps[at] = (n, pa)
        else:
            self.u.mem_map(at, n)
            self.maps[at] = (n, None)
        return at

    # ---------------- threads and time ----------------
    def _run(self, pc):
        """One slice: until this thread sleeps (its nap in ms) or returns (None)."""
        self.napping = None
        try:
            self.u.emu_start(pc | 1, STOP, count=80_000_000)
        except uc.UcError as e:
            raise AssertionError(f"{e}: {self.odd[-1:]} {self.where(self.u.reg_read(PC))} called from {self.stack()}") from None
        if self.napping is None and self.u.reg_read(PC) & ~1 != STOP:
            raise AssertionError(f"runs for ever: {self.where(self.u.reg_read(PC))}")
        nap = self.napping
        if self.cut_in:                                               # as if on another thread, which was quicker just now
            f, self.cut_in, mine = self.cut_in, None, self.u.context_save()
            f()
            self.u.context_restore(mine)
        return nap

    def stack(self, n=12):
        """Return addresses that lie on the stack, nearest first."""
        sp, out = self.u.reg_read(SP), []
        for i in range(400):
            w = self.r32(sp + 4 * i) if sp + 4 * i < (UI_SP if sp < UI_SP else STACKS + 0x200000) else 0
            if w & 1 and "+" in self.where(w):
                out.append(self.where(w))
        return out[:n]

    def where(self, pc):
        for lib in LIBS:
            if lib.base <= pc < lib.base + lib.size:
                return f"{lib.name}+{pc - lib.base:#x}"
        for r in self.records():
            a, n = self.r32(r + 0x9C), self.r32(r + 0x94)
            if a and a <= pc < a + n:
                return f"{self.text(r)}+{pc - a:#x}"
        return hex(pc)

    def call(self, fn, *args, **regs):
        """A function of Sony's or the mods' on the UI thread, to its end; the other threads go on while it sleeps."""
        u, was = self.u, self.ui_busy
        self.ui_busy = True
        keep = u.context_save()
        u.reg_write(CPSR, 0x40000030)                                 # user mode, Thumb; first, the stack pointer belongs to the mode
        for i, v in enumerate(args[:4]):
            u.reg_write(R[i], v & 0xFFFFFFFF)
        for i in range(4, 12):
            u.reg_write(R[i], regs.get(f"r{i}", 0x11111111 * i))
        sp = regs.get("sp", UI_SP - 0x100)
        for reg, v in ((SP, sp), (LR, STOP | 1), (TP, WORLD + 0x1F000)):
            u.reg_write(reg, v)
        pc = fn
        while (ms := self._run(pc)) is not None:
            pc, mine = u.reg_read(PC), u.context_save()
            self._others(ms)
            u.context_restore(mine)
        back = u.reg_read(R[0])
        u.context_restore(keep)
        self.ui_busy = was
        return back

    def _others(self, ms):
        end, u = self.now + ms, self.u
        while True:
            due = [t for t in self.threads if t.alive and t.wake <= end]
            if not due:
                break
            t = min(due, key=lambda t: t.wake)
            self.now = max(self.now, t.wake)
            if t.ctx is None:
                u.reg_write(CPSR, 0x40000030)
                for i in range(13):
                    u.reg_write(R[i], 0)
                for reg, v in ((R[0], t.start[0]), (SP, t.start[1]), (LR, STOP | 1), (TP, t.start[2])):
                    u.reg_write(reg, v)
            else:
                u.context_restore(t.ctx)
            nap = self._run(t.pc)
            if nap is None:
                t.alive = False
            else:
                t.pc, t.ctx, t.wake = u.reg_read(PC), u.context_save(), self.now + nap
        self.now = end

    def go(self, ms):
        """Time passes, with Sony's UI loop: an event wakes it, then it repaints as often as its counter says."""
        for _ in range(max(1, ms // 10)):
            self._others(10)
            if self.posted_menu:
                self.posted_menu -= 1
                self.menu_open = not self.menu_open
                self.over(2 if self.menu_open else 0)
            n = self.r8(OBJ + 0x12F3430)
            if self.woken and n and not self.blind:
                self.w8(OBJ + 0x12F3430, n - 1)
                self.woken = n > 1
                self.draw()
        return self

    blind = False                                                     # Sony's UI thread is stuck somewhere

    def draw(self):
        self.rects, self.in_scene = [], 0
        self.w8(CANVAS + 0x404, 0)
        self.call(OBJ + 0x5E1426, GE)                                 # GraphicsEngine::postRender
        assert not self.in_scene, "a scene was left open"
        self.frames += 1

    # ---------------- the MODS page ----------------
    def open_menu(self):
        self.menu_open = True
        self.over(2)
        self.resume[VIEW + 0x5828DA] = lambda: self.u.reg_write(PC, (VIEW + 0x5828DE) | 1)
        self.call(VIEW + 0x5828C8, MENU, NODES)
        return self

    def close_menu(self):
        self.menu_open = False
        self.over(0)
        return self

    def tab(self): return self.r32(self.r32(NODES + 4) + 24)
    def pages(self): return [self.r32(self.r32(self.r32(self.tab() + 4) + 4 * p) + 8) for p in range(self.r32(self.tab() + 8))]
    def leaf(self, p, r): return self.r32(self.r32(self.r32(self.r32(self.tab() + 4) + 4 * p) + 4) + 4 * r)

    def rows(self, p):
        """What the page shows: (label, value) of its lines."""
        self.u.mem_write(PAGE_AT, struct.pack("<3I", 7, p + 1, 0))
        self.resume[VIEW + 0x582A2E] = lambda: self.u.reg_write(PC, (VIEW + 0x582C5E) | 1)
        self.texts.clear()
        self.call(VIEW + H["RF"], MENU, 0)
        t = dict(self.texts)
        at = lambda i, k: t.get(H["ROWS"] + i * H["STRIDE"] + H[k])
        return [(at(i, "LABEL"), at(i, "VALUE")) for i in range(6) if at(i, "LABEL")]

    def enter(self, p, r):
        def resumed():
            u = self.u
            u.reg_write(R[7], u.reg_read(SP))
            u.reg_write(R[8], 0x1234)
            u.reg_write(PC, (VIEW + 0x583080) | 1)
        self.resume[VIEW + 0x582FD8] = resumed
        self.u.mem_write(PAGE_AT, struct.pack("<3I", 7, p + 1, r))
        return self.call(VIEW + H["OI"], MENU, self.leaf(p, r))

    def find_row(self, label):
        for p in range(len(self.pages())):
            for r, (t, _) in enumerate(self.rows(p)):
                if t and t.strip() == label:
                    return p, r
        raise AssertionError(f"no line {label!r}: {[self.rows(p) for p in range(len(self.pages()))]}")

    def pick(self, mod, line=None):
        """MENU, MODS page, the mod's line, and the line on its page if there is one."""
        if not self.menu_open:
            self.open_menu()
        self.enter(*self.find_row(mod))
        if line:
            self.enter(*self.find_row(line))
        return self.go(50)

    # ---------------- the loader's records ----------------
    def block(self):
        for at in [a for a, (n, pa) in self.maps.items() if pa is None]:
            if bytes(self.u.mem_read(at, 4)) == b"2CTX":
                return at
        raise AssertionError("the loader's block is not there")

    def records(self):
        try:
            b = self.block()
        except AssertionError:
            return []
        _, first, step = next(v for v in RECORD.values() if v[0] == self.r32(b + 4))
        return [b + first + step * i for i in range(self.r32(b + 8))]

    def rec(self, name):
        for r in self.records():
            if self.text(r, 32) == name or self.text(r, 32).startswith(name + ":"):
                return r
        raise AssertionError(f"{name} is not loaded: {[self.text(r, 32) for r in self.records()]}")

    def index(self, name): return self.records().index(self.rec(name))
    def on(self, name): return self.r8(self.rec(name) + 0x8D) == 1 and not self.r8(self.rec(name) + 0x8E)
    def state(self, name): return {(0, 0): "OFF", (1, 0): "ON"}.get((self.r8(self.rec(name) + 0x8D), self.r8(self.rec(name) + 0x8E)), "ERR")
    def value(self, name, item=0): return self.r8(self.rec(name) + 0x1F8 + item)
    def base(self, name): return self.r32(self.rec(name) + 0x9C)
    def bss(self, name): return self.base(name) + self.r32(self.rec(name) + 0x94)
    def words(self, name, n): return struct.unpack(f"<{n}I", self.u.mem_read(self.bss(name), 4 * n))
    def log(self, name): return self.files.get(f"/tmp_bt/mods/{name}.log", b"").decode().splitlines()


# ---------------- Sony's functions that are played here ----------------
def _new_thread(c):
    name = c.where(c.arg(2)).split("+")[0]
    c.w32(c.arg(0), 5000 + len(c.threads))
    t = Thread(c, c.arg(2), c.arg(3), len(c.threads))
    t.name, t.alive = name, any(name.startswith(w) for w in c.who_runs)
    t.made = True
    c.threads.append(t)
    c.ret(0)


def _bkup_read(c):
    n, at = c.arg(0), c.arg(1)
    if n not in c.backup:
        c.odd.append(f"setting {n:#x}")
    c.w8(at, c.backup.get(n, 0))
    c.ret(0)


def _enqueue(c):
    ev = c.arg(1)
    ident = c.r32(ev + 4)
    c.events.append(ident)
    c.woken = True
    if ident == MENU_KEY:
        c.posted_menu += 1
    c.ret(0)


def _rect(c):
    assert c.in_scene and c.arg(0) == CANVAS, "drawing outside a scene"
    c.rects.append((struct.unpack("<4h", c.u.mem_read(c.arg(2), 8)), tuple(c.u.mem_read(c.arg(1), 4))))
    c.ret(0)


def _scene(on):
    def f(c):
        c.in_scene = on
        c.w8(CANVAS + 0x404, on)
        c.ret(0)
    return f


def _request(c):
    """Recipe Lab asks Sony's model for a setting: model, command, {key: value}."""
    n, at = c.lists.get(c.arg(2), {}), c.text(c.arg(0), 16)
    c.requests.append((at, c.arg(1), dict(n)))
    c.ret(0)


def _list_add(c):                                                     # only noted: Sony's own code goes on
    c.lists.setdefault(c.arg(0), {})[c.arg(1)] = struct.unpack("<i", c.u.mem_read(c.arg(2) + 16, 4))[0]      # ParamInt


def _list_new(c): c.lists[c.arg(0)] = {}


def _menu_text(c):
    c.texts.append((c.arg(0) - MENU, c.text(c.arg(1))))
    c.ret(0)


def _refresh(c):
    c.u.reg_write(R[1], 0)
    c.u.reg_write(PC, (VIEW + H["RF"]) | 1)


def _copy(c):
    if c.arg(2):
        c.u.mem_write(c.arg(0), bytes(c.u.mem_read(c.arg(1), c.arg(2))))
    c.ret(c.arg(0))


def _fill(c):
    c.u.mem_write(c.arg(0), bytes([c.arg(1) & 0xFF]) * c.arg(2))
    c.ret(c.arg(0))


def _setting(c):
    known = c.arg(1) in c.settings
    if known:
        c.w32(c.arg(2), c.settings[c.arg(1)])
    c.ret(0 if known else -1)


def _resume(at): return lambda c: c.resume.get(at, lambda: None)()
def _value(f): return lambda c: c.ret(f(c))


IMPORT_DO = {
    "_Znwj": _value(lambda c: c.new(c.arg(0))), "_Znaj": _value(lambda c: c.new(c.arg(0))), "malloc": _value(lambda c: c.new(c.arg(0))),
    "_ZdlPv": _value(lambda c: 0), "_ZdaPv": _value(lambda c: 0), "free": _value(lambda c: 0),
    "pthread_create": _new_thread, "pthread_detach": _value(lambda c: 0),
    "_ZN13BackupManager9Bkup_ReadEiPv": _bkup_read,
    "_ZN27CmnForUseMultipleViewStatus18getMovieModeStatusEv": _value(lambda c: int(c.movie)),
    "testmode_debugPrint": _value(lambda c: 0),
    "memmove": _copy, "memcpy": _copy, "__aeabi_memcpy": _copy, "memset": _fill,
}
CLASS = {n: struct.unpack_from("<I", LIBS[0].image, CANVAS_CLASS - OBJ + n)[0] & ~1 for n in (0x1C, 0x2C, 0x30)}
STUB_AT = {
    CLASS[0x2C]: _value(lambda c: 0), CLASS[0x30]: _value(lambda c: 0), CLASS[0x1C]: _value(lambda c: 0),      # what postRender does around a redraw
    OBJ + 0xA24B20: _value(lambda c: ZERO), OBJ + 0xA39364: _setting,                # Sony's store of camera settings
    OBJ + 0x5E1078: _value(lambda c: GE), OBJ + 0x60DFB0: _value(lambda c: CANVAS), OBJ + 0x611FB4: _value(lambda c: 0),
    OBJ + 0x6120E8: _scene(1), OBJ + 0x61211E: _scene(0), OBJ + 0x812344: _rect,
    OBJ + 0x863EDE: _value(lambda c: 0), OBJ + 0x863EEC: _value(lambda c: 0),        # the event queue's lock
    OBJ + 0x8626D2: _enqueue, OBJ + 0x8626C6: _value(lambda c: 1),
    OBJ + 0x134808: _value(lambda c: 0),                                             # viewManagerIf::getModelInfo: nothing known
    VIEW + 0x3DD51C: _value(lambda c: c.taking),                                     # captureStatus()
    VIEW + 0x15AA58: _request, VIEW + 0x15C7B8: _list_add, VIEW + 0x15D230: _list_new, VIEW + 0x161950: _value(lambda c: MODEL),
    STUBS + 0x200 + 0x44: lambda c: (c.requests.append(("model", c.arg(1), c.arg(2))), c.ret(0)),
    VIEW + H["SET_TEXT"]: _menu_text, VIEW + H["SET_MODE"]: _value(lambda c: 0), VIEW + 0x58308C: _refresh,
    **{VIEW + a: _resume(VIEW + a) for a in (0x5828DA, 0x582A2E, 0x582FD8)},
}


# ---------------- reading the message off the screen ----------------
SRC = (HERE / "button_keys.c").read_text()
SIGNS = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.:/()+"
FONT = {ch: [tuple(map(int, t.split(","))) for t in re.findall(r"R\(([\d,]+)\)", row)] for ch, row in
        zip(SIGNS, re.findall(r"^    \{ (R\(.*?) \},", re.search(r"FONT\[\]\[7\] = \{(.*?)\n\};", SRC, re.S)[1], re.M))}
WIDE = {".": 3, ":": 3, "(": 3, ")": 3, " ": 4, "I": 4}


def strokes(text, x, y):
    out = []
    for ch in text.upper().replace("&", "+"):
        out += [(x + a * 2, y + b * 2, w * 2, h * 2) for a, b, w, h in FONT.get(ch, [])]
        x += WIDE.get(ch, 6) * 2
    return out, x


def read_box(cam):
    """The message of a button mod as it stands on the screen: "C1 LOOK 17/56: ...", or "" when there is none."""
    r, out = cam.rects, []
    for i, ((x, y, w, h), col) in enumerate(r):
        if (y, h) != (38, 30) or col != (0x10, 0x10, 0x14, 0xFF):
            continue
        assert 0 <= x and x + w <= 640 and w <= 636 and r[i + 1] == ((x, y, 4, h), (0xFF, 0x8C, 0x1A, 0xFF)), r[i:i + 2]
        rest, k, line = r[i + 2:], 0, []
        for colour, start in (((0xFF, 0x8C, 0x1A, 0xFF), x + 12), ((0xFF,) * 4, None)):
            at, part = start if start else at + 10, ""
            mine = []
            while k < len(rest) and rest[k][1] == colour:
                mine.append(rest[k][0])
                k += 1
            j = 0
            while j < len(mine):
                fits = [c for c in SIGNS if [(at + a * 2, 46 + b * 2, ww * 2, hh * 2) for a, b, ww, hh in FONT[c]] == mine[j:j + len(FONT[c])]]
                if fits:
                    c = max(fits, key=lambda c: len(FONT[c]))
                    j += len(FONT[c])
                else:
                    c = " "
                    assert at < 640, f"strokes that are no sign: {mine[j:j + 3]} after {part!r}"
                part += c
                at += WIDE.get(c, 6) * 2
            assert at <= x + w, "text sticks out of its box"
            line.append(part)
        out.append(" ".join(line))
    assert len(out) <= 1, out
    return out[0] if out else ""
