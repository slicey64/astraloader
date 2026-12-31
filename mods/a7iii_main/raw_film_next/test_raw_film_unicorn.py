#!/usr/bin/env python3
"""Runs the finished RawFilm.mod (ARM code, as packed) against a simulated camera.

Real: the mod, its addresses as the loader relocates them, the first bytes of Sony's functions, the code pages of av-cam it compares, the
overlay hub, Sony's memory lists (written by RAW Test on the owner's camera). Simulated: the core's twelve frame
objects (taken last in first out, prepared one frame before the RAW set-up, given back two frames after it), the RAW hardware, Sony's memory
manager, the red button, both cards with Sony's one lock for each, the clip that is written to one of them, the loader's OFF and ON, the clock. Checked all the time: only the named bytes of the named pages are written, a request is only
written into a frame that is prepared and not yet set up, no slot is written by the hardware while a card reads it, the memory goes back only when nothing uses it.
Parts: python test_raw_film_unicorn.py [normal|clip|stalls|length|modes|cards|room|memory|core|stop|dial|refuse|random]
"""
import ctypes, os, pathlib, random, re, struct, sys, unittest

from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_MEM_INVALID, UC_HOOK_MEM_WRITE, UC_MODE_THUMB, UC_PROT_ALL, UC_PROT_READ, UC_PROT_WRITE, Uc
from unicorn import arm_const as A

HERE = pathlib.Path(__file__).resolve().parent
MOD, LIB = pathlib.Path(os.environ.get("MOD_PATH", HERE / "build/RawFilm.mod")), pathlib.Path(os.environ["FW_LIB"])
OBJ, VU, FS = 0x09000000, 0x18000000, 0x17000000
REF = {"libObj.so": 0x062C0000, "viewUnified2.so": 0x1436C000, "libInfraFsys.so": 0x04C50000}
LIVE = {"libObj.so": OBJ, "viewUnified2.so": VU, "libInfraFsys.so": FS}
CODE, HEAP, STACKS, HALT, MAPS = 0x50000000, 0x51000000, 0x52000000, 0x5F000000, 0x60000000
R = [getattr(A, f"UC_ARM_REG_R{i}") for i in range(13)]
SP, LR, PC = A.UC_ARM_REG_SP, A.UC_ARM_REG_LR, A.UC_ARM_REG_PC
OBJ_BYTES, VU_BYTES, FS_BYTES = (LIB / "libObj.so").read_bytes(), (LIB / "viewUnified2.so").read_bytes(), (LIB.parent / "lib2/libInfraFsys.so").read_bytes()
CORE = (LIB.parent / "av-cam.bin").read_bytes()
CORE_PA = 0x035C6000
OVER, OVER_SLOT = HEAP + 0x3000, 0x8E8C88                                    # Sony's word for what lies over the live picture, and the place in viewUnified2.so that points to it
GE, CANVAS, REC, PAINT_N, EV_MGR = HEAP + 0x100, HEAP + 0x800, HEAP + 0x2000, 0x12F3430, 0x075E88B8 - 0x062C0000
FN = dict(new=0x100A54, ev=0x8629DC, push=0x863F88, thread=0x10430C, detach=0x101D7C, ge=0x5E1078, canvas=0x60DFB0, scissor=0x611FB4, begin=0x6120E8,
          end=0x61211E, rect=0x812344, open=0x1058FC, write=0x10325C, close=0x103F58, letter=0x101DF8, alloc=0x106244, extent=0x105068, free=0x100AC8, mkdir=0x104C88,
          area=0x1057AC, clear=0x100248, space=0x100F8C)
FN_FS = dict(trylock=0x24E40, unlock=0x24DFC, lock_id=0x16A70)
CHECKED = ([("libObj", OBJ + 0x5E1426), ("libObj", OBJ + 0x60DCA8 + 0x7000), ("libObj", OBJ + 0x60DCC0 + 0x7000), ("viewUnified2", VU + 0x2EDDB2)] +
           [("libObj " + k, OBJ + FN[k]) for k in ("open", "write", "close", "letter", "alloc", "extent", "free", "mkdir", "area", "clear", "space")] + [("libInfraFsys " + k, FS + a) for k, a in FN_FS.items()])
REQ, LOCK, WHICH = 0x040E4EF8, 0x043AB4AC, 0x0468D490
PAGES = {0x043AB: "lock", 0x0468D: "which", 0x04339: "path", 0x040E1: "mode", 0x03934: "code", 0x0393C: "code 2", 0x03ADF: "code 3"}
POOL_PAGE, POOL, OBJ_LEN, IN_USE = 0x04349, 0x043496BC, 0xEB8, 0x646BDC10
WRITABLE = {0x043AB, POOL_PAGE}
WRITES = [(LOCK + 0x28 * i + o, 1) for i in (0, 1) for o in (0, 8, 9, 0xA)]
FIELDS = {(0xE29, 1), (0xE2A, 2), (0xE2C, 4), (0xE30, 4), (0xE34, 1)}
QUARTERS = {0: 8, 1: 2, 2: 4, 3: 3, 4: 2}
LAB = HERE.parents[2]
LISTS = {m: (LAB / f"t/raw4k/real/lists/units_real_{m}.txt").read_bytes() for m in ("05", "1f", "4d")}       # Sony's own lists from the owner's camera (movie standby, 28 Dec 2026)
LISTS["empty"] = (LAB / "t/raw4k/vc/units_4k.txt").read_bytes()                                             # virtual camera, 4K standby: the area is not divided for movies
UNITS = {0x36E: (0xC800000, [0x99C00000]), 0x5056E: (0x3000000, [0x84000000])}
SIZES = {0x05: (2016, 1136), 0x4D: (4352, 2176), 0x4C: (4352, 2176), 0x13: (5472, 2828), 0x1F: (6208, 3392)}
NOTE = {0x05: (2016, 1136, 2000, 1124), 0x4D: (1928, 2176, 1916, 2160), 0x4C: (1928, 2176, 1916, 2160), 0x13: (2512, 2828, 2506, 2820), 0x1F: (3008, 3392, 2996, 3376)}      # what Sony writes into every frame: t/raw4k/size_check.py


def parse_mod(raw):
    magic, ver, flags, name, csz, _, bss, on, off, nh = struct.unpack_from("<III32sIIIIII", raw)
    assert magic == 0x444F4D53 and ver == 2 and nh == 0, "the mod must not have hooks"
    pos = 68
    code = bytearray(raw[pos:pos + csz]); pos += csz
    m, nlib, nrel = struct.unpack_from("<IHH", raw, pos); pos += 8
    assert m == 0x31434C52
    libs = []
    for _ in range(nlib):
        lo, = struct.unpack_from("<I", raw, pos)
        n = raw[pos + 8:pos + 32].split(b"\0")[0].decode(); pos += 32
        assert lo == REF[n], (n, hex(lo)); libs.append(LIVE[n] - lo)
    assert nlib == 3
    for _ in range(nrel):
        e, = struct.unpack_from("<I", raw, pos); pos += 4
        o = e & 0xFFFFFF
        struct.pack_into("<I", code, o, (struct.unpack_from("<I", code, o)[0] + libs[e >> 24]) & 0xFFFFFFFF)
    return dict(name=name.split(b"\0")[0].decode(), code=bytes(code), bss=bss, on=on, off=off, tail=raw[pos:])


def fields():
    src = (HERE / "raw_film.c").read_text()
    body = re.search(r"struct rf_state \{(.*?)\n\};", src, re.S).group(1)
    out, off = {}, 0
    for typ, names in re.findall(r"^\s*(uint8_t|uint32_t|char)\s+([^;]+);", body, re.M):
        for n in names.split(","):
            name, *dims = re.split(r"[\[\]]+", n.strip().rstrip("]"))
            size = {"uint8_t": 1, "char": 1, "uint32_t": 4}[typ]
            off = (off + size - 1) // size * size
            out[name] = off
            for d in dims: size *= {"P_N": 7, "X": 1}.get(d) or int(d)
            off += size
    return out


F, M = fields(), parse_mod(MOD.read_bytes())
assert M["name"] == "RAW Film" and M["bss"] == 512 and b"SMNU" in M["tail"]
ERR = dict(zip("FINE CARD NAME OPEN WRITE CLOSE MEM BUSY MODE NOT_DONE SIZE FULL THREAD ROOM DIAL".split(), range(15)))
SLOT = {"A": 2, "E": 1}


class Card:
    """One card: Sony's one plain lock (whoever is running gets it), its speed, the room on it, and the thread that writes Sony's clip."""
    def __init__(self, cam, slot, rate, room):
        self.cam, self.slot, self.rate, self.room, self.held, self.want, self.waits, self.left, self.freed, self.most_left = cam, slot, rate, room, None, None, [], 0, 0, 0; self.ops = []
    def take(self, who):
        """The clip's thread was woken by the last unlock, on another processor: it needs 0.1 ms to be there. Whoever asks earlier is first."""
        if self.want is not None and self.cam.looks - self.freed >= 5: self.clip()
        if self.held: return False
        self.held = who; return True
    def drop(self): self.held = None; self.freed = self.cam.looks
    def clip(self):
        c = self.cam
        if self.want is None or self.held: return
        if self.left <= 0 and self.ops:                              # Sony closes the clip: many small calls, one after the other
            self.want, self.held = None, "clip"; ms, think = self.ops.pop(0)
            def small():
                self.drop(); c.at(think, lambda: setattr(self, "want", c.now) if self.ops else c.closed())
            return c.at(ms, small)
        self.waits.append(c.now - self.want); self.want = None; self.held = "clip"; ms = max(1, round(c.clip_bytes / self.rate / 1e3 + c.call_ms[self.slot - 1])); self.room -= c.clip_bytes / 2 ** 20
        def done():
            self.drop(); self.left -= 1
            if self.left > 0 or self.ops: self.want = c.now
        c.at(ms, done)
    def tick(self):
        c = self.cam
        if c.rec_flag and not c.closing and c.clip_on in (self.slot, 3) and c.now % c.clip_every == 0:
            self.left += c.clip_calls; self.most_left = max(self.most_left, self.left)
            if self.want is None and self.held != "clip": self.want = c.now
        self.clip()


