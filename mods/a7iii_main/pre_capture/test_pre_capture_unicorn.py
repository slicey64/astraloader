#!/usr/bin/env python3
"""Runs the finished PreCapture.mod (ARM code, as packed) inside Sony's own handler for a running burst.

Real: the mod, its hooks as the loader writes them, and SeqStillCap's handler of firmware 4.04 (libObj +0xa74c2c) with its
counters and its decision when a burst is over. Simulated: the camera processor (exposes, develops, and stops when its memory is
full), the recorder (gives every photo a number, writes it, frees its memory), Sony's message objects (counted, so that a
message or a piece of memory that is lost or freed twice is noticed), the UI and the user's finger. Every thread can be
stopped after any instruction of the mod, so that the others get in between ("grain").
FW_LIB = folder with libObj.so and viewUnified2.so from firmware 4.04.
"""
import collections
import heapq
import os
import pathlib
import random
import re
import struct
import sys

from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_MEM_INVALID, UC_HOOK_MEM_WRITE, UC_MODE_THUMB, Uc, UcError
from unicorn import arm_const as A

HERE = pathlib.Path(__file__).resolve().parent
MOD = pathlib.Path(os.environ.get("MOD_PATH", HERE / "build/PreCapture.mod"))
LIB = pathlib.Path(os.environ["FW_LIB"])
OBJ, VU = 0x09000000, 0x18000000                         # where the libraries sit here
REF = {"libObj.so": 0x062C0000, "viewUnified2.so": 0x1436C000}
LIVE = {"libObj.so": OBJ, "viewUnified2.so": VU}
CODE, HEAP, STACKS, PAGES, HALT = 0x50000000, 0x51000000, 0x52000000, 0x53000000, 0x5F000000
MAPPED = {0x4339: PAGES, 0x3911: PAGES + 0x1000, 0x4758: PAGES + 0x2000, 0x433C: PAGES + 0x3000}
SCREEN = MAPPED[0x433C] + 0xD21
KEEP = (1, 0, 1, 0, 1)
R = [getattr(A, f"UC_ARM_REG_R{i}") for i in range(13)]
SP, LR, PC, TP = A.UC_ARM_REG_SP, A.UC_ARM_REG_LR, A.UC_ARM_REG_PC, A.UC_ARM_REG_C13_C0_3
OBJ_BYTES, VU_BYTES = (LIB / "libObj.so").read_bytes(), (LIB / "viewUnified2.so").read_bytes()

S1, S1U, S2, S2U = 0x15010022, 0x15010021, 0x15010032, 0x15010031
NOTE, POWER_OFF, POWER_ON, DIAL, MENU = 0x150701A0, 0x15010012, 0x15010011, 0x15070050, 0x15010112
LIVE_VIEW, LOCKED, STARTED, FAILED = 0x31008500, 0x31008501, 0x31008503, 0x310085E4
PAINT_N = 0x12F3430
GE, CANVAS, CAMOBJ, CAPWAI, PIN4, PIN6, UI_TREE, NAME = (HEAP + x for x in (0x100, 0x500, 0x1000, 0x2100, 0x2200, 0x2300, 0x2400, 0x2500))
STORE = 0x5C0FFEE0                                                                   # Sony's store of camera settings: only passed on
HANDLER, ANSWER = 0xA74C2C, 0xA74864
JPEG, RAW, BOTH, MANY = range(4)
OFF, HOLD, AFTER, DROP = range(4)
BEFORE, WAIT = (5, 10, 15, 20, 30), (10, 30, 60, 120, 300)


def parse_mod(raw):
    magic, ver, flags, name, csz, _, bss, on, off, nh = struct.unpack_from("<III32sIIIIII", raw)
    assert magic == 0x444F4D53 and ver == 2 and flags & 4 and flags & 32 and not flags & (8 | 16), hex(flags)
    hooks = []
    for i in range(nh):
        h = raw[68 + 40 * i:108 + 40 * i]
        va, n, fix = struct.unpack_from("<IBB", h)
        hooks.append((va, n, fix, h[8:24], h[24:40]))
    pos = 68 + 40 * nh
    code = bytearray(raw[pos:pos + csz])
    pos += csz
    m, nlib, nrel = struct.unpack_from("<IHH", raw, pos)
    assert m == 0x31434C52
    pos += 8
    libs = []
    for _ in range(nlib):
        lo, _ = struct.unpack_from("<II", raw, pos)
        n = raw[pos + 8:pos + 32].split(b"\0")[0].decode()
        assert lo == REF[n]
        libs.append(LIVE[n] - lo)
        pos += 32
    for _ in range(nrel):
        e, = struct.unpack_from("<I", raw, pos)
        pos += 4
        o = e & 0xFFFFFF
        struct.pack_into("<I", code, o, (struct.unpack_from("<I", code, o)[0] + libs[e >> 24]) & 0xFFFFFFFF)
    return dict(name=name.split(b"\0")[0].decode(), code=code, bss=bss, on=on, off=off, hooks=hooks, tail=raw[pos:])


def fields(name):
    """Offsets inside a struct, from the C source."""
    src = (HERE / "pre_capture.c").read_text()
    body = re.search(r"struct %s \{(.*?)\n\};" % name, src, re.S).group(1)
    out, off = {}, 0
    for typ, names in re.findall(r"^\s*(uint8_t|uint32_t|char|struct photo)\s+([^;]+);", body, re.M):
        for n in names.split(","):
            name, *dims = re.split(r"[\[\]]+", n.strip().rstrip("]"))
            size = {"uint8_t": 1, "char": 1, "uint32_t": 4}.get(typ) or PHOTO
            off = (off + min(size, 4) - 1) // min(size, 4) * min(size, 4)
            out[name] = off
            for d in dims:
                size *= {"K_N": 3, "NP": 96}.get(d) or int(d)
            off += size
    return out, off


PH, PHOTO = fields("photo")
F, STATE = fields("pc_state")
MODF = parse_mod(MOD.read_bytes())
assert MODF["name"] == "Pre-Capture" and b"SMNU" in MODF["tail"] and STATE <= MODF["bss"] == 8192


def presets():
    """The settings page as packed: {label: (options, preset)}, in the order of the loader's bytes."""
    t = MODF["tail"][MODF["tail"].index(b"SMNU"):]
    out, text = {}, lambda b: b.split(b"\0")[0].decode()
    for i in range(t[4]):
        at = 12 + i * (28 + 6 * 18)
        out[text(t[at + 4:at + 28])] = ([text(t[at + 28 + 18 * k:at + 46 + 18 * k]) for k in range(t[at])], t[at + 1])
    return out


PRESETS = presets()


def symbols():
    from elftools.elf.elffile import ELFFile
    with (MOD.parent / "pre_capture.elf").open("rb") as f:
        t = ELFFile(f).get_section_by_name(".symtab")
        return {s.name: s["st_value"] & ~1 for s in t.iter_symbols() if s["st_info"]["type"] == "STT_FUNC"}


SYMS = symbols()


class Thread:
    def __init__(self, i, name):
        self.name, self.tp, self.sp = name, 0x40001000 + i * 0x1000, STACKS + (i + 1) * 0x40000 - 0x100
        self.jobs, self.ctx, self.wake, self.done = collections.deque(), None, 0, None


class Photo:
    def __init__(self, ident, burst, index, handles, t):
        self.id, self.burst, self.index, self.handles, self.t = ident, burst, index, handles, t
        self.all, self.seen_at, self.done_at, self.phase, self.freed_at = list(handles), None, None, None, None


class Burst:
    def __init__(self, ident, seq, by):
        self.id, self.seq, self.by, self.photos, self.over, self.told_total = ident, seq, by, [], False, False
        self.asked_end = False


class Body:
    """What Sony's message objects share: they only count it."""

    def __init__(self, cat, ident):
        self.cat, self.id, self.par, self.refs, self.photo, self.ev, self.parts = cat, ident, {}, 1, None, None, {}