class Cam:
    """cfg: start (0 red button, 1 test), picture (0 whole, 1 2:1, 2 2.4:1), format (0 normal, 1 half size plain, 2 half size), cards (0 both), frames (1 every 2nd), length
    core: ok | hangs (a RAW never ends) | refuses (every 7th set-up fails) | refuses first | gives back (a refused frame ends at once) | slow prepare (up to 3 ms after the object was taken)
    tall: so many lines more than the mod's table says (Open Gate); can be changed at any time"""
    def __init__(self, cfg=(0, 2, 0, 0, 0, 1), fps=23.976, path=8, mode=0x4D, cards=(1, 2), files=(), mem="ok", core="ok", which=0, busy=None, bad=None, bad_core=None,
                 fail=None, rate=(148, 68), threads=True, hub=True, pages=True, buffer=True, listing=True, phase=0.0, held=None, speed=60000, lst=None, taken=(), folders=(), count0=0x43AD, count_step=2, held_often=0.1, stall=None, hz=10,
                 room=(30000, 30000), clip_on=1, clip_bytes=2_000_000, clip_every=480, areas=0, call_ms=(0, 0), pauses=None, late_mark=None):
        size = SIZES.get(mode, (1952, 1096))
        u = self.u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        for base, size_ in ((CODE, 0x100000), (HEAP, 0x400000), (STACKS, 0x100000), (HALT, 0x1000)): u.mem_map(base, size_)
        for base, b in ((OBJ, OBJ_BYTES), (VU, VU_BYTES), (FS, FS_BYTES)):
            u.mem_map(base, (len(b) + 0x200000) & ~0xFFFFF); u.mem_write(base, b)
        self.base = CODE + 0x100
        u.mem_write(self.base, M["code"])
        self.st = self.base + ((len(M["code"]) + 3) & ~3)
        self.now, self.speed, self.period, self.t0 = 1000, speed, 1000 / fps, 1000 - phase * 1000 / fps
        self.path, self.mode, self.size, self.core, self.mem, self.held = path, mode, size, core, mem, held
        self.buf = {p: (ctypes.c_uint8 * 0x1000)() for p in PAGES}           # av-cam's pages: shared with every map of them
        self.buf[POOL_PAGE] = (ctypes.c_uint8 * 0xC000)()
        for p in (0x03934, 0x0393C, 0x03ADF): ctypes.memmove(self.buf[p], CORE[(p << 12) - CORE_PA:(p << 12) - CORE_PA + 0x1000], 0x1000)
        if bad_core is not None: self.buf[bad_core >> 12][bad_core & 0xFFF] ^= 1
        self.w32(0x04339E28, path); self.w32(0x040E1498, mode); self.w8(WHICH, which)
        self.lock = LOCK + 0x28 * which
        self.pool = [POOL + i * OBJ_LEN for i in range(12)]; self.life, self.hw, self.mem_is, self.fno, self.asked, self.list, self.taken, self.folders = [], [], {}, 0, 0, lst, taken, {"A": set(), "E": set()}
        for n in folders: self.folders[n[0]].add(n)
        self.clip_on, self.clip_bytes, self.clip_every, self.clip_calls, self.looks = clip_on, clip_bytes, clip_every, max(1, round(12.5e3 * clip_every / clip_bytes)), 0          # the clip: 100 Mbit/s
        self.card = {s: Card(self, s, rate[s - 1], room[s - 1]) for s in (1, 2)}; self.areas, self.area_no, self.others = {}, 0, areas                                                    # others: areas that a photo has at the moment
        self.opens, self.lengths = [], []
        self.closing = self.close_ms = 0
        self.calls, self.late_mark, self.very_late, self.last_late, self.died, self.late_fields = [], late_mark or {}, 0, None, set(), 0
        self.call_ms, self.pauses = call_ms, pauses                                             # pauses: {slot: [(at ms, how long), ...]}, in the time of the film
        self.held_often, self.stall, self.marks, self.hold, self.hz, self.slept, self.clocks, self.prio = held_often, stall or {}, 0, 0, hz, False, 0, 1; self.log_saved, self.wiped, self.refused, self.count0, self.count_step = [], 0, 0, count0, count_step
        self.tall, self.notes, self.marks_it, self.streak, self.last_bad, self.depth = 0, [], True, 0, -99, 1                    # depth: frames from the preparation to the set-up
        for o in self.pool: [self.w32(o + a, 0x777) for a in (0x5E0, 0x5E4, 0x600, 0x604)]             # the size of the last use, whatever that was
        if busy: self.w8(busy[0], busy[1])
        self.before = {p: bytes(self.buf[p]) for p in PAGES}
        self.maps, self.next_map, self.fds, self.nfd = {}, MAPS, {}, 10
        self.log, self.brk, self.th = [], HEAP + 0x10000, []
        self.cards, self.rate, self.fail, self.handles, self.made, self.removed = cards, rate, fail, {}, [], []
        self.files = {n: ("old", 1) for n in files}; self.on_card = {}       # on_card: what survives when the battery is taken out
        self.texts, self.draws, self.rects, self.scene, self.last_draw = [], 0, 0, 0, 0
        self.events, self.shot, self.frames, self.shots, self.inside = [], None, 0, [], ("old photo",)
        self.reserved, self.allocs, self.writing, self.peak = {}, 0, {}, 0
        self.ok_threads, self.ok_hub, self.ok_pages, self.ok_buffer, self.listing = threads, hub, pages, buffer, listing
        self.rec_flag = path == 9
        self.cur = None
        if bad is not None:
            a = CHECKED[bad][1]; b0, = u.mem_read(a + 1, 1); u.mem_write(a + 1, bytes([b0 ^ 1]))
        self.cfg = cfg; u.mem_write(REC, b"RAW Film\0"); u.mem_write(REC + 0x8C, bytes([2, 1, 0])); u.mem_write(REC + 0x94, struct.pack("<I", len(M["code"]))); u.mem_write(REC + 0x9C, struct.pack("<I", self.base))
        u.mem_write(OBJ + EV_MGR, struct.pack("<I", 0x1234)); u.mem_write(VU + OVER_SLOT, struct.pack("<I", OVER))
        self.fn = {OBJ + a: getattr(self, "f_" + k) for k, a in FN.items()}
        self.fn[VU + 0x2EDDB2] = lambda r: self.rec_flag
        self.fn |= {FS + a: getattr(self, "f_" + k) for k, a in FN_FS.items()}
        for a in self.fn: u.hook_add(UC_HOOK_CODE, self.code, begin=a, end=a)
        u.hook_add(UC_HOOK_INTR, self.svc)
        u.hook_add(UC_HOOK_MEM_INVALID, self.wrong)

    # ---- av-cam's variables
    def at_(self, a): return (self.buf[POOL_PAGE], a - (POOL_PAGE << 12)) if POOL_PAGE <= a >> 12 < POOL_PAGE + 12 else (self.buf[a >> 12], a & 0xFFF)
    def r8(self, a): b, o = self.at_(a); return b[o]
    def r16(self, a): return self.r8(a) | self.r8(a + 1) << 8
    def r32(self, a): return self.r16(a) | self.r16(a + 2) << 16
    def w8(self, a, v): b, o = self.at_(a); b[o] = v & 0xFF
    def w16(self, a, v): self.w8(a, v); self.w8(a + 1, v >> 8)
    def w32(self, a, v): self.w16(a, v); self.w16(a + 2, v >> 16)

    def free_now(self):
        """Share of the film's memory that holds no frame at the moment."""
        a = next((a for a, m in self.maps.items() if m[1] == 0x14000), None)
        if a is None: return 1
        s = [struct.unpack("<IIIIHBB", self.u.mem_read(a + 20 * i, 20)) for i in range(168)]; s = [x[5] for x in s if x[0]]; return s.count(0) / len(s) if s else 1
    def closed(self): self.close_ms, self.closing, self.rec_flag = self.now - self.closing, 0, False; self.path == 9 and self.set_path(8)
    def button(self, clip_ends=0, ops=None):
        """The red button. After the stop Sony's path word stays 9 until the clip is finished on the card."""
        if self.closing: return
        if self.rec_flag and ops:                                    # as on the camera: "recording" until the clip is closed
            k = self.card[1 if self.clip_on == 3 else self.clip_on]; self.closing, k.ops = self.now, list(ops)
            if k.want is None and k.held != "clip": k.want = self.now
            return
        if not self.rec_flag: self.set_path(9)
        else: self.rec_flag = False; self.at(max(1, clip_ends), lambda: self.path == 9 and not self.rec_flag and self.set_path(8)); self.u.mem_write(OBJ + PAINT_N, b"\2")
    def set_path(self, p): self.path, self.rec_flag = p, p == 9; self.w32(0x04339E28, p)
    def set_mode(self, m, size=None): self.mode = m; self.size = size or self.size; self.w32(0x040E1498, m)

    # ---- the core. One frame: set up what was prepared a frame ago, give back what is two frames old, take and prepare the next
    def frame(self):
        self.frames += 1
        movie = self.path in (8, 9)
        for f in list(self.life):
            f["age"] += 1
            if f["age"] == self.depth and movie: self.setup(f)
            elif f["age"] == self.depth + 2:
                if f["raw"] and f["raw"]["on"]: f["age"] -= 1; continue                     # not before the hardware is done with it
                self.w32(f["o"], 0x646BDBF0); self.life.remove(f); self.pool.append(f["o"])
        if not self.pool or not movie: return                                               # the last frames run out
        o = self.pool.pop(); self.fno += 1
        f = dict(o=o, age=0, no=self.fno, raw=None, ready=False, asked=False); self.life.append(f)
        self.w32(o, IN_USE); self.w32(o + 0x16C, 0)
        def prepared():
            if f["asked"]: self.wiped += 1                                                       # the mark of its last use may still stand: that is not a request
            for a in range(0xE28, 0xE36): self.w8(o + a, 0)
            self.w8(o + 0xE70, 0); f["ready"] = True
        def count():
            self.w32(o + 0x1A0, (self.count0 + f["no"] * self.count_step) & 0xFFFFFF); self.w32(o + 0x1B0, self.mode); self.w16(o + 0xBC, 0xFFFF)
        if self.core == "slow prepare": self.at(self.frames % 4, prepared); self.at(self.frames // 4 % 3, count)      # in either order (the real one: count, then +0x16c, all within one call)
        else: count(); prepared()

    def setup(self, f):
        o, (w, h) = f["o"], self.size; h += self.tall
        if self.r8(o + 0xE29) == 1:
            pa, n, kind, no = self.r32(o + 0xE2C), self.r32(o + 0xE30), self.r8(o + 0xE34), self.r16(o + 0xE2A); need = w * h // 4 * QUARTERS[kind]; self.asked += 1
            assert any(a <= pa and pa + n <= a + k and no == x for a, k, x in self.reserved.values()), "the core gets memory that is not reserved"
            assert not pa & 0xFFF
            if need > n: self.refused += 1; self.wrong_size = getattr(self, "wrong_size", 0) + 1; self.ends_early(f); return                                                                                    # the video mode has changed: Sony's code refuses a slot that is too small (t/raw4k/exact.py)
            assert not any(a < pa + n and pa < a + k for wr in self.writing.values() for a, k in wr[2]), "the hardware writes into a slot that a card still reads"
            assert not any(x["on"] and x["pa"] < pa + n and pa < x["pa"] + x["n"] for x in self.hw), "two frames in one slot"
            if self.core in ("refuses", "gives back") and self.asked % 7 == 0 or self.core == "refuses first" and self.asked == 1: self.refused += 1; self.ends_early(f); return                                              # Sony's 0x2406: this frame has no RAW, its size note stays 0
            f["raw"] = r = dict(pa=pa, n=n, no=no, on=True, frame=f["no"], until=self.now + self.period * 0.9); self.hw.append(r); self.mem_is[pa] = None
            self.w16(self.lock + 0xC, no); self.w32(self.lock + 0x10, pa); self.w32(self.lock + 0x14, n)                                      # at the set-up, not at the end (0x6393c46a)
        self.w32(o + 0x16C, w); self.w32(o + 0x170, h)
        a, b, c, d = NOTE.get(self.mode, (1, 1, 1, 1)); self.notes.append((self.looks + 2, self.now + 1, o, (a, b + self.tall, c, d + self.tall)))              # Sony writes its size about 50 instructions after its sign (t/raw4k/size_order.py)
    def note(self):
        for x in [x for x in self.notes if self.looks >= x[0] or self.now >= x[1]]: self.notes.remove(x); [self.w32(x[2] + k, v) for k, v in zip((0x5E0, 0x5E4, 0x600, 0x604), x[3])]
    def ends_early(self, f):
        """Sony's own mark for a refusal (+0xe70), and its counter: 21 good frames in a row clear it, at the 12th refusal the camera stops itself. The frame may end at once, or with its neighbours."""
        if self.marks_it: self.w8(f["o"] + 0xE70, 1)
        self.streak = 1 if self.frames - self.last_bad > 21 else self.streak + 1; self.last_bad = self.frames; assert self.streak < 12, "Sony stops the camera: 12 refused requests"
        if self.core == "gives back": self.w32(f["o"], 0x646BDBF0); self.life.remove(f); self.pool.append(f["o"])

    def finish(self):
        for r in [r for r in self.hw if self.now >= r["until"]]:
            if self.core == "hangs" and r["frame"] % 40 == 0: continue
            self.hw.remove(r); r["on"] = False; self.mem_is[r["pa"]] = r["frame"]; l = self.lock
            self.w8(l + 0xA, 2); self.w8(l, 1); self.w8(l + 9, 1)

    def tick(self):
        self.now += 1; self.note()
        self.finish()
        if int((self.now - self.t0) / self.period) != int((self.now - 1 - self.t0) / self.period): self.frame()
        for k in self.card.values(): k.tick()
        for t, f in [e for e in self.events if e[0] <= self.now]: self.events.remove((t, f)); f()

    def at(self, ms, f): self.events.append((self.now + ms, f))

    # ---- threads: the worker, the second writer, and Sony's UI thread between its steps
    def word(self, a): return struct.unpack("<I", self.u.mem_read(a, 4))[0]
    def get(self, n): return self.word(self.st + F[n])
    def text(self): return bytes(self.u.mem_read(self.st + F["text"], 44)).split(b"\0")[0].decode()

    def call(self, addr, *args, limit=1 << 24):
        """A call on the UI thread, to its end. Its naps let the others run."""
        u, saved, cur = self.u, self.u.context_save(), self.cur
        self.cur = None
        for i, v in enumerate(args): u.reg_write(R[i], v)
        for i in range(4, 12): u.reg_write(R[i], 0x700 + i)
        u.reg_write(R[4], REC)
        u.reg_write(SP, STACKS + 0xF0000); u.reg_write(LR, HALT | 1)
        pc = addr | 1
        while True:
            self.nap = None
            u.emu_start(pc, HALT, count=limit)
            pc = u.reg_read(PC) & ~1
            if pc == HALT: break
            assert self.nap is not None, f"a call does not come to an end, pc {pc:#x}"
            ctx = u.context_save(); self.go(self.nap, ui=False); u.context_restore(ctx); pc |= 1
        assert u.reg_read(SP) == STACKS + 0xF0000 and u.reg_read(R[4]) == REC and [u.reg_read(R[i]) for i in range(5, 12)] == [0x700 + i for i in range(5, 12)]
        r = u.reg_read(R[0]); u.context_restore(saved); self.cur = cur
        return r

    def step(self, t):
        """One simulated millisecond of a thread (speed = instructions per ms), or its nap."""
        if t["done"] or t["wake"] > self.now: return
        if t["poll"]:                                                                              # waits for the card's lock
            r = t["poll"]()
            if r is None: return
            t["poll"], t["wake"], t["then"] = None, self.now + r[0], r[1]; return
        if t["then"]: t["then"](); t["then"] = None
        if self.held and self.held.random() < self.held_often: t["wake"] = self.now + self.held.choice((3, 6, 9, 14, 20, 28, 40, 90)); return    # Linux runs something else
        u, self.cur = self.u, t
        if t["ctx"]: u.context_restore(t["ctx"])
        else: u.reg_write(SP, t["sp"]); u.reg_write(LR, HALT | 1); u.reg_write(R[0], t["arg"])
        self.nap, self.slept, self.clocks = None, False, 0
        u.emu_start(t["pc"] | 1, HALT, count=self.speed)
        t["pc"] = u.reg_read(PC) & ~1
        self.cur = None
        if t["pc"] == HALT:
            assert u.reg_read(SP) == t["sp"]; t["done"] = True; return
        w = self.now + (self.nap or 1)
        if self.slept: w = -(-w // self.hz) * self.hz                                             # Sony's kernel wakes sleepers only at its 10 ms clock (/proc/timer_list: resolution 10000000 ns)
        t["ctx"], t["wake"] = u.context_save(), w + self.hold; self.hold = 0

    def go(self, ms, ui=True):
        for _ in range(int(ms)):
            self.tick()
            for t in list(self.th): self.step(t)
            n, = self.u.mem_read(OBJ + PAINT_N, 1)
            if ui and (n or self.now - self.last_draw >= 500): self.draw(n)

    def until(self, f, ms):
        for _ in range(ms // 20):
            if f(): return True
            self.go(20)
        return f()

    def draw(self, n):
        self.last_draw = self.now
        if n: self.u.mem_write(OBJ + PAINT_N, bytes([n - 1]))
        cb = self.word(GE + 0x22C)
        if not cb: return
        self.rects = 0
        self.call(cb & ~1)
        assert self.scene == 0
        s = self.text() if self.rects else ""
        if not self.texts or self.texts[-1] != s: self.texts.append(s)

    # ---- the loader (src/loader_big/core.c): ON clears the mod's data and writes its settings; OFF calls off(), then takes the record's hooks out
    def on(self):
        assert all(t["done"] for t in self.th), "ON clears the data under a thread that still runs"
        self.u.mem_write(self.st, bytes(M["bss"]))
        for i, v in enumerate(self.cfg): self.u.mem_write(self.st + i, bytes([(1, 2, 0)[v] if i == 2 else v]))        # format: the tests count 0 = Sony's kind 2, 1 = kind 4, 2 = kind 1; the menu shows kind 1 first
        self.u.mem_write(REC + 0x8D, b"\1\0"); self.u.mem_write(REC + 0x93, b"\0"); self.call(self.base + (M["on"] & ~1), 1); return self
    def off(self):
        """True = the page says OFF, the next press is an ON. False = ERR, still on, the next press is an OFF again."""
        u, t0, ok = self.u, self.now, True
        if not u.mem_read(REC + 0x93, 1)[0]: u.mem_write(REC + 0x93, b"\1"); self.call(self.base + (M["off"] & ~1), 0)
        for i in range(u.mem_read(REC + 0x90, 1)[0]):
            h = REC + 0xB4 + 0x28 * i; a, n = self.word(h), u.mem_read(h + 4, 1)[0]; is_, sony, mods = (bytes(u.mem_read(x, n)) for x in (a, h + 8, h + 0x18))
            if is_ == mods: u.mem_write(a, sony)
            elif is_ != sony: ok = False
        u.mem_write(REC + 0x8D, bytes([not ok, not ok])); self.ui_ms = self.now - t0; assert self.ui_ms <= 3100, f"OFF holds Sony's UI for {self.ui_ms} ms"
        return ok
    def page(self): return bytes(self.u.mem_read(REC, 32)).split(b"\0")[0].decode()
    def err(self): return self.u.mem_read(REC + 0x8E, 1)[0]
    def tag(self, t): return [int(l.split()[1], 16) for l in self.log if l.split()[0] == t]

    def clean(self):
        """Nothing left behind: lock as before, memory returned, no request left in a frame, nothing running."""
        a, b = bytearray(self.buf[0x043AB]), bytearray(self.before[0x043AB]); o = self.lock & 0xFFF
        a[o + 0xC:o + 0x28] = b[o + 0xC:o + 0x28]                            # Sony's own note of the last picture stays, as after Sony's stop
        assert a == b, ("the lock is not as before", a[o:o + 12].hex(), b[o:o + 12].hex(), self.now, self.path, self.log[-9:])
        assert not self.reserved and not self.writing and not self.hw and not self.areas, (self.reserved, self.writing, self.hw, self.areas)
    def gone(self):
        left = [m for m in self.maps.values() if m != (0, 0x1000)]            # the two hub pages are permanent (lab_hub.h)
        assert all(t["done"] for t in self.th) and not left and len(self.maps) <= 2 and not self.fds and not self.handles, (self.maps, self.fds, self.handles)

    def wrong(self, u, access, addr, size, value, ud): raise AssertionError(f"forbidden memory access at {addr:#x}, pc {u.reg_read(PC):#x} (mod +{u.reg_read(PC) - self.base:#x})")

    # ---- Linux
    def svc(self, u, intno, ud):
        nr, a = u.reg_read(R[7]), [u.reg_read(x) for x in R[:6]]
        v = 0
        if nr == 263: self.clocks += 1; self.looks += 1; self.note(); u.mem_write(a[1], struct.pack("<II", self.now // 1000, self.now % 1000 * 1000000 + min(self.clocks * 20000, 990000)))        # each look at the clock costs 20 us here
        elif nr == 157: v = 2
        elif nr == 155: u.mem_write(a[1], struct.pack("<I", self.prio))
        elif nr == 156: assert a[1] == 2 and u.reg_read(R[2]) and self.cur; self.prio = struct.unpack("<I", u.mem_read(a[2], 4))[0]
        elif nr == 162:
            s, ns = struct.unpack("<II", u.mem_read(a[0], 8)); self.nap = max(1, s * 1000 + ns // 1000000); self.slept = True; u.reg_write(R[0], 0); u.emu_stop(); return
        elif nr == 5:
            name = bytes(u.mem_read(a[0], 40)).split(b"\0")[0]
            assert (name, a[1]) in ((b"/dev/mem", 0x80000), (b"/dev/mem", 0x80002), (b"/proc/udm/dmm_units", 0x80000), (b"/tmp_bt/mods/raw_film.log", 0x441)), (name, hex(a[1]))
            if name[:5] == b"/proc" and not self.listing: v = -2
            else: self.nfd += 1; self.fds[self.nfd] = [name, a[1], 0]; v = self.nfd
        elif nr == 3:
            f = self.fds[a[0]]; assert f[0] == b"/proc/udm/dmm_units"
            b = (self.list or LISTS[{0x05: "05", 0x1F: "1f"}.get(self.mode, "4d")])[f[2]:f[2] + min(a[2], 1000)]; f[2] += len(b); u.mem_write(a[1], b); v = len(b)
        elif nr == 4:
            assert self.fds[a[0]][0].endswith(b".log"); self.log.append(bytes(u.mem_read(a[1], a[2])).decode().strip()); v = a[2]
        elif nr == 6: del self.fds[a[0]]
        elif nr == 192:
            n = (a[1] + 0xFFF) & ~0xFFF
            v = self.next_map; self.next_map += n + 0x1000
            if a[4] in self.fds:
                f, p = self.fds[a[4]], a[5]
                assert f[0] == b"/dev/mem" and a[3] == 1 and (p in PAGES and a[1] == 0x1000 or p == POOL_PAGE and a[1] == 0xC000), f"map of {p << 12:#x}"
                assert a[2] == (3 if p in WRITABLE else 1) and f[1] == (0x80002 if p in WRITABLE else 0x80000), "a page is mapped for writing that must not be"
                if self.ok_pages is not True and p == self.ok_pages: v = -12
                else:
                    u.mem_map_ptr(v, n, UC_PROT_READ | (UC_PROT_WRITE if p in WRITABLE else 0), ctypes.addressof(self.buf[p]))
                    self.maps[v] = (p << 12, n)
                    if p in WRITABLE: u.hook_add(UC_HOOK_MEM_WRITE, self.stored, (v, p << 12), begin=v, end=v + n - 1)
            else:
                assert a[3] == 0x22
                if a[1] > 0x1000 and not self.ok_buffer: v = -12
                else: u.mem_map(v, n, UC_PROT_ALL); self.maps[v] = (0, n)
        elif nr == 91:
            pa, n = self.maps[a[0]]; assert n == (a[1] + 0xFFF) & ~0xFFF; del self.maps[a[0]]; u.mem_unmap(a[0], n)
        elif nr == 144: v = -12 if a[0] == getattr(self, "no_page", None) else 0
        elif nr != 0x0F0002: raise AssertionError(f"unexpected system call {nr}")
        u.reg_write(R[0], v & 0xFFFFFFFF)

    def stored(self, u, access, addr, size, value, ud):
        if ud[0] not in self.maps: return
        a = addr - ud[0] + ud[1]
        if a >> 12 == 0x043AB: assert any(a == w and size == n for w, n in WRITES), f"a store of {size} bytes to {a:#x}"; return
        o = POOL + (a - POOL) // OBJ_LEN * OBJ_LEN; f = next((x for x in self.life if x["o"] == o), None)
        assert (a - o, size) in FIELDS, f"a store of {size} bytes to +{a - o:#x} of a frame"
        if a - o != 0xE29 and self.held and not (f and f["age"] == 0): self.late_fields += 1; return            # held up between its look at the clock and the first field: without the mark Sony never reads them, and the next preparation clears them
        if (a - o, value) == (0xE29, 0) and self.last_late == o: self.last_late = None; return              # a mark that came much too late is taken back at once
        assert f and f["age"] == 0, f"a request is written into a frame that is not waiting for its set-up: +{a - o:#x} = {value:#x}, age {f and f['age']}, late {self.very_late}, {(self.now - self.t0) % self.period:.1f} of {self.period:.1f} ms, thread {self.cur and self.cur.get('name', '')}, held {self.hold}"
        assert (self.now - self.t0) % self.period < self.period * 0.75, "a request is written too close to the set-up"
        if a - o == 0xE29 and value == 1 and self.marks + 1 in self.late_mark:                       # Linux leaves the thread out just before the mark is written: Sony goes on meanwhile
            for _ in range(self.late_mark.pop(self.marks + 1)): self.tick()
            self.marks += 1; self.very_late += 1; self.last_late = o; f = next((x for x in self.life if x["o"] == o), None)
            if f and f["age"] == 0: f["asked"] = True
            return
        if a - o == 0xE29: f["asked"] = True; self.marks += 1; self.hold = self.stall.get(self.marks, 0)       # stall: Linux leaves the thread out for so long after the n-th request

    # ---- Sony's functions
    def code(self, u, addr, size, ud):
        self.wait = None
        v = self.fn[addr]([u.reg_read(x) for x in R[:4]])
        u.reg_write(R[0], (v or 0) & 0xFFFFFFFF); u.reg_write(PC, u.reg_read(LR))
        if self.wait:
            assert self.cur, "Sony's UI thread is made to wait"
            if callable(self.wait): self.nap, self.cur["poll"] = 1, self.wait
            else: self.nap, self.cur["then"] = self.wait
            u.emu_stop()

    def f_new(self, r): self.brk += 32; return self.brk - 32
    def f_ev(self, r): assert r[1] == 0x150701A0
    def f_push(self, r): assert r[0] == 0x1234
    def f_thread(self, r):
        if self.ok_threads is False or (self.ok_threads == "one" and self.th): return 11
        self.th.append(dict(pc=r[2] & ~1, arg=r[3], ctx=None, wake=self.now + 2, done=False, then=None, poll=None, sp=STACKS + 0x30000 * (1 + (min(set(range(3)) - {x['k'] for x in self.th if not x['done']}))), k=min(set(range(3)) - {x['k'] for x in self.th if not x['done']})))
        assert sum(not t["done"] for t in self.th) <= 3
        return 0
    def f_detach(self, r): return 0
    def f_ge(self, r): return GE if self.ok_hub else 0
    def f_canvas(self, r): return CANVAS
    def f_scissor(self, r): return 0
    def f_begin(self, r): self.scene += 1
    def f_end(self, r): self.scene -= 1
    def f_rect(self, r):
        x, y, w, h = struct.unpack("<4h", self.u.mem_read(r[2], 8)); self.rects += 1
        assert self.scene == 1 and 0 <= x and x + w <= 640 and 0 <= y and y + h <= 480 and w > 0 and h > 0

    # the memory manager
    def f_alloc(self, r):
        assert r[1] == 0 and r[0] in UNITS and self.cur, "only these two units, never on Sony's UI thread"
        self.allocs += 1; n, places = UNITS[r[0]]; left = [p for p in places if p not in self.taken and p not in [x[0] for x in self.reserved.values()]]
        if self.mem == "none" or not left: self.wait = (10000, None); return 0x80000005
        if self.mem == "other place": left = [0x96000000]
        h, self.brk = self.brk, self.brk + 32; no = 0x1200 + self.allocs
        self.u.mem_write(h, struct.pack("<7I", 0, 0, 0, r[0], no, 1 + (self.mem == "two pieces"), 0)); self.u.mem_write(r[2], struct.pack("<I", h)); self.reserved[h] = (left[0], n, no); return 0

    def f_extent(self, r): self.u.mem_write(r[2], struct.pack("<II", *self.reserved[r[0]][:2])); return 0 if self.mem != "no extent" else 0x80000001

    def f_free(self, r):
        a, n, _ = self.reserved.pop(r[0])
        assert not any(x["on"] and a <= x["pa"] < a + n for x in self.hw), "the memory is given back while the hardware still writes to it"
        assert not any(a <= p < a + n for w in self.writing.values() for p, k in w[2]) and not any(a <= p < a + n for _, P, _ in self.areas.values() for p, k in P), "the memory is given back while a card still reads it"
        for f in self.life: assert not (f["age"] == 0 and self.r8(f["o"] + 0xE29) and a <= self.r32(f["o"] + 0xE2C) < a + n), "the memory is given back while a frame still names it"
        return 0

    # the cards: A: = slot 2 (mmca), E: = slot 1 (mmcb)
    def f_letter(self, r):
        dev = bytes(self.u.mem_read(r[0], 12)).split(b"\0")[0]
        return {b"/dev/mmca": ord("A") * (2 in self.cards), b"/dev/mmcb": ord("E") * (1 in self.cards)}[dev]

    def name(self, a, what):
        n = bytes(self.u.mem_read(a, 24)).split(b"\0")[0].decode()
        assert re.fullmatch(r"[AE]:/RF\d{4}(/F\d{7}\.RAW|/INFO\.TXT|)", n), n
        assert {"A": 2, "E": 1}[n[0]] in self.cards
        return n

    def on_the_card(self, slot, ms, done=None, v=0):
        """A call of Sony's that holds the card's lock for ms. On the UI thread nothing of this kind is allowed."""
        assert self.cur, "a card is used on Sony's UI thread"
        card = self.card[slot]; card.held != "me" or self.fail_("the card's lock is taken twice")
        def end(): card.drop(); done and done()
        got = card.take("call")                                       # at once: whoever has just let go is back before the thread that waits for the lock has woken up
        self.wait = lambda: (ms, end) if got or card.take("call") else None
        return v
    def fail_(self, s): raise AssertionError(s)

    def f_trylock(self, r): return 0 if self.card[{3: 1, 2: 2}[r[0]]].take("me") else 0xFFFFFFFF
    def f_unlock(self, r): k = self.card[{3: 1, 2: 2}[r[0]]]; assert k.held == "me", "somebody else's lock is opened"; k.drop()
    def f_lock_id(self, r): return {b"/dev/mmca": 2, b"/dev/mmcb": 3}[bytes(self.u.mem_read(r[0], 12)).split(b"\0")[0]]

    def f_space(self, r):
        s = SLOT[chr(r[0])]; assert s in self.cards; n = max(0, int(self.card[s].room * 8)); self.u.mem_write(r[1], struct.pack("<10I", 480000, n + 90000, n, 512, 256, 0, 0, 0, 0, 0))        # 11 GB more are free, but only in broken blocks
        return self.on_the_card(s, 1)

    def f_open(self, r):
        n = self.name(r[0], "open"); raw = n.endswith("RAW"); s = SLOT[n[0]]; self.opens.append((self.now, s))
        if r[2] == 1:
            if n not in self.files: return self.on_the_card(s, 1, v=0x80000002)
        else:
            assert r[2] == (0x26 if raw else 7) and (n not in self.files or not raw and b"result=" not in self.files[n]), "an old file is opened for writing"
            assert n[:9] in self.folders[n[0]] and not (raw and any(SLOT[x[0][0]] == s for x in self.handles.values())), "two open files on one card"
            if self.fail == ("open raw" if raw else "open", n[0]): return self.on_the_card(s, 1, v=0x80000030)
            if raw: assert n not in [x[0] for x in self.handles.values()]
            self.made.append(n)
        h = 0x40 + len(self.log) * 100 + len(self.made) + len(self.handles) * 7 + 1
        while h in self.handles: h += 1
        self.handles[h] = [n, r[2], [], bytearray(self.files.get(n, b"")) if not raw else 0, None, 0]               # INFO.TXT: an old file is opened at its start and not cut
        self.u.mem_write(r[1], struct.pack("<I", h)); return self.on_the_card(s, 4)

    def f_write(self, r):
        f = self.handles[r[0]]; n, mode = f[:2]; s = SLOT[n[0]]
        if n.endswith("RAW") and r[1] >= 0x80000000: return self.raw_write(f, s, r[1], r[2])
        if n.endswith("RAW"):                                                                  # the text at the end
            assert r[2] == 4096 and f[4] is None; b = bytes(self.u.mem_read(r[1], 4096))
            if self.fail == ("tail", n[0]) or self.dead(s): return self.on_the_card(s, 1, v=0x80000030)
            f[4] = b; return self.on_the_card(s, 1, v=4096)
        assert mode == 7 and f[5] == 0
        k = r[2] // 2 if self.fail == ("write", n[0]) else r[2]
        f[3][:k] = self.u.mem_read(r[1], k); f[5] = k; return self.on_the_card(s, 1, v=k)
    def dead(self, s): return self.fail and self.fail[0] == "direct" and self.fail[1] == s and (s in self.died or len([x for x in self.log_saved if x[1] == s]) >= self.fail[2])

    def raw_write(self, f, s, at, n):
        """Whole frames out of a direct file area: which memory is that, and are they still the pictures they were at the end of the write?"""
        base, (size, pieces, _) = next((b, a) for b, a in self.areas.items() if b <= at < b + a[0]); assert at + n <= base + size and at - base == self.areas[base][2], "not the next frame"; assert f[4] is None
        k = pieces[0][1]; assert all(m == k for _, m in pieces) and n % k == 0 == (at - base) % k, "a write that is not whole frames"; parts = pieces[(at - base) // k:(at - base + n) // k]
        for p, m in parts:
            assert any(b <= p and p + m <= b + x for b, x, _ in self.reserved.values()) and not p & 0xFFF and not m & 0xFFF, "a piece outside the reserved memory"
            assert not any(x["on"] and x["pa"] < p + m and p < x["pa"] + x["n"] for x in self.hw), "a card reads a slot the hardware is writing"
        slots = [max(q for q in self.mem_is if q <= p) for p, _ in parts]; frames = [self.mem_is[q] for q in slots]; assert None not in frames
        assert s not in [w[0] for w in self.writing.values()], "two writes at once on one card"
        no = len([x for x in self.log_saved if x[1] == s]); bad = self.fail and self.fail[1] == s and self.fail[0] in ("direct", "short", "hang") and no + len(parts) > self.fail[2] and self.fail[0]
        if bad == "direct": self.died.add(s)
        if self.card[s].room * 2 ** 20 < n: bad = "full"
        self.writing[f[0]] = (s, self.now, parts); self.peak = max(self.peak, len(self.writing)); self.calls.append((self.now, s, len(parts), k)); there = n // 2 + 4096 if bad == "short" else 0 if bad else n
        def done():
            assert [self.mem_is[q] for q in slots] == frames, "a frame changed while it was being saved"
            del self.writing[f[0]]; f[3] += there; self.areas[base][2] += there; self.card[s].room -= there / 2 ** 20
            for x in frames[:there // k]: f[2].append(x); self.log_saved.append((f[0], s))
        return self.on_the_card(s, 5 if bad else max(1, round(n / self.rate[s - 1] / 1e3 + self.call_ms[s - 1])) + self.pause(s) if bad != "hang" else 0, done, {"direct": 0x80000061, "full": 0x80010003}.get(bad, there)) if bad != "hang" else self.hang()

    def hang(self): self.wait = lambda: None; return 0
    def pause(self, s):
        """A card stops for up to 1.5 s now and then (seen in the owner's films)."""
        ms = 0
        for p in [p for p in (self.pauses or {}).get(s, ()) if p[0] <= self.now]: self.pauses[s].remove(p); ms += p[1]
        return ms

    def f_area(self, r):
        sp = self.u.reg_read(SP); at, n = self.word(sp), self.word(sp + 4)
        if len(self.areas) + (self.others if isinstance(self.others, int) else self.others(self.now)) >= 2: return 0x80000005
        assert r[1] == 512 and 1 <= r[3] <= 8 and self.cur, "at most 8 pieces, never on Sony's UI thread"
        lst = struct.unpack(f"<{2 * r[3]}I", self.u.mem_read(r[2], 8 * r[3])); P = list(zip(lst[::2], lst[1::2])); assert sum(k for a, k in P) == r[0] <= 0x20000000 and not any(k % 512 for a, k in P)
        self.area_no += 1; v = next(v for v in (0x80000000 + (self.area_no + k) % 7 * 0x10000000 for k in range(7)) if v not in self.areas); self.areas[v] = [r[0], P, 0]; self.u.mem_write(at, struct.pack("<I", v)); self.u.mem_write(n, struct.pack("<I", r[0])); return 0
    def f_clear(self, r): del self.areas[r[0]]

    def f_close(self, r):
        n, mode, what, size, tail, _ = self.handles.pop(r[0]); s = SLOT[n[0]]; bad = 0x80000031 if self.fail in (("close", n[0]) if mode == 7 else ("close raw", n[0]),) else 0
        if mode == 7: self.files[n] = bytes(size)
        elif not bad: self.files[n] = (what, size, tail); self.lengths.append(size)
        self.on_card = dict(self.files); return self.on_the_card(s, 8 if mode != 7 else 3, v=bad)

    def f_mkdir(self, r):
        n = self.name(r[0], "mkdir")
        if n in self.folders[n[0]]: return self.on_the_card(SLOT[n[0]], 1, v=0x80000022)
        if self.fail == ("mkdir", n[0]): return self.on_the_card(SLOT[n[0]], 1, v=0x80000030)
        self.folders[n[0]].add(n); return self.on_the_card(SLOT[n[0]], 5)

    # ---- what the text file says
    def lines(self, n):
        return [dict(x.split("=", 1) for x in l.split() if "=" in x) | {"": l.split()[0]} for l in self.files[n].decode().splitlines() if l]




def shape(mode, picture, fmt):
    """What the mod has to save, calculated here on its own."""
    w, h = SIZES[mode]; vw, vh, top = {0x05: (2000, 1124, 6), 0x4D: (3840, 2160, 8), 0x4C: (3840, 2160, 8), 0x13: (5012, 2820, 4), 0x1F: (6000, 3376, 8)}[mode]
    lb = w // 4 * QUARTERS[(2, 4, 1)[fmt]]; lines = h if picture == 0 else (vw // 2 if picture == 1 else vw * 5 // 12) & ~1
    first = 0 if picture == 0 else (top + (vh - lines) // 2) & ~1
    return lb, first, lines


class Case(unittest.TestCase):
    def ended(self, c, ms=60000, n=1): self.assertTrue(c.until(lambda: len(c.tag("rf_end")) >= n, ms), c.log[-8:]); c.go(60)

    def film(self, c, no=1, step=1, lost=0, result=0, cards="EA"):
        """Reads the film as the Mac tool will: all files of both cards by number. Every frame must be the right one of the core's."""
        info = {}
        for l in c.files[f"{cards[0]}:/RF{no:04d}/INFO.TXT"].decode().splitlines():
            for x in l.split():
                if "=" in x: info.setdefault(x.split("=", 1)[0], x.split("=", 1)[1])
        for k in cards[1:]: self.assertEqual(c.files[f"{k}:/RF{no:04d}/INFO.TXT"], c.files[f"{cards[0]}:/RF{no:04d}/INFO.TXT"])
        fb, got = int(info["frame_bytes"]), {}
        for n, (what, size, tail) in ((n, v) for n, v in c.files.items() if f":/RF{no:04d}/F" in n):
            if tail is None: self.assertTrue(result, "a file without its end"); continue
            t = tail.decode().split("\n"); self.assertEqual((t[0], t[2], t[3].strip(), len(t)), ("RAWFILM1", f"frame_bytes={fb}", "", 4)); self.assertTrue(len(tail) == 4096 and size + 4096 <= 2 ** 29)
            nos = [k for x in t[1].removeprefix("frames=").split(",") if x for a, b in [(x.split("-") * 2)[:2]] for k in range(int(a), int(b) + 1)]; self.assertTrue(0 <= size - fb * len(nos) < (fb if result or c.fail else 1) and len(nos) == len(what) and (nos or result), (n, size, len(what), t[1]))
            if nos: self.assertEqual(nos[0], int(n[11:18]))
            for k, w in zip(nos, what): self.assertNotIn(k, got); got[k] = w
        base = {w - k * step for k, w in got.items()}
        self.assertEqual(len(base), 1 if got else 0, "a frame has the wrong number")
        self.assertEqual((int(info["result"]), int(info["frames"])), (result, len(got)), info)
        holes = sorted(set(range(max(got) + 1)) - set(got)) if got else []
        if lost is not None: self.assertEqual((int(info["lost"]), len(holes)), (lost, lost), (info, holes[:9]))
        return info, got


class Normal(Case):
    def test_red_button(self):
        c = Cam().on(); self.assertEqual(c.err(), 0)
        c.go(6000); self.assertEqual((c.allocs, c.made, c.asked), (0, [], 0)); self.assertIn("RAW FILM: READY FOR THE RED BUTTON", c.texts)      # only armed: nothing is held
        c.button(); c.go(3000); self.assertEqual(sorted(a for a, n, x in c.reserved.values()), [0x84000000, 0x99C00000])
        c.button(); self.ended(c); c.clean(); i, g = self.film(c)
        self.assertGreater(len(g), 40); self.assertEqual((i["film"], i["mode"], i["kind"], i["width"], i["height"], i["joined"]), ("1", "0000004d", "2", "4352", "2176", "3864"))
        self.assertAlmostEqual(int(i["period_us"]), 41708, delta=400)
        self.assertEqual(c.on_card, c.files); self.assertEqual(c.peak, 2); self.assertEqual(c.wiped, 0)
        print("   both cards:", len(g), "frames,", {k: i[k] for k in ("slots", "free_min", "look_ms_max", "late", "wiped", "odd", "frame_bytes")}, "messages:", " | ".join(x for x in c.texts if x))
        c.go(500); c.button(); c.go(2500); c.button(); self.ended(c, n=2); self.film(c, 2); c.off(); c.clean(); c.gone()                              # a second clip
        for f in c.life: self.assertEqual(c.r8(f["o"] + 0xE29), 0)

    def test_clip_ends_late(self):
        """The film ends with the button, not when Sony has finished the clip; and that late end does not start another one."""
        c = Cam().on(); c.go(700); c.button(); c.go(2500); c.button(clip_ends=6000); self.assertTrue(c.until(lambda: c.tag("rf_mem_back"), 4000)); self.assertEqual(c.path, 9); self.ended(c, 9000); i, g = self.film(c); self.assertTrue(40 < len(g) < 53, len(g)); self.assertFalse(c.reserved)       # 2.5 s of clip, less 0.3 s waiting and the frames that measure
        c.go(8000); self.assertEqual((c.path, len(c.tag("rf_film"))), (8, 1)); c.button(); c.go(2000); c.button(); self.ended(c, n=2); self.film(c, 2); c.off(); c.clean(); c.gone()
        t = c.files["E:/RF0001/INFO.TXT"]; self.assertTrue(t.count(LISTS["4d"][:2000]) == 2 and b"\nat the end\n" in t)            # Sony's list before and at the end

    def test_in_standby(self):
        c = Cam((1, 2, 0, 0, 0, 1)).on(); self.ended(c); c.clean(); i, g = self.film(c); self.assertAlmostEqual(len(g), 120, delta=3); self.assertEqual((i["slots"], i["path"]), ("27", "8"))
        self.assertIn(f"RAW FILM: {len(g)} FRAMES SAVED, LOST 0", c.texts); c.go(9000); self.assertEqual(len(c.tag("rf_film")), 1); c.off(); c.clean(); c.gone()

    def test_menu_open(self):
        """The test film waits until the menu (or a photo, a page of its own, a playing clip) is gone, also when the path word says movie all the time."""
        for at, v in ((0, 2), (0, 0x20000000), (0x11, 1), (0x20, 1), (0x23, 1)):
            c = Cam((1, 2, 0, 0, 0, 0)); c.u.mem_write(OVER + at, struct.pack("<I", v)); c.on(); c.go(9000); self.assertEqual((c.tag("rf_film"), c.allocs, c.made), ([], 0, [])); self.assertIn("RAW FILM: STARTS 3 S AFTER THE MENU", c.texts)
            c.u.mem_write(OVER + at, bytes(4)); c.go(2800); self.assertEqual(c.tag("rf_film"), []); self.ended(c); c.clean(); self.film(c); c.u.mem_write(OVER, b"\2"); c.go(500); c.u.mem_write(OVER, b"\0"); c.go(6000); self.assertEqual(len(c.tag("rf_film")), 1); c.off(); c.clean(); c.gone()
        c = Cam((0, 2, 0, 0, 0, 0)); c.u.mem_write(OVER, b"\2"); c.on(); c.go(1000); c.button(); c.go(2000); c.button(); self.ended(c); self.film(c); c.off(); c.gone()                 # the red button does not ask for it
        for bad in (0, 3, 0x7FFFFFF0):
            c = Cam((1, 2, 0, 0, 0, 0)); c.u.mem_write(VU + OVER_SLOT, struct.pack("<I", bad)); c.no_page = 0x7FFFF000; c.on(); self.assertEqual((c.err(), len(c.tag("rf_no_view_word"))), (0, 1)); self.ended(c); c.off(); c.gone()     # not found: as before

    def test_sonys_count(self):
        """The count may run in steps of 1, 2 or 4 and begin again at 0 in the middle of the film."""
        for k, n0 in ((1, 0xFFFFFF - 60), (2, 0xFFFFFF - 101), (4, 0xFFFFFF - 203), (1, 0)):
            for step in (1, 2):
                c = Cam((1, 2, 0, 0, step - 1, 1), count0=n0, count_step=k).on(); self.ended(c); c.clean(); i, g = self.film(c, step=step); self.assertAlmostEqual(len(g), 120 // step, delta=3); self.assertEqual(i["count_step"], str(k)); c.off(); c.gone()

    def test_every_2nd(self):
        c = Cam((1, 2, 0, 0, 1, 1)).on(); self.ended(c); c.clean(); i, g = self.film(c, step=2); self.assertAlmostEqual(len(g), 60, delta=2); c.off(); c.gone()


def job(i):
    """so many frames go onto a card in one call"""
    return min(8, max(1, min(22_000_000 // int(i["frame_bytes"]), int(i["slots"]) // 7)))


class Clip(Case):
    """Sony's clip is written to a card that takes RAW as well: how long does its thread wait for the card?"""
    def test_goes_first(self):
        for mode, fps, name in ((0x05, 59.94, "HD 60p"), (0x4D, 23.976, "Super 35 24p"), (0x1F, 23.976, "full frame 24p")):
            for on in (1, 2):
                for each, every in ((2_000_000, 480), (500_000, 40), (8_000_000, 640)):
                    c = Cam((0, 0, 2, 0, 0, 0), fps=fps, mode=mode, rate=(80, 72), clip_on=on, clip_bytes=each, clip_every=every).on(); c.go(700); c.button(); c.go(5000); c.button(clip_ends=900); self.ended(c); c.clean()
                    r = c.tag("rf_end")[0] >> 24; i, g = self.film(c, result=r); self.assertIn(r, (0, ERR["FULL"])); w, fb = c.card[on].waits, int(i["frame_bytes"]); most = job(i); frame = most * fb / (80, 72)[on - 1] / 1e3
                    self.assertEqual(max(x[2] for x in c.calls), most); self.assertLess(c.card[on].most_left * c.clip_bytes, 17e6)
                    self.assertTrue(w and max(w) <= frame + 9, (name, on, max(w), frame)); self.assertLess(c.card[on].left, 2 * c.clip_calls); self.assertGreater(len(g), 20); c.off(); c.gone()
                    if on == 1: print(f"   {name}, clip in pieces of {each / 1e6:g} MB: {len(g)} frames, lost {i['lost']}, the clip waited {len([x for x in w if x > 1])} of {len(w)} times, at most {max(w)} ms (one call {frame:.0f} ms), {most} frames per call", flush=True)

    def test_on_both_cards(self):
        """Simult. Rec: Sony writes its clip to both cards."""
        for mode, fps in ((0x05, 59.94), (0x4D, 23.976)):
            for phase in (0.1, 0.5, 0.9):
                c = Cam((0, 0, 2, 0, 0, 0), fps=fps, mode=mode, rate=(80, 72), clip_on=3, phase=phase).on(); c.go(700); c.button(); c.go(6000); c.button(clip_ends=900); self.ended(c); c.clean(); r = c.tag("rf_end")[0] >> 24; i, g = self.film(c, result=r); self.assertIn(r, (0, ERR["FULL"])); fb = int(i["frame_bytes"])
                for s in (1, 2): w = sorted(c.card[s].waits); one = job(i) * fb / (80, 72)[s - 1] / 1e3; self.assertLessEqual(w[-1], one + 9, (mode, s, w[-6:], one)); self.assertLess(c.card[s].most_left * c.clip_bytes, 17e6)
                c.off(); c.gone()

    def test_one_card(self):
        """Only one card takes the RAW film, wherever the clip is."""
        for cards in (1, 2):
            for on in (1, 2): c = Cam((0, 2, 2, cards, 0, 0), rate=(80, 72), clip_on=on).on(); c.go(700); c.button(); c.go(4000); c.button(); self.ended(c); c.clean(); r = c.tag("rf_end")[0] >> 24; i, g = self.film(c, result=r, cards="EA"[cards - 1]); self.assertEqual(max(x[2] for x in c.calls), job(i)); self.assertLess(c.card[on].most_left * c.clip_bytes, 17e6); c.off(); c.gone()

    def test_slow_cards(self):
        """Cards that are far too slow for RAW, and a 100M clip that goes on after the film has ended: never more than half of Sony's 48 MB buffer is waiting."""
        for rate in ((30, 30), (45, 25), (25, 60)):
            for on in (1, 2):
                c = Cam((0, 0, 2, 0, 0, 0), rate=rate, clip_on=on, clip_bytes=4_000_000, clip_every=320, call_ms=(11, 9)).on(); c.go(700); c.button(); c.go(17000); c.button(clip_ends=900); self.ended(c); c.clean(); i, g = self.film(c, result=ERR["FULL"])
                most = c.card[on].most_left * 4; self.assertLess(most, 25, (rate, on)); print(f"   cards with {rate[0]} and {rate[1]} MB/s, clip on {on}: {len(g)} frames, at most {most} MB of the clip waited, at most {max(c.card[on].waits)} ms"); c.off(); c.gone()

    def test_closing(self):
        """The end of Sony's clip: dozens of small calls on its card while the RAW film goes on. How much longer does it take than alone?"""
        for name, ops in (("quick", [(2 + k % 5, 1) for k in range(40)]), ("slower", [(3 + 7 * k % 18, 1 + k % 5) for k in range(40)]), ("with pauses", [(4, 1 if k % 6 else 40) for k in range(40)])):
            alone = sum(a + b for a, b in ops)
            for on in (1, 2):
                for phase in (0.0, 0.4, 0.8):
                    c = Cam((0, 0, 2, 0, 0, 0), rate=(81, 73), clip_on=on, clip_bytes=4_000_000, clip_every=533, call_ms=(11, 9), phase=phase).on(); c.go(700); c.button(); c.go(5000 + int(phase * 300)); c.button(ops=ops); self.assertTrue(c.until(lambda: c.path == 8, 20000)); self.ended(c); c.clean(); i, g = self.film(c); more = c.close_ms - alone
                    if phase == 0.4: print(f"   closing a clip, {name}, card {on}: alone {alone} ms, with the RAW film {c.close_ms} ms, {i['lost']} lost, fewest free slots {i['free_min']} of {i['slots']}")
                    self.assertLess(more, 1300 if name == "with pauses" else 700, (name, on, phase)); c.off(); c.gone()

    def test_long_files(self):
        """Few long files: every opening on the clip's card costs the clip two card commands and a write."""
        for mode, fps in ((0x4D, 23.976), (0x05, 59.94)):
            c = Cam((0, 0, 2, 0, 0, 0), fps=fps, mode=mode, rate=(80, 72)).on(); c.go(700); c.button(); c.go(33000 if mode == 0x4D else 24000); c.button(clip_ends=1200); self.ended(c); c.clean(); i, g = self.film(c); fb = int(i["frame_bytes"])
            for s in (1, 2):
                n = [size for (k, v) in c.files.items() if k.endswith("RAW") and SLOT[k[0]] == s for size in (v[1],)]; self.assertTrue(all(2 ** 29 - 4096 >= x > 2 ** 29 - 4096 - 9 * fb for x in n[:-1]), (n, fb))
                self.assertGreater(len(n), s == 2 or mode == 0x4D); self.assertLessEqual(len([o for o in c.opens if o[1] == s]), len(n) + 3)      # and INFO.TXT: is it there, first text, last text
            print(f"   mode {mode:x}: {len(g)} frames in", len([k for k in c.files if k.endswith("RAW")]), "files, up to", round(max(c.lengths) / 2 ** 20), "MB"); c.off(); c.gone()

    def test_text_after_the_clip(self):
        """INFO.TXT is written to its end only when Sony has closed its clip, or after 15 s."""
        for ends, wait in ((200, 0), (4000, 1), (60000, 1)):
            c = Cam((0, 2, 2, 0, 0, 0)).on(); c.go(700); c.button(); c.go(2500); t0 = c.now; c.button(clip_ends=ends); self.ended(c, 40000); last = [o[0] for o in c.opens][-1] - t0; self.assertTrue(ends <= last < ends + 900 if ends < 9000 else 14000 < last < 17500, (ends, last)); self.film(c); c.until(lambda: c.off(), 90000); c.gone()

    def test_photo_mode(self):
        """The red button works in P, A, S and M too: there the film does not start, and says why. After the dial it does."""
        c = Cam(path=2).on(); c.go(2000); self.assertNotIn("RAW FILM: READY FOR THE RED BUTTON", c.texts); c.button(); c.go(2500); self.assertIn("RAW FILM: TURN THE DIAL TO MOVIE", c.texts); c.rec_flag = False; c.set_path(2); c.go(1500)
        self.assertEqual((c.allocs, c.made, c.tag("rf_film")), (0, [], [])); c.set_path(8); c.go(900); c.button(); c.go(1500); c.button(); self.ended(c); c.clean(); self.film(c); c.off(); c.gone()


class Room(Case):
    def test_both_run_full(self):
        for cfg, room, keep in (((0, 2, 0, 0, 0, 0), (1700, 1650), 1024), ((1, 2, 0, 0, 0, 4), (600, 550), 64)):
            c = Cam(cfg, room=room, rate=(148, 148)).on(); c.go(700); cfg[0] or c.button(); self.ended(c); r = c.tag("rf_end")[0] >> 24; i, g = self.film(c, result=r); self.assertEqual(r, ERR["ROOM"]); self.assertGreater(len(g), 40)
            self.assertIn(f"RAW FILM: CARD FULL, {len(g)} FRAMES SAVED", c.texts); self.assertGreater(min(c.card[1].room, c.card[2].room), keep - 40); print("   both cards nearly full:", len(g), "frames, left", [round(c.card[k].room) for k in (1, 2)], "MB")
            if not cfg[0]: c.go(1000); c.button()
            c.go(500); c.clean(); c.off(); c.gone()

    def test_one_runs_full(self):
        """One card has little room left: the film goes on with the other one, and no frame is lost or saved twice."""
        for room, on in (((1400, 30000), 2), ((30000, 1400), 1)):
            c = Cam((0, 2, 2, 0, 0, 0), room=room, rate=(148, 148), clip_on=on).on(); c.go(700); c.button(); c.go(19000); self.assertEqual(c.tag("rf_end"), []); c.button(); self.ended(c); c.clean(); i, g = self.film(c); self.assertGreater(len(g), 300)
            self.assertEqual(c.tag("rf_card_stops"), [1]); self.assertGreater(min(c.card[1].room, c.card[2].room), 1024 - 40); c.off(); c.gone()

    def test_full_before(self):
        c = Cam(room=(1200, 900)).on(); c.go(700); c.button(); c.go(2500); self.assertIn("RAW FILM: THE CARDS ARE FULL", c.texts); self.assertEqual((c.allocs, c.made), (0, [])); c.button(); c.off(); c.clean(); c.gone()
        c = Cam((0, 2, 2, 0, 0, 0), room=(1200, 30000)).on(); c.go(700); c.button(); c.go(2500); c.button(); self.ended(c); c.clean(); self.film(c, cards="A"); self.assertTrue(all(n[0] == "A" for n in c.files)); c.off(); c.gone()

    def test_somebody_fills_it(self):
        """The room disappears faster than the film uses it (a photo, the clip): the card says so, what is saved stays."""
        c = Cam((1, 2, 0, 0, 0, 2), room=(500, 500)).on(); self.assertTrue(c.until(lambda: len(c.log_saved) > 8, 20000)); c.card[1].room = c.card[2].room = 3; self.ended(c); c.clean(); r = c.tag("rf_end")[0] >> 24
        self.assertIn(r, (ERR["ROOM"], ERR["WRITE"])); i, g = self.film(c, result=r, lost=None); self.assertGreater(len(g), 8); c.off(); c.gone()


class Dial(Case):
    def test_while_saving(self):
        """The dial is turned to a photo mode while the last frames are being saved: the memory must be back at once, and what the text file says must be true."""
        for k in range(10):
            c = Cam((0, 0, 0, 0, 0, 0), rate=(30, 22), phase=k / 10).on(); c.go(700); c.button(); c.until(lambda: c.free_now() < 0.35, 20000); c.button(clip_ends=30 + 130 * k); self.assertTrue(c.until(lambda: "RAW FILM: SAVING" in c.texts or c.tag("rf_end"), 9000))
            c.go(37 * k); c.set_path(2); t0 = c.now; self.assertTrue(c.until(lambda: not c.reserved, 9000)); ms = c.now - t0; self.ended(c); c.clean(); r = c.tag("rf_end")[0] >> 24; self.assertIn(r, (ERR["DIAL"], ERR["FULL"]))
            i, g = self.film(c, result=r, lost=None); self.assertLess(ms, 1000); self.assertGreater(len(g), 3)
            if r == ERR["DIAL"]: self.assertIn(f"RAW FILM: DIAL TURNED, {len(g)} FRAMES SAVED", c.texts)
            print(f"   dial turned while saving: memory back after {ms} ms, {len(g)} frames saved", flush=True); c.off(); c.gone()

    def test_blink(self):
        """The path word leaves "movie" for 30 ms between the clip and standby: nothing is dropped."""
        c = Cam((0, 0, 0, 0, 0, 0), rate=(60, 40)).on(); c.go(700); c.button(); c.until(lambda: c.free_now() < 0.5, 20000); c.button(clip_ends=60000); c.go(300); c.set_path(1); c.go(30); c.set_path(8); self.ended(c); c.clean()
        r = c.tag("rf_end")[0] >> 24; self.assertIn(r, (0, ERR["FULL"])); self.film(c, result=r); c.off(); c.gone()


class Stalls(Case):
    def test_stalls(self):
        """The thread is left out for up to 0.4 s right after a request: the object can be back with a later frame. Frames may be lost, never misplaced."""
        for mode, fps in ((0x05, 59.94), (0x4D, 23.976)):
            for core in ("ok", "slow prepare"):
                lost = 0
                for k in range(8):
                    c = Cam((1, 2, 1, 0, 0, int(mode == 0x4D)), mode=mode, fps=fps, core=core, phase=k / 8, stall={1: (0, 60)[k & 1], 9: 20 + 13 * k, 21: 45 + 7 * k, 33: 150 + 30 * k}).on(); self.ended(c); c.clean(); i, g = self.film(c, lost=None); lost += int(i["lost"])
                    self.assertGreater(len(g), 9); self.assertIn(int(i["lost"]) - len(set(range(max(g) + 1)) - set(g)), (0, 1, 2)); c.off(); c.gone()        # one lost at the very end leaves no gap
                print(f"   stalls, mode {mode:x}, {core}: {lost} frames lost in 8 films, none misplaced", flush=True)


    def test_busy(self):
        """Linux often runs something else for 3 to 90 ms, at any moment. Nothing is refused, so nothing may look like it: no BATTERY OUT, every saved frame the right one."""
        for mode, fps in ((0x05, 59.94), (0x4D, 23.976), (0x13, 29.97)):
            for often in (0.01, 0.04):
                res, lost, good, unseen = [], 0, 0, 0
                for k in range(10):
                    c = Cam((1, 2, 2, 0, 0, 1), mode=mode, fps=fps, phase=k / 10, held=random.Random(k), held_often=often).on(); self.ended(c); c.clean(); r = c.tag("rf_end")[0] >> 24; i, g = self.film(c, result=r, lost=None)
                    self.assertIn(r, (0, ERR["BUSY"])); self.assertEqual((c.refused, i["refused"], i["size_off"], c.word(c.st + F["stuck"])), (0, "0", "0", 0)); res.append(r); lost += int(i["lost"]); good += len(g); unseen += int(i["unseen"]); c.off(); c.gone()
                print(f"   busy processor, mode {mode:x}, {often:.0%} of the looks late: {good} frames saved, {lost} lost, {unseen} requests not seen, {sum(map(bool, res))} of {len(res)} films ended early", flush=True)


class Modes(Case):
    def test_all(self):
        for mode, fps in ((0x05, 59.94), (0x05, 23.976), (0x4D, 23.976), (0x4C, 29.97), (0x13, 29.97), (0x1F, 23.976)):
            for picture in (0, 1, 2):
                for fmt in (0, 1, 2):
                    path = 8 + (picture + fmt) % 2; c = Cam((9 - path, picture, fmt, 0, 0, 0), fps=fps, mode=mode, path=8).on(); c.go(600)
                    if path == 9: c.button(); c.go(2600); c.set_path(8)
                    self.ended(c); c.clean(); r = c.tag("rf_end")[0] >> 24; i, g = self.film(c, result=r); self.assertIn(r, (0, ERR["FULL"]))
                    lb, first, lines = shape(mode, picture, fmt); off, fb = int(i["offset"]), int(i["frame_bytes"])
                    self.assertEqual((int(i["line_bytes"]), int(i["from_line"]), int(i["lines"])), (lb, first, lines))
                    if fmt: self.assertEqual(off, 0)                                          # half size: one chain from the first line down
                    self.assertTrue(off % 4096 == 0 == fb % 4096 and (fmt or off <= first * lb < off + 4096) and off + fb - 4096 < (first + lines) * lb <= off + fb <= (lb * SIZES[mode][1] + 4095) & ~4095, i)
                    self.assertGreater(len(g), 7); c.off(); c.gone()

    def test_other_mode(self):
        c = Cam(mode=0x46).on(); c.go(500); c.button(); c.go(3000); self.assertIn("RAW FILM: NOT IN THIS VIDEO MODE 70", c.texts); self.assertEqual((c.allocs, c.made), (0, [])); c.off(); c.clean(); c.gone()


class Cards(Case):
    def test_one_card(self):
        for cards, k, rate in (((1,), "E", (148, 68)), ((2,), "A", (148, 90))):
            c = Cam((1, 2, 1, 0, 0, 0), cards=cards, rate=rate).on(); self.ended(c); c.clean(); i, g = self.film(c, cards=k); self.assertGreater(len(g), 45); self.assertEqual(c.peak, 1); c.off(); c.gone()
        for cfg, k in ((1, "E"), (2, "A")):
            c = Cam((1, 2, 1, cfg, 0, 0), rate=(148, 90)).on(); self.ended(c); c.clean(); self.film(c, cards=k); self.assertTrue(all(n[0] == k for n in c.files)); c.off(); c.gone()

    def test_too_slow(self):
        c = Cam((1, 0, 0, 0, 0, 4), mode=0x1F).on(); self.ended(c); c.clean(); i, g = self.film(c, result=ERR["FULL"]); self.assertGreater(len(g), 9)          # full frame: ends by itself, without holes
        self.assertIn(f"RAW FILM: CARDS TOO SLOW, {len(g)} FRAMES SAVED", c.texts); print("   full frame 24p whole, normal format:", len(g), "frames,", round(int(i["film_ms"]) / 1000, 1), "s"); c.off(); c.gone()

    def test_no_card(self):
        c = Cam(cards=()).on(); c.go(500); c.button(); c.go(2000); self.assertIn("RAW FILM: NO MEMORY CARD", c.texts); c.off(); c.clean(); c.gone(); self.assertEqual(c.allocs, 0)

    def test_folder_there(self):
        c = Cam((1, 2, 1, 0, 0, 0), folders=("E:/RF0001", "A:/RF0001", "A:/RF0002")).on(); self.ended(c); c.clean(); self.film(c, 3); c.off(); c.gone()

    def test_card_fails(self):
        for slot in (1, 2):
            for n in (0, 5, 9):                                                               # the card is dead: its open file never gets its end, the frames in memory go to the other card
                c = Cam((1, 2, 0, 0, 0, 1), fail=("direct", slot, n)).on(); self.ended(c); c.clean(); r = c.tag("rf_end")[0] >> 24; self.assertEqual(r, ERR["WRITE"]); self.assertIn(f"CARD ERROR SLOT {slot}", c.texts[-1])
                i, g = self.film(c, result=r, lost=None); self.assertEqual(len(g), len([1 for x in c.log_saved if x[1] != slot])); self.assertGreater(len(g), 3); c.off(); c.gone()
            c = Cam((1, 2, 2, 0, 0, 1), fail=("short", slot, 9), rate=(50, 50)).on(); self.ended(c); c.clean(); r = c.tag("rf_end")[0] >> 24; self.assertIn(r, (0, ERR["FULL"])); i, g = self.film(c, result=r); self.assertEqual(len([1 for x in c.log_saved if x[1] == slot]), 9 // job(i) * job(i) + job(i) // 2); self.assertGreater(len(g), 90); c.off(); c.gone()    # only a part of a frame fits: full, the other card goes on
        for what, r, e in ((("open raw", "A"), "WRITE", "80000030"), (("close raw", "E"), "CLOSE", "80000031"), (("tail", "E"), "CLOSE", "80000030")):
            c = Cam((1, 2, 0, 0, 0, 0), fail=what).on(); self.ended(c); c.clean(); self.assertEqual(c.tag("rf_end")[0] >> 24, ERR[r]); i, g = self.film(c, result=ERR[r], lost=None); self.assertEqual(i["error"], e); self.assertGreater(len(g), 3); c.off(); c.gone()
        for what in (("open", "E"), ("open", "A"), ("write", "E"), ("write", "A"), ("close", "E"), ("close", "A"), ("mkdir", "E"), ("mkdir", "A")):
            c = Cam((1, 2, 0, 0, 0, 0), fail=what).on(); self.ended(c); c.clean(); self.assertNotEqual(c.tag("rf_end")[0] >> 24, 0, what); self.assertEqual(c.asked, 0, what); self.assertIn("RAW FILM: 0 FRAMES, CARD ERROR SLOT " + {"E": "1", "A": "2"}[what[1]], c.texts); c.off(); c.gone()
        for k in "EA": c = Cam((1, 2, 0, 0, 0, 0), fail=("mkdir", k)).on(); self.ended(c); self.assertLessEqual(sum(map(len, c.folders.values())), 1); c.off(); c.gone()                          # no heap of empty folders on the good card

    def test_card_hangs(self):
        """A card that never answers: the film ends with a message, memory and mod stay as they are, OFF says why."""
        for slot in (1, 2):
            for n in (0, 9):
                c = Cam((1, 2, 0, 0, 0, 3), fail=("hang", slot, n)).on(); self.assertTrue(c.until(lambda: c.tag("rf_card_hangs"), 60000)); c.go(500); self.assertEqual(c.texts[-1], "RAW FILM: CARD STOPPED - BATTERY OUT")
                self.assertTrue(c.reserved and not c.hw and not c.tag("rf_end")); made = list(c.made); c.go(70000); self.assertEqual((c.texts[-1], c.made), ("RAW FILM: CARD STOPPED - BATTERY OUT", made))
                for _ in range(3): self.assertFalse(c.off()); self.assertEqual((c.page(), c.err(), c.ui_ms < 50), ("RAW Film: BATTERY OUT FIRST", 1, True)); c.go(300)
                self.assertTrue(c.reserved); self.assertEqual(c.prio, 1)

    def test_areas_taken(self):
        """A photo that is being saved has one of Sony's two direct areas, for a moment both of them."""
        c = Cam((1, 2, 1, 0, 0, 1), areas=1).on(); self.ended(c); c.clean(); self.film(c); c.off(); c.gone()
        c = Cam((1, 2, 1, 0, 0, 1), areas=lambda now: 2 if 5000 < now < 5700 else 0).on(); self.ended(c); c.clean(); self.film(c); c.off(); c.gone()
        c = Cam((1, 2, 1, 0, 0, 1), areas=2).on(); self.ended(c); c.clean(); self.assertEqual(c.tag("rf_end")[0] >> 24, ERR["WRITE"]); i, g = self.film(c, result=ERR["WRITE"], lost=None); self.assertEqual((i["error"], len(g)), ("80000005", 0)); c.off(); c.gone()

    def test_battery_out(self):
        """Taken out at any moment: what the card holds then is INFO with everything that is needed to read the frames."""
        c = Cam().on(); c.go(1000); c.button(); c.go(2000)
        for n in ("E:/RF0001/INFO.TXT", "A:/RF0001/INFO.TXT"):
            t = c.on_card[n].decode()
            for k in ("mode=0000004d", "kind=2", "width=4352", "height=2176", "line_bytes=4352", "offset=", "frame_bytes=", "joined=3864", "visible_width=3840"): self.assertIn(k, t)
            self.assertNotIn("result=", t)
        c.off(); c.clean(); c.gone()


class Memory(Case):
    def test_less(self):
        for cfg, kw, pieces in (((1, 2, 0, 0, 0, 0), dict(busy="5056e"), [0x99C00000]), ((1, 2, 1, 0, 0, 0), dict(busy="36e"), [0x84000000])):
            a = {"36e": 0x99C00000, "5056e": 0x84000000}[kw["busy"]]; lst = LISTS["4d"].rstrip(b"\n") + b"\n0291  %08x 1 0 1 1 0 0 %08x %08x 0291\n" % (int(kw["busy"], 16), a, 0x1000000)
            c = Cam(cfg, lst=lst, taken=[a]).on(); self.assertTrue(c.until(lambda: c.tag("rf_mem"), 9000)); c.go(200); self.assertEqual([x[0] for x in c.reserved.values()], pieces); self.ended(c); c.clean()
            r = c.tag("rf_end")[0] >> 24; i, g = self.film(c, result=r); self.assertGreater(len(g), 9); self.assertEqual((c.allocs, len(c.tag("rf_mem_used"))), (1, 1)); c.off(); c.gone()

    def test_none(self):
        for mem, n in (("none", 1), ("two pieces", 2), ("other place", 2), ("no extent", 2)):
            c = Cam((1, 2, 0, 0, 0, 0), mem=mem).on(); self.ended(c, 90000); c.clean(); self.assertEqual((c.tag("rf_end")[0] >> 24, c.allocs, c.asked), (ERR["MEM"], n, 0), mem); self.assertIn("RAW FILM: NO FREE MEMORY", c.texts); c.off(); c.gone()
        c = Cam((1, 2, 0, 0, 0, 0), lst=LISTS["empty"]).on(); self.ended(c); c.clean(); self.assertEqual((c.tag("rf_end")[0] >> 24, c.allocs), (ERR["MEM"], 0)); c.off(); c.gone()       # not divided for movies: hands off
        c = Cam(buffer=False).on(); c.go(500); c.button(); c.go(2000); self.assertIn("RAW FILM: TOO LITTLE MEMORY", c.texts); self.assertEqual(c.allocs, 0); c.off(); c.clean(); c.gone()


class Length(Case):
    """How long do the owner's cards (80 and 72 MB/s, measured by RAW Test; the clip takes 12.5 MB/s of slot 1) keep up?"""
    def test_owners_cards(self):
        for mode, fps, name in ((0x4D, 23.976, "Super 35 24p"), (0x4C, 29.97, "Super 35 30p"), (0x1F, 23.976, "full frame 24p"), (0x05, 59.94, "HD 60p")):
            for picture, p in ((0, "whole"), (2, "2.4:1")):
                r = []
                for fmt in (0, 1):
                    c = Cam((0, picture, fmt, 0, 0, 0), fps=fps, mode=mode, rate=(80, 72)).on(); c.go(700); c.button(); c.until(lambda: c.tag("rf_end"), 9000); half = c.free_now() if c.reserved else 0; c.until(lambda: c.tag("rf_end"), 9000 if half < 0.8 else 0); full = bool(c.tag("rf_end")); rest = c.free_now()
                    if not full: c.button(); self.ended(c)
                    c.clean(); i, g = self.film(c, result=ERR["FULL"] if full else 0); r.append(f"{'normal' if not fmt else 'half size'}: " + (f"{len(g) / fps:.1f} s" if full else ("runs on" if half >= 0.8 or rest >= half - 0.05 else f"about {18 + 9 * rest / (half - rest):.0f} s") + f" ({rest * 100:.0f} % of the memory free)")); c.off(); c.gone()
                print(f"   {name}, {p}: " + ", ".join(r), flush=True)


class Core(Case):
    def test_slow_prepare(self):
        c = Cam((1, 2, 0, 0, 0, 1), core="slow prepare").on(); self.ended(c); c.clean(); i, g = self.film(c); print("   preparation takes up to 3 ms:", len(g), "frames, wiped", i["wiped"]); c.off(); c.gone()

    def test_some_refused(self):
        """A refused request costs the clip some frames, too: after the first one the mod asks for nothing more until the battery was out. Without Sony's mark, or with an object that is
        back at once: the second line ends the film long before Sony's 12 (the bench stops there, see ends_early)."""
        for core in ("refuses", "gives back"):
            for cfg, fps, mode in (((1, 2, 0, 0, 0, 1), 23.976, 0x4D), ((1, 0, 2, 0, 0, 1), 59.94, 0x05), ((1, 0, 2, 0, 1, 1), 29.97, 0x4C)):
                for mark in (True, False):
                    c = Cam(cfg, core=core, fps=fps, mode=mode); c.marks_it = mark; c.on(); self.ended(c); c.clean()
                    if mark and core == "refuses":
                        i, g = self.film(c, lost=None, result=ERR["MODE"], step=1 + cfg[4]); self.assertEqual((c.refused, i["refused"], i["unseen"]), (1, "1", "0")); self.assertLessEqual(c.asked, 9)
                        self.assertTrue(4 <= len(g) <= 7 and int(i["lost"]) <= 1, (len(g), i["lost"])); self.over(c, len(g)); continue
                    i, g = self.film(c, lost=None, result=ERR["BUSY"], step=1 + cfg[4]); self.assertTrue(6 <= c.refused <= 9 and i["refused"] == "0" and int(i["unseen"]) >= 6, (core, mark, c.refused, i)); c.off(); c.gone()

    def over(self, c, n):
        """After a refusal: the box stays, no other film, OFF says why."""
        text = f"RAW FILM: STOPPED, {n} SAVED - BATTERY OUT"; self.assertEqual(c.texts[-1], text); films, asked = len(c.tag("rf_film")), c.asked; c.go(300)
        if not c.rec_flag: c.button()
        c.go(3000); c.button(); c.go(2000); self.assertEqual((c.texts[-1], len(c.tag("rf_film")), c.asked), (text, films, asked)); d = c.draws; c.go(20000); self.assertEqual(c.texts[-1], text)
        for _ in range(3): self.assertFalse(c.off()); self.assertEqual((c.page(), c.err()), ("RAW Film: BATTERY OUT FIRST", 1)); c.go(200)

    def test_held_up_before_the_mark(self):
        """Linux leaves the thread out between its last look at the clock and the mark, until Sony has set the frame up without it. Such a picture must not be saved."""
        n = 0
        for mode, fps in ((0x05, 59.94), (0x4D, 23.976)):
            for ms in range(2, 44, 3):
                c = Cam((1, 2, 2, 0, 0, 0), mode=mode, fps=fps, late_mark={k: ms for k in (1, 9, 30)}); c.before_setup = True; c.on(); self.ended(c); c.clean(); r = c.tag("rf_end")[0] >> 24; i, g = self.film(c, result=r, lost=None); self.assertEqual(r, 0); self.assertGreater(len(g), 30); n += c.very_late; c.off(); c.gone()
        self.assertGreater(n, 60)

    def test_deeper(self):
        """The set-up two frames after the preparation instead of one: no false alarm, and a refusal is still noticed."""
        for mode, fps in ((0x05, 59.94), (0x4D, 23.976)):
            for core, mark in (("ok", True), ("refuses", True), ("refuses", False)):
                c = Cam((1, 2, 2, 0, 0, 1), mode=mode, fps=fps, core=core); c.depth, c.marks_it = 2, mark; c.on(); self.ended(c); c.clean(); r = c.tag("rf_end")[0] >> 24; i, g = self.film(c, result=r, lost=None)
                if core == "ok": self.assertEqual((r, int(i["lost"])), (0, 0)); self.assertGreater(len(g), 90); c.off(); c.gone()
                elif mark: self.assertEqual((r, c.refused), (ERR["MODE"], 1)); self.over(c, len(g))
                else: self.assertEqual(r, ERR["BUSY"]); self.assertLessEqual(c.refused, 9); c.off(); c.gone()

    def test_trial(self):
        """The first request goes out alone. If Sony refuses it, for whatever reason, it stays the only one."""
        for path in (8, 9):
            for mode, fps in ((0x4D, 23.976), (0x05, 59.94), (0x4C, 29.97)):
                c = Cam((9 - path, 0, 2, 0, 0, 1), core="refuses first", mode=mode, fps=fps).on(); c.go(700)
                if path == 9: c.button()
                self.ended(c); c.clean(); i, g = self.film(c, result=ERR["MODE"]); self.assertEqual((c.asked, c.refused, len(g)), (1, 1, 0)); self.over(c, 0)

    def test_open_gate(self):
        """The picture is taller than in the table: no request, no memory, no folder, and the box says why."""
        for start in (0, 1):
            for tall in (88, 148, 244, 624):
                c = Cam((start, 0, 2, 0, 0, 0), mode=0x1F); c.tall = tall; c.on(); c.go(2500); text = f"RAW FILM: TURN OPEN GATE OFF 3008 X {3392 + tall}"; self.assertIn(text, c.texts); self.assertNotIn("RAW FILM: READY FOR THE RED BUTTON", c.texts); c.texts.clear()
                if start == 0: c.button()
                c.go(3500); self.assertIn(text, c.texts); self.assertEqual((c.asked, c.allocs, c.made, sum(map(len, c.folders.values()))), (0, 0, [], 0))
                if start == 0: c.button(); c.tall = 0; c.go(900); c.button(); c.go(1500); c.button(); self.ended(c); i, g = self.film(c, result=c.tag("rf_end")[0] >> 24, lost=None); self.assertGreater(len(g), 9)
                c.off(); c.clean(); c.gone()

    def test_open_gate_meanwhile(self):
        """The size changes while the film is being made ready, or in its middle: at most three requests are refused."""
        most = 0
        for wait in list(range(60, 900, 70)) + [1500, 2600]:
            c = Cam((0, 0, 2, 0, 0, 0), mode=0x1F).on(); c.go(700); c.button(); c.go(wait); c.tall = 624; self.assertTrue(c.until(lambda: c.tag("rf_end") or c.tag("rf_not_here"), 60000)); c.go(60); c.clean()
            if c.tag("rf_not_here"): self.assertEqual((c.asked, c.allocs), (0, 0)); self.assertIn("RAW FILM: TURN OPEN GATE OFF 3008 X 4016", c.texts); c.off(); c.gone(); continue
            r = c.tag("rf_end")[0] >> 24; self.assertIn(r, (ERR["SIZE"], ERR["MODE"], ERR["FULL"])); i, g = self.film(c, result=r, lost=None)
            self.assertLessEqual(c.refused, 3, wait); most = max(most, c.refused); self.assertEqual(r == ERR["MODE"], c.refused > 0)
            if c.refused: self.over(c, len(g)); continue
            self.assertTrue(r == ERR["FULL"] or any("TURN OPEN GATE OFF" in x for x in c.texts), (r, c.texts)); c.off(); c.gone()
        print("   Open Gate comes on in the middle: at most", most, "requests refused")

    def test_never_finished(self):
        c = Cam(core="hangs").on(); c.go(700); c.button(); c.go(4000); c.set_path(8); self.ended(c)
        self.assertEqual(c.tag("rf_end")[0] >> 24, ERR["NOT_DONE"]); self.assertTrue(c.reserved and c.tag("rf_kept_reserved")); self.assertEqual(c.texts[-1], "RAW FILM: STOP - TAKE THE BATTERY OUT")
        for _ in range(3): self.assertFalse(c.off()); self.assertEqual((c.page(), c.err()), ("RAW Film: BATTERY OUT FIRST", 1)); c.go(700); self.assertEqual(c.texts[-1], "RAW FILM: STOP - TAKE THE BATTERY OUT")
        self.assertTrue(c.reserved); n = len(c.made); c.button(); c.go(3000); self.assertEqual((len(c.made), len(c.tag("rf_film"))), (n, 1))              # no second film

    def test_somebody_else(self):
        for a, v in ((LOCK + 0xA, 1), (LOCK + 0xA, 2), (LOCK + 8, 1), (LOCK + 9, 1)):
            c = Cam(busy=(a, v)).on(); c.go(700); c.button(); c.go(2500); self.assertIn("RAW FILM: CAMERA BUSY", c.texts); self.assertEqual((c.allocs, c.asked, c.made), (0, 0, [])); c.off(); c.clean(); c.gone()

    def test_other_lock(self):
        c = Cam((1, 2, 0, 0, 0, 0), which=1).on(); self.ended(c); c.clean(); self.film(c); c.off(); c.gone()


class Stop(Case):
    def test_any_time(self):
        rng, refused = random.Random(5), 0
        for i in range(48):
            what = ("stop", "off", "mode", "photo")[i % 4]; c = Cam((0, 2, rng.randrange(3), 0, 0, 1), phase=rng.random(), rate=(rng.randrange(30, 150), rng.randrange(20, 70))).on(); c.go(700); c.button(); c.go(rng.randrange(1, 2600))
            if what == "stop": c.set_path(8)
            elif what == "mode": c.set_mode(0x13, SIZES[0x13])
            elif what == "photo": c.set_path(2)
            else:
                while not c.off(): c.go(300); self.assertLess(c.now, 90000)
                c.clean(); c.gone()
            if what != "off": c.go(3500 if what == "mode" else 9000)
            if c.refused:                                                                         # the frames that were under way have the old size: refused
                self.assertEqual(what, "mode"); self.assertLessEqual(c.refused, 3); refused += 1; c.clean(); self.assertFalse(c.off()); self.assertEqual(c.page(), "RAW Film: BATTERY OUT FIRST")
            else: c.until(lambda: c.off(), 90000); c.clean(); c.gone()
            for n in range(1, 1 + len(c.tag("rf_end"))):
                if f"E:/RF{n:04d}/INFO.TXT" in c.files and b"result=" in c.files[f"E:/RF{n:04d}/INFO.TXT"]: self.film(c, n, result=c.tag("rf_end")[n - 1] >> 24, lost=None)

    def test_off_while_saving(self):
        """Saving takes longer than OFF may hold Sony's menu: the page says so, nothing breaks, the next OFF works; then ON again."""
        for k in range(6):
            c = Cam((0, 0, 0, 0, 0, 0), rate=(14, 11)).on(); c.go(700); c.button(); c.until(lambda: c.free_now() < 0.3, 9000)
            if k & 1: c.button(); c.go(200 * k)
            self.assertFalse(c.off()); self.assertEqual((c.page(), c.err()), ("RAW Film: SAVING, OFF AGAIN", 1)); c.go(60); self.assertEqual(c.texts[-1], "RAW FILM: SAVING")
            while not c.off(): c.go(500); self.assertLess(c.now, 90000)
            self.assertEqual((c.page(), c.err()), ("RAW Film", 0)); c.clean(); c.gone(); r = c.tag("rf_end")[0] >> 24; self.film(c, result=r)
            c.path != 8 and c.set_path(8); c.log.clear(); c.on(); c.go(700); c.button(); c.go(1500); c.button(); self.ended(c); r = c.tag("rf_end")[0] >> 24; self.film(c, 2, result=r); c.until(lambda: c.off(), 90000); c.clean(); c.gone()

    def test_on_off_on(self):
        c = Cam((1, 2, 1, 0, 0, 0)).on(); self.ended(c); c.off(); c.gone(); c.log.clear(); c.on(); self.ended(c); self.film(c, 1); self.film(c, 2); c.off(); c.gone(); c.clean()


class Refuse(Case):
    def test_other_bytes(self):
        for i, (n, a) in enumerate(CHECKED):
            c = Cam(bad=i).on(); self.assertEqual((c.err(), len(c.tag("rf_refused"))), (1, 1), n); c.button(); c.go(2000); self.assertEqual((c.th, c.allocs, c.made), ([], 0, [])); c.off(); c.clean(); c.gone()
        for a in (0x039345D8, 0x039345F7, 0x0393CA30, 0x0393CA4F, 0x0393CB40, 0x0393CB5F, 0x03ADFE20, 0x03ADFE3F):
            c = Cam(bad_core=a).on(); self.assertEqual((c.err(), len(c.tag("rf_other_core"))), (1, 1), hex(a)); c.button(); c.go(2000); self.assertEqual((c.th, c.allocs), ([], 0)); c.off(); c.clean(); c.gone()

    def test_no_map_no_hub_no_thread(self):
        for p in list(PAGES) + [POOL_PAGE]:
            c = Cam(pages=p).on(); self.assertEqual((c.err(), len(c.tag("rf_nomap"))), (1, 1), hex(p)); c.clean(); c.gone()
        c = Cam(hub=False).on(); self.assertEqual((c.err(), len(c.tag("rf_nohub"))), (1, 1)); c.clean(); c.gone()
        c = Cam(threads=False).on(); self.assertEqual((c.err(), len(c.tag("rf_nothread"))), (1, 1)); c.clean(); c.gone()
        c = Cam((1, 2, 0, 0, 0, 0), threads="one").on(); self.ended(c); c.clean(); self.assertEqual((c.tag("rf_end")[0] >> 24, c.asked), (ERR["THREAD"], 0)); c.off(); c.gone()


def inf_(c, k, n): return c.files[f"{k[0]}:/RF{n:04d}/INFO.TXT"].decode()[-900:]


class Random(Case):
    def test_random(self):
        seed = int(os.environ.get("SEED", "1")); frames = lost = films = 0
        for i in range(int(os.environ.get("RUNS", "25"))):
            rng = random.Random(seed * 1000 + i); mode, fps = rng.choice(((0x05, 59.94), (0x05, 23.976), (0x4D, 23.976), (0x4C, 29.97), (0x13, 29.97), (0x1F, 23.976)))
            r2 = random.Random(seed * 1000 + i + 500000); each, every = r2.choice(((2_000_000, 480), (4_000_000, 320), (500_000, 40)))                              # the cards' own ways, and a thread that is held up right before a request
            more = dict(clip_on=r2.choice((1, 1, 2, 3)), clip_bytes=each, clip_every=every, call_ms=r2.choice(((0, 0), (11, 9))), late_mark={r2.randrange(1, 250): r2.randrange(3, 60) for _ in range(r2.choice((0, 0, 3, 8)))},
                        pauses={s: sorted((r2.randrange(20000), r2.randrange(100, 1500)) for _ in range(r2.choice((0, 2, 5)))) for s in (1, 2)})
            c = Cam((rng.randrange(2), rng.randrange(3), rng.randrange(3), rng.choice((0, 0, 0, 1, 2)), rng.choice((0, 0, 1)), rng.randrange(2)), **more, mode=mode, fps=fps, phase=rng.random(), count0=rng.choice((0x4000, 0xFFFF80)), count_step=rng.choice((1, 2)), held=rng if rng.random() < 0.7 else None, held_often=rng.choice((0.1, 0.02, 0.005, 0.005)), which=rng.randrange(2),
                    core=rng.choice(("ok", "ok", "ok", "ok", "slow prepare", "refuses", "gives back", "refuses first")),  cards=rng.choice(((1, 2), (1, 2), (1,), (2,))), rate=(rng.randrange(20, 200), rng.randrange(10, 90)), speed=rng.choice((60000, 60000, 8000))).on(); step = 1 + (c.u.mem_read(c.st + 4, 1)[0] == 1); stuck = lambda: c.word(c.st + F["stuck"]) == 3
            for _ in range(rng.randrange(2, 6)):
                x = rng.randrange(8)
                if x < 4: c.button(rng.choice((0, 0, 1500, 4000)), [(r2.randrange(1, 30), r2.choice((1, 1, 3, 8, 40))) for _ in range(r2.randrange(5, 50))] if r2.random() < 0.5 else None)
                elif x == 4:
                    self.assertTrue(c.until(lambda: stuck() or c.off(), 90000))
                    if stuck(): break
                    c.clean(); c.on()
                elif x == 5: c.set_path(rng.choice((2, 8, 9, 0)))
                if rng.random() < 0.08: c.tall = rng.choice((0, 88, 624)); c.was_tall = True                      # Open Gate, on or off
                c.go(rng.randrange(4500))
            self.assertLessEqual(c.refused, 9 * len(c.tag("rf_film")))
            c.set_path(8); c.go(rng.randrange(2500))
            self.assertTrue(c.until(lambda: stuck() or c.off(), 90000)); c.clean()
            if stuck(): self.assertGreater(c.refused, 0); self.assertFalse(c.off()); self.assertEqual(c.page(), "RAW Film: BATTERY OUT FIRST")      # only after a real refusal
            else: c.gone()
            for n in range(1, 1 + len(c.tag("rf_film"))):
                k = "".join(k for k in "EA" if f"{k}:/RF{n:04d}/INFO.TXT" in c.files)
                if k and b"result=" in c.files[f"{k[0]}:/RF{n:04d}/INFO.TXT"]:
                    r = int(re.search(rb"result=(\d+)", c.files[f"{k[0]}:/RF{n:04d}/INFO.TXT"]).group(1)); self.assertTrue(r not in (ERR["MODE"], ERR["SIZE"]) or c.refused or hasattr(c, "was_tall"), ("a false alarm", c.core, inf_(c, k, n))); inf, g = self.film(c, n, step=step, result=r, lost=None, cards=k); frames += len(g); lost += int(inf["lost"]); films += len(g) > 0
        print(f"   seed {seed}: {films} films, {frames} frames saved, {lost} lost, every saved one is the right one")


if __name__ == "__main__":
    names = {"stalls": Stalls, "clip": Clip, "room": Room, "dial": Dial, "normal": Normal, "length": Length, "modes": Modes, "cards": Cards, "memory": Memory, "core": Core, "stop": Stop, "refuse": Refuse, "random": Random}
    parts = [a for a in sys.argv[1:] if a in names] or list(names)
    s = unittest.TestSuite(unittest.defaultTestLoader.loadTestsFromTestCase(names[p]) for p in parts)
    sys.exit(not unittest.TextTestRunner(verbosity=1).run(s).wasSuccessful())