class Cam:
    """The mod, Sony's handler, and a simulated camera around them."""

    def __init__(self, cfg=tuple(d for _, d in PRESETS.values()), kind=BOTH, room=40, every=100, dev=130, write=60, answer=3, seed=0, grain=0, joins=True,
                 drive=1, silent=2, mode=1, num=1, movie=False, refuse=0, af=60, fail=lambda what, n: 0, end_first=False, ui_lag=4,
                 max_burst=0, bad_bytes=False, dead=(), pace=None, first=50, started=3, store=(), no_start=False, card=1):
        u = self.u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        for base, size in ((CODE, 0x100000), (HEAP, 0x400000), (STACKS, 0x200000), (PAGES, 0x10000), (HALT, 0x1000)):
            u.mem_map(base, size)
        for base, b in ((OBJ, OBJ_BYTES), (VU, VU_BYTES)):
            u.mem_map(base, (len(b) + 0x200000) & ~0xFFFFF)
            u.mem_write(base, b)
        self.base = CODE + 0x100
        u.mem_write(self.base, bytes(MODF["code"]))
        self.st = self.base + ((len(MODF["code"]) + 3) & ~3)
        self.rnd, self.grain = random.Random(seed), grain
        self.now, self.q, self.n = 1000, [], 0
        self.kind, self.room, self.every, self.dev, self.write, self.answer = kind, room, every, dev, write, answer
        self.joins, self.drive, self.silent, self.mode, self.num, self.refuse, self.af, self.card = joins, drive, silent, mode, num, refuse, af, card
        self.last_end = -9999
        self.store, self.no_start = {0x9571: 0xAB, 0x9A90: 0x532, **dict(store)}, no_start
        self.first, self.started = first, started                                   # ms to the first photo of a burst, to "started"
        self.pace = dev // 2 if pace is None else pace                              # developing: at least so long from one photo to the next
        self.fail, self.end_first, self.ui_lag, self.max_burst, self.dead = fail, end_first, ui_lag, max_burst, set(dead)
        self.ui, self.cam, self.keys, self.worker = (Thread(i, n) for i, n in enumerate(("ui", "camera", "keys", "worker")))
        self.threads, self.cur = [self.ui, self.cam, self.keys, self.worker], None
        self.log, self.errors, self.cmds, self.events, self.seen, self.presses = [], [], [], [], [], []
        self.objs, self.pars, self.lists, self.free_list = {}, {}, {}, collections.defaultdict(list)
        self.brk, self.live_bodies, self.syscalls = HEAP + 0x100000, 0, collections.Counter()
        # camera processor
        self.finger, self.pc, self.burst, self.bursts, self.photos, self.exposing, self.waiting = {S1: 0, S2: 0}, False, None, [], {}, False, False
        self.mem, self.handle, self.next_id, self.next_burst, self.dev_free_at, self.inuse = {}, 0x100, 5000, 70, 0, 0
        self.first_id = self.next_id
        # recorder
        self.rq, self.rbusy, self.numbers, self.saved, self.developed, self.group_ends, self.sent = collections.deque(), False, [], [], [], [], 0
        self.notes = self.fails = 0
        self.capwai, self.over = {}, []
        self.marks = []
        self.scene, self.rects, self.screen, self.last_draw, self.awake = 0, [], "", 0, []
        u.mem_write(OBJ + 0x075E88B8 - 0x062C0000, struct.pack("<I", 0x12340))
        u.mem_write(CAMOBJ + 0x99C, struct.pack("<I", CAPWAI))
        u.mem_write(NAME, b"@M00F\0")
        self.poke_path(8 if movie else 2)
        self.mapped, self.bad_map, self.screen_writes, self.start_flags = set(), None, [], []
        u.mem_write(MAPPED[0x3911] + 0x900, bytes.fromhex("00235b4ab25892f8b12002f01002002a18bf002300e0012304f5c64282f8a8307bb124f08df83af683ff03685b699847"))
        u.mem_write(MAPPED[0x3911] + 0x970, bytes.fromhex("024607463e4b4046f35893f8b11001f01001d1f1010138bf00212cf059f24046"))
        u.mem_write(MAPPED[0x4758] + 0x2AC, struct.pack("<I", 0x6433CC70))
        u.hook_add(UC_HOOK_MEM_WRITE, self.screen_write, begin=PAGES, end=PAGES + 0xffff)
        if bad_bytes:
            u.mem_write(OBJ + 0xA95B84, b"\0" * 4)
        self.stubs()
        u.hook_add(UC_HOOK_INTR, self.svc)
        u.hook_add(UC_HOOK_MEM_INVALID, self.bad)
        if grain:
            self.inside = set()
            u.hook_add(UC_HOOK_CODE, self.slicer, begin=self.base, end=self.st - 1)
        for i, v in enumerate(cfg):
            u.mem_write(self.st + i, bytes([v]))
        self.cfg = cfg

    # ---- memory
    def screen_write(self, u, access, addr, size, value, data):
        assert self.cur is self.worker and MAPPED[0x433C] in self.mapped
        assert addr == SCREEN and size == 1, (hex(addr), size, value)
        assert u.mem_read(addr, 1)[0] ^ value == 16
        self.screen_writes.append(value)

    def word(self, a):
        return struct.unpack("<I", self.u.mem_read(a, 4))[0]

    def get(self, name):
        return self.word(self.st + F[name])

    def put(self, name, v):
        self.u.mem_write(self.st + F[name], struct.pack("<I", v))

    def text(self):
        return bytes(self.u.mem_read(self.st + F["text"], 44)).split(b"\0")[0].decode()

    def records(self):
        out = []
        for i in range(96):
            a = self.st + F["ph"] + i * PHOTO
            used = self.u.mem_read(a + PH["used"], 1)[0]
            if used:
                out.append((self.word(a), used))
        return out

    def poke_path(self, v):
        self.u.mem_write(PAGES + 0xE28, struct.pack("<I", v))

    def alloc(self, n):
        n = (n + 15) & ~15
        if self.free_list[n]:
            return self.free_list[n].pop()
        self.brk += n
        assert self.brk < HEAP + 0x400000
        return self.brk - n

    def release(self, a, n):
        n = (n + 15) & ~15
        self.u.mem_write(a, b"\xDD" * n)
        self.free_list[n].append(a)

    def bad(self, u, access, addr, size, value, ud):
        raise AssertionError(f"bad memory access at {addr:#x}, pc {u.reg_read(PC):#x}, thread {self.cur.name}")

    # ---- time and threads
    def at(self, ms, f, *a):
        self.n += 1
        heapq.heappush(self.q, (self.now + ms, self.n, f, a))

    def job(self, th, addr, args=(), done=None, before=None):
        """addr: a function of the mod (its name) or a place in libObj."""
        if not th.jobs and th.ctx is None:
            th.wake = self.now
        th.jobs.append((self.base + SYMS[addr] if isinstance(addr, str) else addr, args, done, before))

    def slicer(self, u, addr, size, ud):
        """Stop after any instruction of the mod, but not inside an IT block."""
        i, = struct.unpack("<H", u.mem_read(addr, 2))
        if i >> 8 == 0xBF and i & 15:
            a = addr + 2
            for _ in range(4 - (i & -i & 15).bit_length() + 1):
                self.inside.add(a)
                a += 4 if struct.unpack("<H", u.mem_read(a, 2))[0] >> 11 in (0x1D, 0x1E, 0x1F) else 2
        self.left -= 1
        if self.left <= 0 and addr not in self.inside:
            self.cut = True
            u.emu_stop()

    def slice(self, th):
        u = self.u
        self.cur = th
        if th.ctx is None:
            addr, args, th.done, before = th.jobs.popleft()
            if before:
                before()
            for i, v in enumerate(args):
                u.reg_write(R[i], v)
            for i in range(4, 12):
                u.reg_write(R[i], 0x700 + i)
            if addr == self.base + SYMS["pc_life"]:
                self.record()
            u.reg_write(TP, th.tp)
            u.reg_write(SP, th.sp)
            u.reg_write(LR, HALT | 1)
            pc = addr
        else:
            u.context_restore(th.ctx)
            pc = th.pc
        self.sleep, self.cut, self.left = None, False, self.rnd.randrange(1, self.grain) if self.grain else 0
        u.emu_start(pc | 1, HALT, count=5000000)
        pc = u.reg_read(PC) & ~1
        if pc == HALT:
            assert u.reg_read(SP) == th.sp and [u.reg_read(R[i]) for i in range(5, 12)] == [0x700 + i for i in range(5, 12)]
            th.ctx, th.wake, r = None, self.now, u.reg_read(R[0])
            if th.done:
                th.done(r)
            return
        assert self.cut or self.sleep is not None, f"{th.name} does not come to an end, pc {pc:#x}"
        th.pc, th.ctx = pc, u.context_save()
        th.wake = self.now + (self.sleep if self.sleep is not None else self.rnd.choice((0, 0, 0, 0, 1, 3)))

    def go(self, ms):
        end = self.now + ms
        while True:
            t = self.q[0][0] if self.q else 1 << 60
            ready = [x for x in self.threads if x.ctx is not None or x.jobs]
            th = min(ready, key=lambda x: (max(x.wake, self.now), self.rnd.random() if self.grain else 0), default=None)
            tt = max(th.wake, self.now) if th else 1 << 60
            if min(t, tt) > end:
                break
            if t <= tt:
                t, _, f, a = heapq.heappop(self.q)
                self.now = max(self.now, t)
                f(*a)
            else:
                self.now = tt
                self.slice(th)
            if not self.ui.jobs and self.ui.ctx is None and "ui" not in self.dead:
                n, = self.u.mem_read(OBJ + PAINT_N, 1)
                if n or self.now - self.last_draw >= 1000:
                    self.last_draw = self.now
                    if n:
                        self.u.mem_write(OBJ + PAINT_N, bytes([n - 1]))
                    self.rects = []
                    self.job(self.ui, "pc_draw", (), lambda r, n=n: self.drawn(n))
                    self.ui.wake = self.now + self.ui_lag
        self.now = end

    def drawn(self, whole):
        assert self.scene == 0
        s = self.text() if self.rects else "" if whole else self.screen
        if s != self.screen:
            self.screen = s
            self.seen.append(s)

    def svc(self, u, intno, ud):
        nr = u.reg_read(R[7])
        a = [u.reg_read(x) for x in R[:6]]
        self.syscalls[self.cur.name] += 1
        v = 0
        if nr == 263:
            u.mem_write(a[1], struct.pack("<II", self.now // 1000, self.now % 1000 * 1000000))
        elif nr == 162:
            sec, ns = struct.unpack("<II", u.mem_read(a[0], 8))
            self.sleep = max(1, sec * 1000 + ns // 1000000)
            u.reg_write(R[0], 0)
            u.emu_stop()
            return
        elif nr == 5:
            name = bytes(u.mem_read(a[0], 40)).split(b"\0")[0]
            assert (name, a[1]) in ((b"/dev/mem", 0x80000), (b"/dev/mem", 0x80002), (b"/tmp_bt/mods/pre_capture.log", 0x441)), (name, hex(a[1]))
            v = 10 if a[1] == 0x80002 else 9
        elif nr == 4:
            self.log.append(bytes(u.mem_read(a[1], a[2])).decode().strip())
            v = a[2]
        elif nr == 192:
            if a[4] in (9, 10):
                rw = a[5] == 0x433C
                assert a[:5] == [0, 4096, 3 if rw else 1, 1, 10 if rw else 9]
                v = MAPPED[a[5]]
                assert v not in self.mapped
                if self.bad_map == a[5]:
                    v = 0xFFFFFFF4
                else:
                    self.mapped.add(v)
            else:
                self.brk = (self.brk + 0xFFF) & ~0xFFF
                v = self.alloc(max(a[1], 0x1000))
        elif nr == 91 and a[0] in MAPPED.values():
            assert a[1] == 4096
            self.mapped.remove(a[0])
        elif nr not in (6, 91, 0x0F0002, 125, 144):
            raise AssertionError(f"unexpected system call {nr}")
        u.reg_write(R[0], v)

    # ---- Sony's functions
    def stubs(self):
        u = self.u
        zero = lambda r: 0
        arm = {0x10303C: self.f_msg, 0x102838: self.f_unmsg, 0x104E18: self.f_add, 0x103420: zero, 0x10354C: lambda r: 77,
               0x103B94: lambda r: self.f_par(r, "i"), 0x102190: self.f_unpar, 0x106454: lambda r: self.f_par(r, "u"),
               0x100AEC: self.f_unpar, 0x103FF0: lambda r: self.f_par(r, "b"), 0x107360: self.f_unpar,
               0x100AA4: lambda r: self.f_par(r, "c"), 0x1028C4: self.f_unpar, 0x100A54: lambda r: self.alloc(r[0]),
               0x100A98: self.f_command, 0x10430C: self.f_thread, 0x101D7C: zero}
        thumb = {0x8629DC: self.f_ev, 0x863F88: self.f_push, 0x5E1078: lambda r: GE, 0x60DFB0: lambda r: CANVAS,
                 0x611FB4: zero, 0x6120E8: self.f_begin, 0x61211E: self.f_end, 0x812344: self.f_rect,
                 # around the handler
                 0xAD0034: self.f_from_event, 0xAE3346: lambda r: {4: PIN4, 6: PIN6}[r[1]], 0xA8D390: self.f_error,
                 0xA749B8: lambda r: 1, 0xB0B3FE: lambda r: CAPWAI, 0xA97CE0: self.f_capwai, 0xA74870: self.f_error}
        thumb.update({a: zero for a in (
            0x9FC9BA, 0x9FC99A, 0xAE34CC, 0xAE332A, 0xAE34E8, 0xAE34DA, 0xA74734, 0xB0C8CC, 0xAE33BA, 0xAE5D90, 0xAE3486, 0xB0A8B6,
            0xA8D210, 0xB0AD76, 0xB0DA5A, 0xB0DAE2, 0xB0DABE, 0xB0DB02, 0xB0DA9E, 0xB0F7B8, 0xAE3450, 0xA2956E, 0xB0ADCA, 0xB0DF5C,
            0xB0DF10, 0xA4BA60, 0xAD8880, 0xA4BC16, 0xA4BA30, 0xA4C1B8, 0xAD2E5C, 0xB0D98E, 0xB0D94A, 0xB0D9D2, 0xB0AB18, 0xB0A770,
            0xAE3384, 0xB0A8D8, 0xB0A8F6, 0xB0B634, 0xA746C0, 0xB0AB76, 0xB0A78E, 0xAE33A6, 0xAFBF14)})
        # the mod compares the first bytes of these: they stay as they are
        whole = {OBJ + 0x114444: lambda r: self.awake.append(self.now), OBJ + 0x9FC92C: lambda r: CAMOBJ, OBJ + 0x3AC55E: self.f_handle,
                 OBJ + 0xA95B84: self.f_over, OBJ + 0x103688: self.f_send, OBJ + 0x105008: self.f_copy, OBJ + 0x103194: self.f_part,
                 OBJ + 0x10023C: self.f_data, OBJ + 0x1053A0: self.f_free, OBJ + 0xA24B20: lambda r: STORE, OBJ + 0xA39364: self.f_stored,
                 VU + 0x3D0428: lambda r: self.on_ui(self.drive), VU + 0x15D230: self.f_list, VU + 0x15CB30: self.f_unlist,
                 VU + 0x15DFF0: self.f_model, VU + 0x15921C: lambda r: self.on_ui(UI_TREE), VU + 0x15F258: self.f_still, VU + 0x161814: self.f_find, VU + 0x2EF964: lambda r: self.on_ui(self.card)}
        self.fn = dict(whole)
        for a, f in arm.items():
            u.mem_write(OBJ + a, bytes.fromhex("1eff2fe1"))
            self.fn[OBJ + a] = f
        for a, f in thumb.items():
            u.mem_write(OBJ + a, bytes.fromhex("7047"))
            self.fn[OBJ + a] = f
        self.whole = set(whole)
        for a in self.fn:
            u.hook_add(UC_HOOK_CODE, self.code, begin=a, end=a)

    def code(self, u, addr, size, ud):
        v = self.fn[addr]([u.reg_read(x) for x in R[:4]])
        u.reg_write(R[0], (v or 0) & 0xFFFFFFFF)
        if addr in self.whole:
            u.reg_write(PC, u.reg_read(LR))

    def on_ui(self, v):
        assert self.cur is self.ui, "Sony's UI model asked from the wrong thread"
        return v

    # messages
    def f_msg(self, r):
        assert r[0] not in self.objs, "a message object is made twice"
        self.objs[r[0]] = Body(r[1], r[2])
        self.live_bodies += 1
        return r[0]

    def f_copy(self, r):
        assert r[0] not in self.objs, "a copy on top of another message"
        self.objs[r[0]] = b = self.objs[r[1]]
        b.refs += 1
        return r[0]

    def drop(self, b):
        b.refs -= 1
        assert b.refs >= 0
        if not b.refs:
            self.live_bodies -= 1
            for a, n in b.parts.values():
                self.release(a, n)

    def f_unmsg(self, r):
        self.drop(self.objs.pop(r[0]))

    def f_par(self, r, t):
        self.pars[r[0]] = (t, r[1])
        return r[0]

    def f_unpar(self, r):
        self.pars.pop(r[0], None)

    def f_add(self, r):
        self.objs[r[0]].par[r[1]] = self.pars[r[2]]

    def f_from_event(self, r):
        """Sony's 0xad0034: what the core has reported goes into the message."""
        nid, ev, b = r[0], r[1], self.objs[r[2]]
        b.ev = (nid, self.word(ev + 4), self.word(ev + (8 if nid == 0x101F else 0xC)))
        if (b.cat, nid) in ((0x2008, 0x101F), (0x2008, 0x1003), (0x2008, 0x1006)):
            b.photo = self.photos[b.ev[2]]

    def f_part(self, r):
        b = self.objs[r[0]]
        assert r[2] == 0x28 and b.id == 0x1000 and b.photo and b.refs > 0
        k, h = self.kind, b.photo.all
        if r[1] not in b.parts:
            if r[1] == 0x100E:
                d = struct.pack("<II", 0, k)
            elif r[1] == 0x100B and k != RAW:
                d = b"".join(struct.pack("<H14x", x) for x in ([h[0], h[0], h[1], 0, h[2], h[2], h[1], 0, 0, h[3], 0] if k != MANY else [0] * 11))
            elif r[1] == 0x100D and k in (RAW, BOTH):
                d = b"".join(struct.pack("<H14x", x) for x in [h[4], h[4], h[5], h[0] if k == BOTH else 0] + [0] * 12 + [h[6]])
            elif r[1] == 0x100C and k == MANY:
                d = struct.pack("<II", 2, 0) + b"".join(struct.pack("<H14x", x) for g in (h[:4], h[4:]) for x in (g * 3 + [0] * 11)[:11])
            else:
                return 0
            a = self.alloc(len(d))
            self.u.mem_write(a, d)
            b.parts[r[1]] = (a, len(d))
        return b.parts[r[1]][0] | 0x80000000                                       # the parameter itself is not to be read

    def f_data(self, r):
        assert r[0] & 0x80000000
        return r[0] & 0x7FFFFFFF

    def f_free(self, r):
        self.free(r[0], self.cur.name)

    def free(self, h, who):
        assert h in self.mem, f"{who} frees {h:#x}, which is not in use"
        p = self.mem.pop(h)
        p.handles.remove(h)
        if not p.handles:
            p.freed_at = self.now
            self.inuse -= 1
            self.at(1, self.core)

    def f_stored(self, r):
        assert r[0] == STORE and self.cur is self.worker
        if r[1] not in self.store:
            return 1
        self.u.mem_write(r[2], struct.pack("<II", self.store[r[1]], 1))
        return 0

    def f_capwai(self, r):
        assert r[0] == CAPWAI and r[1] not in self.capwai
        self.capwai[r[1]] = 1

    def f_over(self, r):
        assert r[0] == CAPWAI
        self.photo_over(r[1])

    def photo_over(self, ident):
        assert self.capwai.get(ident) == 1, f"photo {ident} is over twice, or before it was finished"
        self.capwai[ident] = 0

    def f_error(self, r):
        self.errors.append((self.now, self.u.reg_read(LR)))

    # what goes to the recorder
    def f_send(self, r):
        b = self.objs[r[1 + 1]]
        if r[0] == PIN6:
            assert r[1] == 0x1003
            self.notes += 1
            return 0
        assert r[0] == PIN4 and b.cat == 0x2008 and r[1] == (0x1002 if b.id == 0x1000 else 0x1003)
        self.sent += 1
        code = self.fail({0x1001: "exposed", 0x1002: "developed", 0x1000: "finished", 0x1004: "end"}[b.id], self.sent)
        if code:
            self.fails += 1
            return code
        b.refs += 1
        self.rq.append(b)
        self.at(1, self.recorder)
        return 0

    def recorder(self):
        if self.rbusy or not self.rq:
            return
        b = self.rq.popleft()
        p, t = b.photo, 1
        if b.id == 0x1001:
            assert p.id not in self.numbers, "a photo gets two numbers"
            self.numbers.append(p.id)
            self.at(self.answer, self.answers, p.burst)
        elif b.id == 0x1002:
            assert p.id in self.numbers or self.fails, "developed before exposed"
            self.developed.append(p.id)
        elif b.id == 0x1000:
            assert p.id in self.numbers or self.fails, "a picture without a number"
            t = self.write
        else:
            self.group_ends.append(b.par[0x101A][1])
        self.rbusy = True
        self.at(t, self.written, b)

    def written(self, b):
        self.rbusy = False
        if b.id == 0x1000:
            for h in list(b.photo.handles):
                self.free(h, "the recorder")
            self.photo_over(b.photo.id)
            self.saved.append(b.photo.id)
        self.drop(b)
        self.recorder()

    def answers(self, burst):
        """The recorder's answer to "exposed": Sony counts it and looks whether the burst is over."""
        if burst.over:
            self.errors.append((self.now, "an answer for a burst that is over"))
            return
        self.job(self.cam, OBJ + ANSWER, (burst.seq,))
        self.handler(burst, None)

    # ---- the camera processor
    def handler(self, burst, ev):
        """Sony's handler, on the camera thread."""
        def before():
            assert not burst.over, "a report for a burst that is over"
            a = 0
            if ev:
                a = HEAP + 0x3000
                self.u.mem_write(a, b"\0" * 0x200)
                self.u.mem_write(a, ev)
                nid, ident = struct.unpack_from("<H", ev, 2)[0], struct.unpack_from("<I", ev, 8)[0]
                if nid == 0x101F:
                    p = self.photos[ident]
                    p.seen_at, p.phase = self.now, self.get("phase")
            self.u.mem_write(burst.seq + 0x1C, struct.pack("<I", a))

        def done(r):
            assert r in (1, 2), hex(r)
            burst.over = r == 1
            if ev and ev[2:4] == b"\x1f\x10":
                self.photos[struct.unpack_from("<I", ev, 8)[0]].done_at = self.now
        self.job(self.cam, OBJ + HANDLER, (burst.seq,), done, before)

    def report(self, ident, ms=0):
        """The camera's own reports reach the UI's queue like the buttons."""
        self.at(ms, self.event, ident)

    def event(self, ident):
        ev = self.alloc(16)
        self.u.mem_write(ev, struct.pack("<IIBB", 0, ident, 4, 1))

        def done(r):
            assert not self.syscalls["keys"], "the event hook must not make system calls"
            self.release(ev, 16)
            self.events.append((self.now, ident))
        self.job(self.keys, "pc_on_event", (ev,), done)

    def wanted(self):
        return self.pc or self.finger[S2]

    def core(self):
        """Begin a burst, take the next photo, or wait for memory."""
        if self.exposing or not self.wanted() and not self.burst:
            return
        if not self.burst:
            seq = self.alloc(0x100)
            self.u.mem_write(seq, b"\0" * 0x100)
            self.u.mem_write(seq + 0x14, struct.pack("<IIII", 0xA003, NAME, 0, CAMOBJ))
            self.u.mem_write(seq + 0x48, b"\3")
            self.u.mem_write(seq + 0xA4, b"\1")
            self.next_burst += 1
            self.burst = Burst(self.next_burst, seq, "finger" if self.finger[S2] else "pc")
            self.burst.close = self.now - self.last_end < 45                        # begun before "live view is back" was reported for the one before
            self.bursts.append(self.burst)
            self.report(STARTED, self.started)
        b = self.burst
        if b.photos and (not self.wanted() or b.asked_end or b.told_total or len(b.photos) == self.max_burst):
            self.burst = None
            self.last_end = self.now
            self.report(LIVE_VIEW, 40)
            self.at(45, self.core)
            if not b.told_total:
                self.total(b)
            return
        if self.inuse >= self.room:                                                 # comes back when a photo is freed
            return
        self.exposing = True
        self.asked = bool(self.finger[S2]) or not b.photos and b.by == "finger"      # the user has asked for this one
        self.at(self.every if b.photos else self.first, self.exposed, b)

    def total(self, b):
        b.told_total = True
        self.handler(b, struct.pack("<BBHIII", 4, 0, 0x1007, b.id, 0, len(b.photos)))

    def exposed(self, b):
        self.exposing = False
        self.next_id += 1
        hs = set()
        for _ in range({JPEG: 4, RAW: 7, BOTH: 7, MANY: 8}[self.kind]):
            self.handle += 1
            hs.add(self.handle)
        if self.kind == RAW:                                                        # no JPEG parts
            hs = set(sorted(hs))
        p = self.photos[self.next_id] = Photo(self.next_id, b, len(b.photos), hs, self.now)
        p.all = sorted(hs)
        p.asked = self.asked
        if self.kind == RAW:
            for h in p.all[:4]:
                hs.discard(h)
        for h in hs:
            self.mem[h] = p
        self.inuse += 1
        b.photos.append(p)
        last = self.end_first and (not self.wanted() or b.asked_end or len(b.photos) == self.max_burst)
        if last:
            self.total(b)
        self.handler(b, struct.pack("<BBHII", 4, 0, 0x101F, b.id, p.id))
        t = max(self.now + self.dev, self.dev_free_at + self.pace)
        self.dev_free_at = t
        self.at(t - self.now, self.handler, b, struct.pack("<BBHIII", 4, 0, 0x1003, b.id, 0, p.id))
        self.at(t - self.now + 5, self.handler, b, struct.pack("<BBHIIII", 4, 0, 0x1006, b.id, 0, p.id, p.index))
        self.at(1, self.core)

    # Sony's commands from the mod
    def f_command(self, r):
        assert r[0] == 0xCA3E8A and self.cur is self.worker
        b = self.objs[r[1]]
        assert b.cat == 0x3100
        c = (b.id, *[(k, v) for k, v in b.par.items()])
        self.cmds.append((self.now, b.id))
        if b.id == 0x750A:
            self.start_flags.append(self.u.mem_read(SCREEN, 1)[0])
            assert c == (0x750A, (0x9836, ("i", 0x3FA)))
            if self.no_start:                                                       # Sony's rules say no: the answer comes at once, no event
                return 0xA000
            if self.refuse:
                self.refuse -= 1
                self.report(FAILED, 6)
                return 0
            self.at(4, self.trigger, True)
        else:
            assert c == (0x750C, (0x9837, ("i", 0x3FB)))
            self.at(4, self.trigger, False)
        return 0

    def trigger(self, on):
        self.pc = on
        self.core()

    def f_handle(self, r):
        assert r[0] == 8
        return 0xCA3E8A

    def f_ev(self, r):
        self.u.mem_write(r[0], struct.pack("<IIBB", 0, r[1], r[2] & 255, r[3] & 255))

    def f_push(self, r):
        assert r[0] == 0x12340 and r[2] == 1 and self.cur is self.worker
        assert self.word(r[1] + 4) == NOTE, "the mod must never imitate a button"
        self.release(r[1], 16)
        return 1

    def f_thread(self, r):
        self.job(self.worker, r[2] & ~1, (r[3],))
        self.u.mem_write(r[0], struct.pack("<I", 77))
        return 0

    # the UI
    def f_list(self, r):
        self.on_ui(0)
        assert r[0] not in self.lists and r[1] == 0
        self.lists[r[0]] = None
        return r[0]

    def f_unlist(self, r):
        del self.lists[r[0]]

    def f_still(self, r):
        assert self.on_ui(r[0]) == UI_TREE
        return NAME

    def f_model(self, r):
        assert r[2] in self.lists and r[3] == 0
        self.lists[r[2]] = (bytes(self.u.mem_read(r[0], 5)).decode(), r[1])
        return 1

    def f_find(self, r):
        v = {("@M00B", 0x0F, 0x12C): self.mode, ("@M00B", 0x35, 0x1B8): self.num, ("@M00F", 0x6C, 0x293): self.silent}.get((*self.lists[r[0]], r[1]))
        if v is None:
            return 0
        self.u.mem_write(HEAP + 0x2600, struct.pack("<5I", 0, 0, 0, 0, v))
        return HEAP + 0x2600

    def f_begin(self, r):
        self.on_ui(0)
        self.scene += 1

    def f_end(self, r):
        self.scene -= 1

    def f_rect(self, r):
        assert self.scene == 1 and r[0] == CANVAS
        x, y, w, h = struct.unpack("<4h", self.u.mem_read(r[2], 8))
        assert x >= 0 and y >= 0 and w > 0 and h > 0 and x + w <= 640 and y + h <= 480, (x, y, w, h)
        self.rects.append((x, y, w, h))
        if y < 20 or y > 450:
            self.marks.append((self.now, self.get("last"), (x, y, w, h), bytes(self.u.mem_read(r[1], 4))))

    # ---- the loader
    REC = HEAP + 0x2800

    def record(self):
        rec = bytearray(0x120)
        rec[:12] = b"Pre-Capture\0"
        rec[0x8C:0x8F] = 2, 1, 0
        struct.pack_into("<3I", rec, 0x94, len(MODF["code"]), MODF["bss"], self.base)
        self.u.mem_write(self.REC, bytes(rec))
        self.u.reg_write(R[4], self.REC)

    def shows_err(self):
        return self.u.mem_read(self.REC + 0x8E, 1)[0] == 1

    def hooks(self, on):
        for va, n, fix, orig, tmpl in MODF["hooks"]:
            t = bytearray(tmpl)
            tgt, = struct.unpack_from("<I", t, fix)
            struct.pack_into("<I", t, fix, (self.base + tgt) | 1)
            if va - REF["libObj.so"] != 0x863FC8:                                   # that one has a test of its own
                self.u.mem_write(OBJ + va - REF["libObj.so"], bytes(t[:n]) if on else orig[:n])
        self.u.ctl_remove_cache(OBJ + 0xA75000, OBJ + 0xA76000)

    def start(self):
        self.hooks(True)
        done = []
        self.job(self.ui, "pc_life", (1,), done.append)
        while not done:
            self.go(5)
        self.go(50)
        return self

    def off(self):
        done, t = [], self.now
        self.job(self.ui, "pc_off", (0,), done.append)
        while not done:
            self.go(5)
            assert self.now - t < 7000, "switching off takes too long"
        self.hooks(False)
        assert self.worker.ctx is None and not self.worker.jobs, "the thread lives on"
        return self.now - t

    # ---- the user
    def contact(self, k, on):
        self.finger[k] = on
        if k == S1 and on and self.af is not None:
            self.report(LOCKED, self.af)
        if k == S2:
            if on and self.burst and not self.joins:
                self.burst.asked_end = True                                         # another idea of what the core may do
            self.at(8, self.core)
        self.report({(S1, 1): S1, (S1, 0): S1U, (S2, 1): S2, (S2, 0): S2U}[k, on], self.ui_lag)
        if k == S2:
            self.presses.append((self.now, on))

    def half(self, ms=0):
        self.contact(S1, 1)
        self.go(ms)
        return self

    def full(self, ms=0):
        self.contact(S2, 1)
        self.go(ms)
        return self

    def to_half(self, ms=0):
        self.contact(S2, 0)
        self.go(ms)
        return self

    def let_go(self, ms=0):
        if self.finger[S2]:
            self.contact(S2, 0)
        self.contact(S1, 0)
        self.go(ms)
        return self

    # ---- checks
    def order(self):
        assert self.numbers == sorted(self.numbers) and self.saved == sorted(self.saved), "the order of the photos is wrong"

    def clean(self, ms=20000):
        """Wait until everything is written, then nothing may be left anywhere."""
        t = self.now
        while self.now - t < ms and (self.mem or self.rq or self.rbusy or self.burst or any(not b.over for b in self.bursts)):
            self.go(50)
        self.go(200)
        left = [p.id for p in self.photos.values() if p.handles]
        assert not left, f"photos still in memory: {left}, box {self.text()!r}, phase {self.get('phase')}, log {self.log[-6:]}"
        assert all(b.over for b in self.bursts), f"burst not over: {[(b.id, len(b.photos), [self.word(b.seq + o) for o in (0x54, 0x60, 0x64, 0x78)]) for b in self.bursts if not b.over]}"
        assert not self.objs and not self.live_bodies, f"messages left: {len(self.objs)}, {self.live_bodies}"
        assert not self.pars and not self.lists and not any(self.capwai.values()) and not self.errors, self.errors[:3]
        assert not self.records() and self.get("held") == 0 and self.get("lock") == 0
        self.order()
        assert sorted(self.numbers) == sorted(self.saved), "a number without a picture"
        return self

    def ids(self, burst=-1):
        return [p.id for p in self.bursts[burst].photos]

    def at_press(self, i=-1):
        """Photos the mod had been told of before the full press reached it, and after."""
        t = [t for t, e in self.events if e == S2][i]
        ps = [p for b in self.bursts for p in b.photos]
        return [p.id for p in ps if p.seen_at < t], [p.id for p in ps if p.seen_at >= t]


# ---------------------------------------------------------------- tests
def test_the_simulator_can_stop_anywhere():
    """Stopping after any instruction and going on must not change what the code does."""
    u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    u.mem_map(CODE, 0x1000)
    u.mem_write(CODE, bytes.fromhex("0130") * 40 + bytes.fromhex("0129" "08bf" "6430") + bytes.fromhex("0130") * 10)
    left = [0]

    def cut(u, addr, size, ud):
        left[0] -= 1
        if left[0] == 0:
            u.emu_stop()
    u.hook_add(UC_HOOK_CODE, cut)
    for step in range(1, 40):
        u.reg_write(R[0], 0)
        u.reg_write(R[1], 1)
        pc, end, n = CODE, CODE + 106, 0
        while pc != end and n < 200:
            left[0], n = step + 1, n + 1
            u.emu_start(pc | 1, end)
            pc = u.reg_read(PC) & ~1
            ctx = u.context_save()
            u.reg_write(R[0], 999)
            u.context_restore(ctx)
            if pc == CODE + 84:                                                     # not inside the IT block
                left[0] = 0
                break
        assert pc == CODE + 84 or u.reg_read(R[0]) == 150, (step, hex(pc), u.reg_read(R[0]))


def test_hooks_are_sonys_bytes():
    """The bytes the loader checks before patching are the real 4.04 bytes, and nobody jumps into the patched range."""
    from capstone import CS_ARCH_ARM, CS_MODE_THUMB, Cs
    sites = {va - REF["libObj.so"]: n for va, n, *_ in MODF["hooks"]}
    assert sorted(sites) == [0x863FC8, 0xA751B8, 0xA75408, 0xA75B22, 0xA75E34] and set(sites.values()) == {12}
    for va, n, fix, orig, tmpl in MODF["hooks"]:
        assert OBJ_BYTES[va - REF["libObj.so"]:][:n] == orig[:n]
    cs = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    cs.skipdata = True
    for lo, hi in ((0x863F88, 0x864040), (0xA74C2C, 0xA76600)):
        for i in cs.disasm(OBJ_BYTES[lo:hi], lo):
            m = re.match(r"(b\w*|cbn?z)(\.w)?$", i.mnemonic)
            if m and "#0x" in i.op_str and i.mnemonic not in ("bl", "blx", "bic", "bfi"):
                to = int(i.op_str.split("#")[-1], 16)
                assert not any(s < to < s + n for s, n in sites.items()), (hex(i.address), hex(to))


def test_event_hook_is_invisible():
    out = []
    for patched in (False, True):
        c, seen = Cam(), []
        u = c.u
        if patched:
            va, n, fix, orig, tmpl = next(h for h in MODF["hooks"] if h[0] == 0x06B23FC8)
            t = bytearray(tmpl)
            struct.pack_into("<I", t, fix, (c.base + struct.unpack_from("<I", t, fix)[0]) | 1)
            u.mem_write(OBJ + 0x863FC8, bytes(t[:n]))
        u.mem_write(OBJ + 0x8626D2, bytes.fromhex("0120022103224ff0070c7047"))      # movs r0,#1 r1,#2 r2,#3; mov.w r12,#7; bx lr
        u.hook_add(UC_HOOK_CODE, lambda u, a, s, d: seen.append((u.reg_read(R[0]), u.reg_read(R[1]), u.reg_read(SP) & 7)),
                   begin=OBJ + 0x8626D2, end=OBJ + 0x8626D2)
        u.mem_write(HEAP + 0x3000, struct.pack("<I", HEAP + 0x3100))
        u.mem_write(HEAP + 0x3100, struct.pack("<IIII", 0x111, 0x222, 0x333, 0x444))
        u.mem_write(HEAP + 0x4000, struct.pack("<IIBB", 0, S2, 4, 1))
        for r, v in {0: 9, 1: 8, 2: 7, 3: 6, 4: HEAP + 0x3000, 5: HEAP + 0x4000, 6: 66, 7: 77, 8: 1, 9: 99, 10: 100, 11: 111, 12: 12}.items():
            u.reg_write(R[r], v)
        sp = STACKS + 0x10000
        u.reg_write(SP, sp)
        u.mem_write(sp - 0x100, b"\x55" * 0x200)
        u.emu_start((OBJ + 0x863FC8) | 1, OBJ + 0x863FD4, count=5000)
        assert u.reg_read(PC) & ~1 == OBJ + 0x863FD4
        out.append(([u.reg_read(x) for x in R], u.reg_read(SP), bytes(u.mem_read(sp, 0x100)), seen))
    assert out[0] == out[1], (out[0][0], out[1][0], out[0][3], out[1][3])
    assert out[0][3] == [(0x222, HEAP + 0x4000, 0)]


def test_without_the_mod():
    """The simulation itself: Sony's handler, without the hooks, saves every photo and finds the end of the burst."""
    for kind in range(4):
        c = Cam(kind=kind)
        c.half(200).full(1000).let_go(100)
        c.clean()
        assert c.saved == c.ids() and len(c.saved) > 8 and c.group_ends == [c.bursts[0].id] and len(c.bursts) == 1


def test_saves_the_photos_before_the_press():
    for kind in range(4):
        for i, n in enumerate(BEFORE):
            c = Cam(cfg=(i, 0, 1, 0), kind=kind).start()
            c.half(4500)
            assert not c.numbers and not c.saved and c.get("held") == n, (c.get("held"), c.text(), c.log)
            assert c.screen.startswith(f"READY: {n} PHOTOS - "), c.screen
            c.full(1000).let_go(300)
            c.clean()
            before, after = c.at_press()
            assert c.saved == before[-n:] + after and len(after) >= 9, (len(before), len(after), len(c.saved))
            assert len(c.bursts) == 1 and c.group_ends == [c.bursts[0].id]
            assert c.text() == f"SAVED {n} FROM BEFORE - {len(after)} AFTER", (c.text(), len(after))


def test_nothing_is_saved_without_the_full_press():
    for kind in range(4):
        c = Cam(kind=kind).start()
        c.half(3000).let_go(100)
        c.clean()
        assert len(c.photos) > 20 and not c.numbers and not c.group_ends and c.text() == "NOTHING SAVED"
        c.half(200).full(500).let_go(100)                                           # and after that everything works
        c.clean()
        assert len(c.saved) >= 5


def test_pressed_before_the_list_is_full():
    c = Cam(cfg=(3, 0, 1, 0)).start()
    c.half(700).full(400).let_go()
    c.clean()
    before, after = c.at_press()
    assert c.saved == before + after == c.ids() and 3 < len(before) < 10


def test_pressed_straight_through():
    """An ordinary burst stays an ordinary burst."""
    for gap in (0, 5, 20, 60, 61, 62, 64, 66, 70, 75, 80, 100, 120, 150, 200):
        c = Cam().start()
        c.half(gap).full(900).let_go()
        c.clean()
        assert c.saved == [p.id for b in c.bursts for p in b.photos] and len(c.saved) >= 8, (gap, len(c.saved), c.log)


def test_photos_after_the_press():
    for opt, n in ((1, 1), (2, 5), (3, 10)):
        c = Cam(cfg=(1, opt, 1, 0)).start()
        c.half(2500).full(2500).let_go()
        c.clean()
        before, after = c.at_press()
        assert c.saved == before[-10:] + after[:n], (n, len(after), len(c.saved))


def test_time_limit():
    c = Cam(cfg=(1, 0, 0, 0)).start()
    c.half(10800)
    assert c.text() == "TIME IS UP: PRESS HALF-WAY AGAIN" and not c.burst, c.text()
    c.clean()
    n = len(c.photos)
    c.go(3000)
    assert len(c.photos) == n and not c.saved
    c.let_go(300).half(2000).full(300).let_go()
    c.clean()
    assert len(c.saved) > 10


def test_little_memory():
    """The camera stops when its memory is full: then the oldest photo goes, and it still ends with the newest ones."""
    for room in (4, 6, 9, 14):
        c = Cam(cfg=(4, 0, 1, 0), room=room).start()
        c.half(9000)
        n = len(c.photos)
        assert n > 25, (room, n, c.text(), c.log)
        c.full(500).let_go()
        c.clean()
        before, after = c.at_press()
        k = len(c.saved) - len(after)
        assert c.saved == before[-k:] + after and k >= room - 3, (room, k)


def test_slow_exposures():
    """1 s exposures: the pause between two photos is no sign of a full memory."""
    c = Cam(cfg=(0, 0, 2, 0), every=1000).start()
    c.half(9000)
    assert c.get("limit") == 5 and c.get("held") == 5
    c.full(200).let_go()
    c.clean()
    before, after = c.at_press()
    assert c.saved == before[-5:] + after


def test_again_without_letting_go():
    """Full, back to half, full again: the photos before the second press are there as well."""
    c = Cam(cfg=(0, 0, 1, 0)).start()
    c.half(1500).full(400).to_half(3000)
    first = len(c.saved)
    assert first and c.get("phase") == HOLD
    c.full(400).let_go()
    c.clean()
    before, after = c.at_press()
    assert c.saved[first:] == before[-5:] + after and len(c.bursts) == 2


def test_an_ordinary_burst_first():
    """Pressed all the way at once, then back to half: from there on photos are kept."""
    c = Cam(cfg=(0, 0, 1, 0)).start()
    c.half(10).full(600).to_half(100)
    first = c.ids()
    c.go(2500)
    assert c.saved == first and c.get("phase") == HOLD and c.get("held") == 5
    c.full(300).let_go()
    c.clean()
    before, after = c.at_press()
    assert c.saved == first + before[-5:] + after


def test_pressed_again_at_once():
    """Let go and pressed again before the camera has finished: nothing that was wanted gets lost."""
    for gap in (1, 5, 10, 20, 40, 60, 100, 150, 250, 400):
        for after in (0, 2):
            c = Cam(cfg=(1, after, 1, 0)).start()
            c.half(2000).let_go(gap)
            c.half(30).full(450).let_go()
            c.clean()
            _, late = c.at_press()
            want = late if not after else late[:5]
            assert set(want) <= set(c.saved), (gap, after, want, c.saved)
            c = Cam(cfg=(1, after, 1, 0)).start()
            c.half(2000).full(300).let_go(gap)
            c.half(30).full(450).let_go()
            c.clean()
            t = [t for t, e in c.events if e == S2][1]
            late = [p.id for b in c.bursts for p in b.photos if p.seen_at >= t]
            assert set(late if not after else late[:5]) <= set(c.saved), (gap, after, late, c.saved)


def test_the_core_begins_a_new_burst():
    """Should the core end the burst at the full press and begin another one: everything is saved all the same."""
    for end_first in (False, True):
        c = Cam(joins=False, end_first=end_first).start()
        c.half(2500).full(900).let_go()
        c.clean()
        before, after = c.at_press()
        assert len(c.bursts) == 2 and c.saved == before[-10:] + after, (len(c.bursts), len(before), len(after), len(c.saved))


def test_a_burst_that_ends_by_itself():
    c = Cam(cfg=(1, 0, 1, 0), max_burst=15).start()
    c.half(4000)
    assert len(c.bursts) > 1 and not c.saved, c.log
    c.full(300).let_go()
    c.clean()
    before, after = c.at_press()
    assert set(after) <= set(c.saved) and len(c.saved) > len(after)


def test_the_camera_refuses():
    c = Cam(refuse=2).start()
    c.half(3000).full(300).let_go()
    c.clean()
    assert len(c.saved) > 10
    c = Cam(refuse=99).start()
    c.half(6000)
    assert c.text() == "PRE-CAPTURE DID NOT START" and len([1 for _, m in c.cmds if m == 0x750A]) == 5, (c.text(), c.cmds)
    c.let_go(6000)
    assert c.screen == ""


def test_what_has_to_be_set():
    for k, text in ((dict(drive=0), "PRE-CAPTURE: DRIVE MODE TO CONT. SHOOTING"), (dict(silent=1), "PRE-CAPTURE: TURN SILENT SHOOTING ON"),
                    (dict(mode=9), "PRE-CAPTURE NEEDS THE DIAL ON P/A/S/M"), (dict(mode=4, num=0xFFFF), "PRE-CAPTURE DOES NOT WORK WITH BULB"),
                    (dict(movie=True), "")):
        c = Cam(**k).start()
        c.half(1500)
        assert c.screen == text and not c.photos and not c.cmds, (k, c.screen)
        c.full(500).let_go(5000)
        c.clean()
        assert c.saved == c.ids() and c.screen == ""
    c = Cam(cfg=(1, 0, 1, 1), silent=1).start()
    c.half(1500)
    assert c.photos and c.get("phase") == HOLD
    c = Cam(dead=("ui",))
    c.job(c.ui, "pc_life", (1,))
    c.hooks(True)
    c.go(300)
    c.half(2000)
    assert c.text() == "PRE-CAPTURE: NO ANSWER, PRESS AGAIN" and not c.photos


def test_another_mod_is_on_or_busy():
    def places(c):                                                         # Shot Lab's place, Multi Shot's place, who is taking pictures
        u32 = lambda a: struct.unpack("<I", c.u.mem_read(a, 4))[0]
        hub = u32(GE + 0x22C) & ~0xFFF
        lab = u32(hub + 8 + 4 * 7) & ~0xFFF
        assert u32(lab) == 0x3142414C
        return hub + 8 + 4 * 4, lab + 8 + 4 * 2, lab + 0x800
    for k, v, text in ((0, 0x11111111, "PRE-CAPTURE: SWITCH SHOT LAB OFF FIRST"), (1, 0x11111111, "PRE-CAPTURE: SWITCH MULTI SHOT OFF FIRST"),
                       (2, 1, "NOT NOW: SHOT LAB IS RUNNING"), (2, 2, "NOT NOW: FOCUS LAB IS RUNNING"), (2, 3, "NOT NOW: MULTI SHOT IS RUNNING"),
                       (2, 9, "NOT NOW: ANOTHER MOD IS RUNNING")):
        c = Cam().start()
        at = places(c)
        owner = lambda: struct.unpack("<I", c.u.mem_read(at[2], 4))[0]
        put = lambda x: c.u.mem_write(at[k], struct.pack("<I", x))
        put(v)
        c.half(1500)
        assert c.text() == text and not c.photos and not c.cmds and owner() == (v if k == 2 else 0), (k, v, c.text())
        put(0)                                                             # it is off, or done: the next half press works
        c.let_go(5000)
        c.half(1500)
        assert c.photos and owner() == 4, (k, v, owner())
        c.let_go(8000)
        assert owner() == 0, (k, v, owner())
        c.clean()


def test_the_recorder_does_not_take_a_photo():
    """Sony's own way when "finished" cannot be sent: the photo is over. Its memory must not stay in use."""
    for code in (0x7001, 5):
        for bad in ("finished", "exposed", "developed"):
            c = Cam(fail=lambda what, n: code if what == bad and n < 40 else 0).start()
            c.half(2500)
            held = c.get("held")
            c.full(20)
            c.go(200)
            assert held == 10 and c.get("held") == 0
            if bad == "finished":
                assert not [r for r in c.records()]


def test_switched_off_at_any_moment():
    for moment in list(range(0, 400, 37)) + [1500, 2230, 2300, 2350, 2400, 2700, 3000]:
        c = Cam().start()
        c.half(2200) if moment > 2000 else c.half()
        if moment > 2000:
            c.full(moment - 2200)
        else:
            c.go(moment)
        assert c.off() < 3000
        c.go(300)
        c.let_go(100)
        c.clean()
        if moment > 2000:
            _, after = c.at_press()
            assert set(after) <= set(c.saved), (moment, len(after), len(c.saved))
        n = len(c.saved)
        c.half(100).full(500).let_go()                                              # Sony's handler without the hooks again
        c.clean()
        assert len(c.saved) >= n + 4


def test_photos_come_after_the_switch():
    """OFF with photos still being developed: the thread waits for them, so that nothing reaches the recorder without a number."""
    c = Cam(dev=1400, pace=50).start()
    c.half(1500)
    c.off()
    c.let_go()
    c.clean()
    assert not c.numbers


def test_numbers_that_come_again():
    """The camera counts photos anew: an old record must not swallow a new photo."""
    c = Cam().start()
    a = c.st + F["ph"]
    c.u.mem_write(a, struct.pack("<IIBB", 5001, 0, 2, 0))
    c.half(20).full(500).let_go()
    c.clean()
    assert c.saved == c.ids() and 5001 in c.saved


def test_menu_and_power():
    c = Cam().start()
    c.half(2000)
    c.event(POWER_OFF)
    c.go(100)
    assert c.get("phase") != HOLD
    c.finger[S1] = 0
    c.clean()
    assert not c.saved
    c.event(POWER_ON)
    c.half(1500).full(300).let_go()
    c.clean()
    assert len(c.saved) > 5
    c.event(MENU)
    c.go(100)
    c.go(600)
    assert c.screen == ""


def test_stays_awake():
    c = Cam(cfg=(1, 0, 1, 0)).start()
    c.half(16000)
    assert len(c.awake) in (3, 4)
    c.let_go(100)
    n = len(c.awake)
    c.go(10000)
    assert len(c.awake) == n


def test_refuses_unknown_firmware():
    c = Cam(bad_bytes=True).start()
    assert c.worker.ctx is None and any(x.startswith("pc_refused") for x in c.log) and c.shows_err()
    assert not Cam().start().shows_err()
    c.half(500).full(500).let_go()
    c.clean()
    assert c.saved == c.ids()


def play(seed, grain):
    """A user who does anything at any time, a camera with any speed: what was wanted is saved, and nothing is left over."""
    rnd = random.Random(seed)
    cfg = (rnd.randrange(5), rnd.choice((0, 0, 0, 1, 2, 3)), rnd.choice((0, 1)), 0, (seed // 2) % 2, seed % 5)
    first, started = (50, 3) if seed % 2 else (rnd.choice((250, 250, 600)), 150)
    c = Cam(first=first, started=started, cfg=cfg, kind=rnd.randrange(4), room=rnd.choice((5, 8, 15, 25, 40)), every=rnd.choice((90, 100, 125, 330)), dev=rnd.choice((40, 130, 300)),
            write=rnd.choice((5, 60, 250)), answer=rnd.choice((1, 3, 30, 200)), af=rnd.choice((10, 60, 300)), joins=rnd.random() < .8,
            end_first=rnd.random() < .5, ui_lag=rnd.choice((1, 4, 25)), seed=seed, grain=grain, max_burst=rnd.choice((0, 0, 0, 17))).start()
    for _ in range(rnd.randrange(2, 7)):
        c.half(rnd.choice((3, 30, 90, 200, 700, 2000)) + rnd.randrange(60))
        for _ in range(rnd.randrange(3)):
            c.full(rnd.choice((10, 60, 200, 900)) + rnd.randrange(40))
            c.to_half(rnd.choice((5, 60, 200, 900)) + rnd.randrange(40))
        c.let_go(rnd.choice((5, 40, 150, 600, 2500)) + rnd.randrange(60))
    if rnd.random() < .3:
        c.half(rnd.randrange(900))
        c.off()
        c.let_go(50)
    c.clean(60000)
    c.go(6000)
    assert c.mapped <= {PAGES} and not c.u.mem_read(SCREEN, 1)[0] and not c.get("cue")
    # every photo that the camera reported while the button was pressed all the way (the mod knows it from the event)
    limit = (9999, 1, 5, 10)[cfg[1]]
    if limit:
        spans, on = [], None
        for t, e in c.events:
            if e == S2:
                on = t
            elif e == S2U and on is not None:
                spans.append((on, t))
                on = None
        ps = [p for p in c.photos.values() if p.seen_at]
        lost = []
        for a, b in spans:
            n = limit - sum(p.seen_at <= a <= p.done_at for p in ps)                # a photo in the very moment of the press counts
            lost += [i for i in [p.id for p in ps if a < p.seen_at < b][:n] if i not in c.saved]
        assert not lost, f"wanted, but not saved: {lost}"
    # Sony's core goes on with the mod's burst at the full press (joins; seen in the virtual camera). With another core, that begins a new one, this cannot hold.
    # "Photos after press" 1, 5, 10: a burst that goes on by hand after them is not wanted.
    # Not looked at: a press within 45 ms after a burst ended by itself (max_burst). This simulated core then reports "started" before the "live view is back"
    # of the old burst, and the mod takes the new burst for its own. Sony's core reported them in the right order in every run of the virtual camera.
    lost = [b.photos[0].id for b in c.bursts if b.by == "finger" and b.photos and b.photos[0].id not in c.saved and c.joins and not cfg[1] and not (b.close and c.max_burst)]
    assert not lost, f"first photo of your own burst, but not saved: {lost}"
    return c


REAL = dict(first=250, started=150, every=180, af=50)                                # measured in the virtual camera


def test_a_quick_tap_is_saved():
    """All the way down for a moment, the finger rests on half, then lets go: the first photo is reported long after the tap."""
    for s2, held, rest in ((10, 40, 60), (10, 100, 40), (10, 130, 500), (60, 70, 100), (60, 130, 2000), (150, 40, 200), (400, 100, 500)):
        c = Cam(**REAL).start()
        c.half(s2).full(held).to_half(rest)
        c.let_go(3000)
        c.clean()
        assert c.ids(0)[:1] and c.ids(0)[0] in c.saved, (s2, held, rest, c.ids(0), c.saved)


def test_a_long_exposure_is_saved():
    """An ordinary photo with a slow shutter speed, and the next half press comes while it is still being exposed."""
    for first, gap, rest in ((300, 50, 300), (600, 300, 1500), (1000, 150, 3000), (2000, 700, 300), (4000, 1500, 1500)):
        c = Cam(first=first, started=150, every=first, af=50).start()
        c.half(20).full(120).let_go(gap)
        c.half(rest).let_go(3000 + 2 * first)
        c.clean(90000)
        assert c.bursts[0].by == "finger" and c.ids(0)[0] in c.saved, (first, gap, rest, c.ids(0), c.saved)


def test_start_is_refused_at_once():
    c = Cam(no_start=True, **REAL).start()
    c.half(4500)
    assert "PRE-CAPTURE DID NOT START" in c.text(), c.text()
    c.let_go(3000)
    c.clean()
    assert not c.photos and c.get("phase") == 0


def test_a_late_start_saves_nothing():
    """The first photo can take long (dark scene, the autofocus searches): the finger has let go before anything has come."""
    for lag in (900, 1500, 3000):
        for half in (150, 400, 1200):
            c = Cam(first=lag + 100, started=lag, every=180, af=50).start()
            c.half(half).let_go(6000)
            c.clean()
            assert not c.saved, (lag, half, c.saved)
    c = Cam(first=1600, started=1500, every=180, af=50).start()                     # but your own photo right after it is saved
    c.half(300).let_go(100)
    c.half(20).full(3000).let_go(4000)
    c.clean()
    assert c.saved, c.text()


def test_two_half_presses_on_a_slow_start():
    """The first photo takes long to come, and you press half-way again while it is still on its way: nobody has asked for it."""
    for lag, half, gap, again in ((900, 100, 200, 700), (1500, 400, 600, 150), (1500, 100, 1000, 2500), (2500, 400, 1400, 700), (2500, 100, 2000, 150), (1500, 100, 1400, 150)):
        c = Cam(first=lag + 100, started=lag, every=180, af=50).start()
        c.half(half).let_go(gap)
        c.half(again).let_go(8000)
        c.clean()
        assert not c.saved, (lag, half, gap, again, c.saved, c.text())


def test_not_saved_counts_photos():
    c = Cam(fail=lambda kind, n: 5, **REAL).start()                                 # the recorder takes nothing: the card is full
    c.half(2500).full(1000).let_go(6000)                                            # 10 from before are the mod's; those after it are sent by Sony's own code
    assert not c.saved and c.get("held") == 0 and "NOT SAVED: 10 - CHECK THE CARD" in c.seen, c.seen[-4:]


def test_shot_timing():
    assert b"Shot timing" in MODF["tail"]
    frame = {(3,3,634,3), (3,474,634,3), (3,6,3,468), (634,6,3,468)}
    corners = {(6,6,12,12), (622,6,12,12), (6,462,12,12), (622,462,12,12)}
    for style in (0, 1, 2, 3, 4, 5, 255):
        c = Cam(cfg=KEEP + (style,), every=125).start()
        c.half(1000).full(650)
        n = c.get("got")
        c.let_go(800).clean()
        assert not c.get("cue") and not c.get("run") and c.saved
        if 1 <= style <= 4:
            assert {r for t,last,r,ink in c.marks} == (frame if style in (1,3) else corners)
            assert {ink for t,last,r,ink in c.marks} == {bytes([255 if style <= 2 else 0]*3 + [255])}
            assert all(last and 0 <= t-last < 80 for t,last,r,ink in c.marks)
            assert len({last for t,last,r,ink in c.marks}) >= n-1 and n >= 10
        else:
            assert not c.marks


def test_timing_quiet_between_shots():
    c = Cam(cfg=KEEP + (1,), every=600).start()
    c.half(400)
    assert c.marks and not c.get("cue") and c.get("got") == 1
    c.let_go(800).clean()
    c.marks.clear()
    c.half(1).full(500).let_go(500).clean()
    assert not c.marks
    c = Cam(cfg=KEEP + (2,), no_start=True).start()
    c.half(4000).let_go(1400).clean()
    assert not c.marks


def test_what_is_preset():
    """What somebody gets who changes nothing: the picture stays, and a white frame flashes."""
    assert {k: o[d] for k, (o, d) in PRESETS.items()} == {"Photos before press": "10", "Photos after press": "While I hold", "Longest wait": "30 s",
                                                          "Shutter": "Silent only", "Screen": "Keep picture", "Shot timing": "White frame"}
    c = Cam().start()
    c.half(1500)
    assert c.cfg == (1, 0, 1, 0, 1, 1) and c.start_flags == [16] and c.marks and c.get("held") == 10
    c.full(300).let_go(800).clean()
    assert len(c.saved) > 10 and c.screen_writes == [16, 0]


def test_screen_setting():
    assert b"Keep picture" in MODF["tail"]
    for idx in (0, 1, 2, 255):
        c = Cam(cfg=KEEP[:4] + (idx,)).start()
        c.half(1500).full(350).let_go(800).clean()
        assert len(c.saved) >= 10 and c.start_flags == [16 if idx == 1 else 0]
        assert c.screen_writes == ([16, 0] if idx == 1 else [])
        assert c.mapped == {PAGES}
        c.off()
        assert not c.mapped


def test_screen_release_and_rearm():
    c = Cam(cfg=KEEP).start()
    c.half(800).let_go(700).clean()
    assert not c.saved and c.screen_writes == [16, 0]
    c.half(1600).full(500).to_half(1300).let_go(1000).clean()
    assert c.saved and c.screen_writes == [16, 0] * 3
    assert c.start_flags == [16] * 3 and c.mapped == {PAGES}


def test_screen_early_exit():
    for opts in (dict(refuse=99), dict(no_start=True), dict(af=None), dict(card=0), dict(drive=0)):
        c = Cam(cfg=KEEP, **opts).start()
        c.half(100 if c.af is None else 5500).let_go(1200).clean()
        assert not c.saved and c.mapped == {PAGES}
        retry = c.refuse or c.no_start
        assert c.start_flags == ([16] * 5 if retry else [])
        assert c.screen_writes == ([16, 0] if retry else [])


def test_screen_power_and_off():
    for how in ("power", "off", "dial", "timeout"):
        c = Cam(cfg=(1, 0, 0, 0, 1)).start()
        c.half(700)
        assert c.screen_writes == [16]
        if how == "off":
            c.off()
        elif how == "timeout":
            c.go(10500)
        else:
            c.event(POWER_OFF if how == "power" else DIAL)
        c.go(600)
        assert c.screen_writes == [16, 0] and c.mapped <= {PAGES}
        c.let_go(500).clean()


def test_screen_fallback():
    for a, val in ((PAGES + 0x1906, 0), (PAGES + 0x197A, 0), (PAGES + 0x22AC, 0),
                   (PAGES + 0x3CAC, 1), (SCREEN, 16), (SCREEN, 32), (SCREEN, 255)):
        c = Cam(cfg=KEEP).start()
        c.u.mem_write(a, bytes([val]))
        c.half(900).full(350).let_go(800).clean()
        assert c.saved and not c.screen_writes and c.mapped == {PAGES}
        assert c.u.mem_read(a, 1)[0] == val and any("pc_screen_skip" in x for x in c.log)
    for page in (0x3911, 0x4758, 0x433C):
        c = Cam(cfg=KEEP).start()
        c.bad_map = page
        c.half(1000).full(300).let_go(700).clean()
        assert c.saved and not c.screen_writes and c.mapped == {PAGES}


def test_screen_preserves_other_bits():
    for value in (0x20, 0x30):
        c = Cam(cfg=KEEP).start()
        c.half(800)
        c.u.mem_write(SCREEN, bytes([value]))
        c.let_go(800).clean()
        assert c.u.mem_read(SCREEN, 1)[0] == 0x20 and c.mapped == {PAGES}


def test_no_card():
    """Sony's recorder takes the photos without a card too, and they are gone: say so before anything starts."""
    c = Cam(card=0).start()
    c.half(1500).full(300).let_go(1500)
    assert c.text() == "PRE-CAPTURE: NO CARD" and not c.cmds and not any("SAVED" in x for x in c.seen), (c.text(), c.seen[-3:])
    c.card = 1
    c.half(2500).full(300).let_go(4000)
    c.clean()
    assert c.saved, c.text()


def test_interval_shooting_and_flash():
    c = Cam(store={0x9A90: 0x533}).start()
    c.half(600)
    assert c.text() == "PRE-CAPTURE: INTERVAL SHOOTING IS ON" and not c.cmds, c.text()
    for store, silent, box in (({0x9571: 0xAC, 0x956C: 0xA7}, 1, "PRE-CAPTURE: SWITCH THE FLASH OFF"), ({0x9571: 0xAC, 0x956C: 0xA7}, 2, None), ({0x956C: 0xA7}, 1, None)):
        c = Cam(cfg=(1, 0, 1, 1), store=store, silent=silent).start()               # "Shutter: Any"
        c.half(600)
        assert (c.text() == box and not c.cmds) if box else c.cmds, (store, silent, c.text())


def test_works_with_the_measured_times():
    c = Cam(cfg=(0, 0, 1, 0), **REAL).start()
    c.half(2500)
    before = c.get("held")
    c.full(700).let_go(3000)
    c.clean()
    assert before == 5 and len(c.saved) >= 8 and sorted(c.numbers) == sorted(c.saved), (before, c.saved, c.numbers)
    c = Cam(cfg=(0, 0, 1, 0), **REAL).start()                                       # and nothing without the full press
    c.half(2500).let_go(3000)
    c.clean()
    assert not c.saved


def test_random_users_1():
    for s in range(0, 14):
        try:
            play(s, 0)
        except AssertionError as e:
            raise AssertionError(f"seed {s}: {e}") from e


def test_random_users_2():
    for s in range(14, 28):
        try:
            play(s, 0)
        except AssertionError as e:
            raise AssertionError(f"seed {s}: {e}") from e


def test_random_users_interrupted_1():
    for s in range(100, 106):
        try:
            play(s, 400)
        except AssertionError as e:
            raise AssertionError(f"seed {s}: {e}") from e


def test_random_users_interrupted_2():
    for s in range(106, 112):
        try:
            play(s, 60)
        except AssertionError as e:
            raise AssertionError(f"seed {s}: {e}") from e


if __name__ == "__main__":
    tests = [(n, f) for n, f in list(globals().items()) if n.startswith("test_")]
    if len(sys.argv) > 1:
        tests = [t for t in tests if t[0] in sys.argv[1:]] or [t for t in tests if any(a in t[0] for a in sys.argv[1:])]
    failed = 0
    for n, f in tests:
        try:
            f()
            print("ok  ", n, flush=True)
        except (AssertionError, UcError, StopIteration, KeyError, IndexError, AttributeError) as e:
            failed += 1
            import traceback
            tb = traceback.extract_tb(e.__traceback__)
            print("FAIL", n, repr(e)[:500], "at", " < ".join(f"{t.name}:{t.lineno}" for t in reversed(tb[-5:])), flush=True)
    print(f"{len(tests) - failed} of {len(tests)} passed")
    sys.exit(bool(failed))
