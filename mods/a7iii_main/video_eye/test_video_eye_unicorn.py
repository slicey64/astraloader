#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Tests of VideoEye.mod: the finished file under the real loader and Sony's real libraries, writing into Sony's real camera core
(av-cam.bin); and the core's own movie focus code (0x63843406..0x63843678) run on that memory with made-up faces.
  test_video_eye_unicorn.py [NAME ...]
What this cannot show: how the lens behaves with the smaller area, how good the face finder is, and the caches of the real processor."""
import pathlib
import random
import struct
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path[:0] = [str(HERE.parent / "cinema_common")]
from kit_sim import *  # noqa: E402,F403
from kit_tests import *  # noqa: E402,F403
import kit_tests  # noqa: E402
import camera_sim  # noqa: E402
import unicorn as uc  # noqa: E402
from unicorn.arm_const import *  # noqa: E402,F403
from camera_sim import RAM, RAM_LO, RAM_HI  # noqa: E402

HERE = pathlib.Path(__file__).resolve().parent

NAME, LOG = "Video Eye AF", "video_eye"
MODFILE = pathlib.Path(os.environ.get("MOD_PATH", HERE / "build/VideoEye.mod"))
CORE = (HERE / "build/eye_core.bin").read_bytes()
VA = 0x60000000
CAVE, HOOK, TUNE, TABLE = 0x035C6500, 0x0384354C, 0x0461ACF7, 0x0461AC26
WISH, MARK = CAVE + 0xC0, CAVE + 0xC4
FACE, LOCK, PATH, REC = 0x042179DC, 0x041DD304, 0x04339E28, 0x043122AD
OLD, STOCK_BYTE = bytes.fromhex("9af8d100"), 0x40
OUT, FRAME, REQ = 0x70000000, 0x70008000, 0x70001000


def record(w=640, h=360, box=(200, 80, 320, 220), a=(240, 130), b=(285, 130), side=0, turn=0, state=0, ident=1):
    """One face as Sony's converter (0x638133a8) leaves it. a, b: the eyes, None = not valid."""
    r = bytearray(0x6C)
    struct.pack_into("<HHI", r, 0x18, w, h, ident)
    struct.pack_into("<4i4I", r, 0x24, *box, side, turn, state, 0)
    struct.pack_into("<I2B", r, 0x44, 1, a is not None, b is not None)
    struct.pack_into("<4i", r, 0x5C, *(a or (0, 0)), *(b or (0, 0)))
    return bytes(r)


class Focus:
    """Sony's movie focus builder, from "there is a face" to the finished area."""
    def __init__(self, ram):
        u = self.u = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB)
        u.mem_map_ptr(RAM_LO + VA, RAM_HI - RAM_LO, uc.UC_PROT_ALL, ctypes.addressof(ram))
        u.mem_map(0x70000000, 0x10000)

    def area(self, rec_va, frame=(0, 34, 640, 394)):
        u = self.u
        u.mem_write(0x70000000, bytes(0x10000))
        u.mem_write(OUT + 8, struct.pack("<4i", *frame))
        u.mem_write(FRAME + 0x20, struct.pack("<I", 0x647538B4))
        saved = {UC_ARM_REG_R4: OUT, UC_ARM_REG_R5: REQ, UC_ARM_REG_R6: OUT + 8, UC_ARM_REG_R8: rec_va, UC_ARM_REG_SB: OUT + 0x5C, UC_ARM_REG_SP: FRAME}
        u.reg_write(UC_ARM_REG_CPSR, 0x40000030)                       # first: the stack pointer belongs to the mode
        for reg, v in saved.items():
            u.reg_write(reg, v)
        u.ctl_flush_tb()
        u.emu_start(0x63843407, 0x63843678, count=200000)
        assert u.reg_read(UC_ARM_REG_PC) == 0x63843678 and u.reg_read(UC_ARM_REG_SP) == FRAME and u.reg_read(UC_ARM_REG_R4) == OUT
        return struct.unpack("<4i", u.mem_read(OUT + 0x5C, 16))


def ram_copy(): return ctypes.create_string_buffer(bytes(RAM), len(RAM))
def put(ram, pa, data): ctypes.memmove(ctypes.addressof(ram) + pa - RAM_LO, bytes(data), len(data))
def get(ram, pa, n): return ctypes.string_at(ctypes.addressof(ram) + pa - RAM_LO, n)


def table(d1=STOCK_BYTE):
    """Sony's tuning bytes, as in the lab's settings copy (property 0x30062); in av-cam.bin itself they are still empty."""
    t = bytearray(256)
    t[0xD1], t[0xD2], t[0xE1] = d1, 0x5B, 0x30
    return bytes(t)


def some_face(rnd):
    w, h = rnd.choice([(640, 360), (640, 480), (320, 180), (1280, 720)])
    fw, fh = rnd.randrange(w // 14, w // 2), rnd.randrange(h // 14, h // 2)
    x, y = rnd.randrange(0, w - fw), rnd.randrange(0, h - fh)
    eye = lambda: (rnd.randrange(x, x + fw), rnd.randrange(y, y + fh)) if rnd.random() < .8 else None
    return dict(w=w, h=h, box=(x, y, x + fw, y + fh), a=eye(), b=eye(), side=rnd.randrange(3), turn=rnd.randrange(9), state=rnd.choice([0, 2, 5]))


def patched(ram):
    put(ram, CAVE, CORE)
    put(ram, HOOK, JUMP)


def _jump():
    import re
    t = (HERE / "build/eye_core.h").read_text()
    return struct.pack("<I", int(re.search(r"JUMP_NEW (0x[0-9a-f]+)", t)[1], 16))


JUMP = _jump()


# ---------------- the camera core ---------------- (the numbers first: what stock does)
def core_without_a_wish_is_sony():
    """No wish, or the wanted eye is not valid: to the pixel what Sony's code does, 1,500 faces."""
    stock, ours, rnd = ram_copy(), ram_copy(), random.Random(1)
    for r in (stock, ours):
        put(r, TABLE, table())
    patched(ours)
    s, o, used = Focus(stock), Focus(ours), 0
    for i in range(1500):
        f = some_face(rnd)
        rec = record(**f)
        for r in (stock, ours):
            put(r, FACE + 4, rec)
        wish = 0 if i % 2 else 1 if f["a"] is None else 2 if f["b"] is None else 0
        small = rnd.choice([0, 8])
        put(ours, WISH, struct.pack("<2I", wish | small, 0))
        assert s.area(FACE + 4 + VA) == o.area(FACE + 4 + VA), (i, f, wish)
        assert get(ours, WISH, 8) == struct.pack("<2I", wish | small, 0), "marked without having done it"
        used += wish != 0
    assert used > 100


def core_aims_at_one_eye():
    ours, rnd, n = ram_copy(), random.Random(2), 0
    put(ours, TABLE, table())
    patched(ours)
    o = Focus(ours)
    for i in range(3000):
        f = some_face(rnd)
        pick, small = rnd.choice([1, 2]), rnd.choice([0, 8])
        eye = f["a"] if pick == 1 else f["b"]
        put(ours, FACE + 4, record(**f))
        put(ours, WISH, struct.pack("<2I", pick | small, 0))
        x0, y0, x1, y1 = o.area(FACE + 4 + VA)
        wish, mark = struct.unpack("<2I", get(ours, WISH, 8))
        assert wish == pick | small and get(ours, TABLE, 256) == table(), "the core changed the wish or Sony's table"
        at = lambda v, to, of: (v * to + of // 2) // of                # Sony rounds each edge
        fw, fh = at(f["box"][2], 640, f["w"]) - at(f["box"][0], 640, f["w"]), at(f["box"][3], 360, f["h"]) - at(f["box"][1], 360, f["h"])
        if eye is None or fw < 0x30:
            assert mark == 0
            continue
        n += 1
        assert mark == pick, hex(mark)
        along, across = (4, 8) if small else (256 / 85, 256 / 51)
        dw, dh = (across, along) if f["side"] else (along, across)
        ww, wh = max(fw / dw, 28 if small else 42), max(fh / dh, 22 if small else 33)
        ex, ey = eye[0] * 640 / f["w"], 34 + eye[1] * 360 / f["h"]
        want = (max(0, ex - ww / 2), max(34, ey - wh / 2), min(640, ex + ww / 2), min(394, ey + wh / 2))
        assert all(abs(p - q) <= 3 for p, q in zip((x0, y0, x1, y1), want)), (f, pick, small, (x0, y0, x1, y1), want)
        assert x0 <= ex + 1 and ex - 1 <= x1 and y0 <= ey + 1 and ey - 1 <= y1, "the eye is not inside"
    assert n > 1000, n


def core_with_the_old_instruction():
    """The core still runs Sony's instruction while the wish is there (caches): Sony's area to the pixel, nothing in its way."""
    stock, ours, rnd = ram_copy(), ram_copy(), random.Random(3)
    for r in (stock, ours):
        put(r, TABLE, table())
    put(ours, CAVE, CORE)
    s, o = Focus(stock), Focus(ours)
    for i in range(400):
        rec = record(**some_face(rnd))
        for r in (stock, ours):
            put(r, FACE + 4, rec)
        put(ours, WISH, struct.pack("<2I", i % 16, 0))
        assert s.area(FACE + 4 + VA) == o.area(FACE + 4 + VA)


# ---------------- the mod ----------------
def cam(movie=True, rec=None, settings=None, start=1500, auto=True, byte=STOCK_BYTE, core=True):
    """The camera with this mod. A focus run per picture (30 a second) as Sony does it, on the memory that the mod writes."""
    c = camera(MODFILE, auto=False, start=0, values=settings)
    c.poke(TABLE, table(byte))
    c.sony_table = table(byte)
    c.poke(PATH, struct.pack("<I", 8 if movie else 2))
    c.poke(FACE + 0xDC, struct.pack("<I", 0))
    c.focus = Focus(c.ram)
    c.runs = core
    c.areas = []
    face(c, rec)
    c.before = c.phys(CAVE, 256), c.phys(HOOK, 4), c.phys(TABLE, 256)
    c.before_on = {pa for n, pa in c.maps.values() if pa}
    if auto:
        c.pick(NAME, "Mod Status")
        assert c.state(NAME) == "ON", c.log(LOG)
        c.close_menu()
        live(c, start)
    return c


def face(c, rec):
    c.rec_now = rec
    c.poke(FACE + 4, rec or bytes(0x6C))


def live(c, ms):
    for _ in range(max(1, ms // 30)):
        c.go(30)
        assert c.phys(TABLE, 256) == c.sony_table, "Sony's tuning table was written: the core may save it"
        if c.runs and c.rec_now and c.phys(PATH)[0] >= 8:
            c.areas.append(c.focus.area(FACE + 4 + VA))
    return c


def middle(c): return (c.areas[-1][0] + c.areas[-1][2]) / 2, (c.areas[-1][1] + c.areas[-1][3]) / 2
def on_eye(c, eye): x, y = middle(c); return abs(x - eye[0]) <= 2 and abs(y - 34 - eye[1]) <= 2
def boxes(c):
    """The eye's box on the screen: x, y, w, h (the frame's upper edge), 0 if there is none."""
    c.w8(OBJ + 0x12F3430, 1); c.woken = True
    c.go(10)
    r = [x[0] for x in c.rects]
    for i in range(len(r) - 3):
        t, b, l, q = r[i:i + 4]
        if t[3] == b[3] == 2 and l[2] == q[2] == 2 and t[2] == b[2] and 18 <= t[2] <= 72 and l[3] == b[1] - t[1] - 2 and q[0] == t[0] + t[2] - 2:
            return t[0], t[1], t[2], b[1] + 2 - t[1]
    return 0


def is_stock(c):
    assert c.phys(HOOK) == OLD and c.phys(TABLE, 256) == c.before[2], (c.phys(HOOK), c.phys(TUNE, 1))
    assert c.phys(CAVE, 192) in (bytes(192), CORE.ljust(192, b"\0")) and c.phys(WISH) == bytes(4) and c.phys(MARK + 4, 56) == bytes(56)


def page():
    c = cam(auto=False)
    c.open_menu()
    c.pick(NAME)
    r = [x for p in range(len(c.pages())) for x in c.rows(p)]
    assert r == [("< Back", ""), ("Mod Status", "OFF"), ("Eye", "Nearer eye"), ("Focus area", "Normal"), ("Eye box", "On")], r
    assert c.phys(HOOK) == OLD and c.phys(CAVE, 256) == bytes(256), "something was written while OFF"


def on_and_off():
    c = cam(rec=record())
    for _ in range(2):
        assert c.phys(HOOK) == JUMP and c.phys(CAVE, len(CORE)) == CORE and "ve_first_aimed_at_eye 00000001" in c.log(LOG), c.log(LOG)
        assert on_eye(c, (240, 130)), c.areas[-1]
        c.open_menu()
        off(c)
        is_stock(c)
        live(c, 300)
        assert c.areas[-1] == Focus(c.ram).area(FACE + 4 + VA) and c.phys(TUNE, 1)[0] == STOCK_BYTE
        c.open_menu()
        c.pick(NAME, "Mod Status")
        c.close_menu()
        live(c, 1500)
    quiet(c)


def refusals():
    for what, pa, data in (("code around the jump", 0x03843656, b"\0\0"), ("another jump", HOOK, b"\1\2\3\4"), ("place not empty", CAVE + 0xF0, b"\1"),
                           ("address of the table", 0x04759028, b"\0"), ("place not empty", WISH, b"\1")):
        c = cam(auto=False)
        c.poke(pa, data)
        ram = bytes(c.ram)
        c.pick(NAME, "Mod Status")
        text = c.text(c.records()[0], 32)
        assert c.state(text) == "ERR" and text.startswith(NAME + ": "), (what, text, c.log(LOG))
        c.close_menu()
        live(c, 1000)
        assert bytes(c.ram) == ram and not c.threads, what
        assert not [1 for at, (n, p) in c.maps.items() if p and p not in c.before_on], "a page is still mapped"


def nearer_eye():
    """Which eye is nearer when the head turns, upright and on its side; Sony's own tables say where the eyes then are."""
    #            side turn  a           b           nearer
    for side, turn, a, b, near in ((0, 4, (212, 130), (250, 130), 2), (0, 7, (270, 130), (308, 130), 1), (0, 4, (250, 130), (212, 130), 1), (0, 7, (308, 130), (270, 130), 2),
                                   (2, 4, (260, 92), (260, 130), 2), (2, 7, (260, 170), (260, 208), 1), (1, 4, (260, 170), (260, 208), 1), (1, 7, (260, 92), (260, 130), 2)):
        c = cam(rec=record(box=(200, 80, 320, 220), a=a, b=b, side=side, turn=turn))
        assert c.phys(WISH)[0] & 3 == near and on_eye(c, (a, b)[near - 1]), (side, turn, a, b, near, hex(c.phys(TUNE, 1)[0]))


def stays_on_it():
    """A face to the camera that wobbles by a few pixels: never another eye. The person walks: the area follows."""
    rnd, c = random.Random(4), cam(rec=record())
    first = c.phys(WISH)[0] & 3
    for i in range(150):
        dx, dy, j = i * 2, i // 4, lambda: rnd.randrange(-4, 5)
        a, b = (140 + dx + j(), 130 + dy + j()), (185 + dx + j(), 130 + dy + j())
        face(c, record(box=(100 + dx, 80 + dy, 220 + dx, 220 + dy), a=a, b=b))
        live(c, 30)
        assert c.phys(WISH)[0] & 3 == first and on_eye(c, (a, b)[first - 1]), i
    assert "ve_changes_of_eye 00000000" in finish(c)


def finish(c):
    c.open_menu()
    off(c)
    is_stock(c)
    return c.log(LOG)


def head_turns():
    """From one side to the other: one change, not at once but within half a second."""
    left = record(a=(212, 130), b=(250, 130), turn=4)
    right = record(a=(270, 130), b=(308, 130), turn=7)
    c = cam(rec=left)
    assert c.phys(WISH)[0] & 3 == 2
    face(c, right); live(c, 240)
    assert c.phys(WISH)[0] & 3 == 2, "too quick"
    live(c, 400)
    assert c.phys(WISH)[0] & 3 == 1
    for _ in range(10):                                                # it flickers between both: stays
        face(c, left); live(c, 90); face(c, right); live(c, 90)
        assert c.phys(WISH)[0] & 3 == 1


def an_eye_disappears():
    c = cam(rec=record())
    face(c, record(a=None)); live(c, 120)
    assert c.phys(WISH)[0] & 3 == 1 and c.areas[-1] != c.areas[0], "a blink: waits, Sony's way meanwhile"
    face(c, record()); live(c, 90)
    assert on_eye(c, (240, 130))
    face(c, record(a=None)); live(c, 400)
    assert c.phys(WISH)[0] & 3 == 2 and on_eye(c, (285, 130))
    face(c, record(a=None, b=None)); live(c, 1000)
    assert c.phys(WISH)[0] & 3 == 0
    face(c, None); live(c, 500)
    face(c, record(box=(20, 20, 140, 160), a=(60, 70), b=(105, 70))); live(c, 200)
    assert c.phys(WISH)[0] & 3 in (1, 2)


def left_and_right():
    for s, a, b, want in ((1, (240, 130), (285, 131), 1), (2, (240, 130), (285, 131), 2), (1, (285, 130), (240, 131), 2), (2, (285, 130), (240, 131), 1)):
        c = cam(rec=record(a=a, b=b, turn=4), settings={0: s})
        assert c.phys(WISH)[0] & 3 == want, (s, a, b)


def settings_while_on():
    c = cam(rec=record())
    w = c.areas[-1][2] - c.areas[-1][0]
    c.open_menu(); c.pick(NAME, "Focus area"); c.close_menu(); live(c, 300)
    assert c.phys(WISH)[0] & 8 and c.areas[-1][2] - c.areas[-1][0] < w and on_eye(c, (240, 130))
    c.open_menu(); c.pick(NAME, "Eye"); c.close_menu(); c.open_menu(); c.pick(NAME, "Eye"); c.close_menu(); live(c, 300)
    assert c.value(NAME, 0) == 2 and on_eye(c, (285, 130)), c.areas[-1]
    c.open_menu(); c.pick(NAME, "Eye box"); c.close_menu(); live(c, 500)
    assert not boxes(c)


def the_box():
    c = cam(rec=record(), start=4500)
    x, y, w, h = boxes(c)
    assert abs(x + w / 2 - 240) <= 3 and abs(y + h / 2 - 190) <= 3 and w == h == 24, (x, y, w, h)          # the picture stands at y 60 on the screen
    face(c, record(box=(300, 80, 420, 220), a=(340, 150), b=(385, 150))); live(c, 400)
    x, y, w, h = boxes(c)
    assert abs(x + w / 2 - 340) <= 3 and abs(y + h / 2 - 210) <= 3
    face(c, record(box=(0, 0, 120, 140), a=(2, 3), b=None)); live(c, 900)
    x, y, w, h = boxes(c)
    assert x == 0 and y == 60, (x, y)
    face(c, None); live(c, 700)
    assert not boxes(c)
    face(c, record()); live(c, 600)
    assert boxes(c)
    c.runs = False; live(c, 600)                                       # Sony no longer aims (manual focus ...): no box, although the eye is there
    assert not boxes(c), "the box lies"
    n = c.frames
    c.runs = True; live(c, 200)
    for i in range(60):
        face(c, record(box=(100 + 4 * i, 80, 220 + 4 * i, 220), a=(140 + 4 * i, 130), b=(185 + 4 * i, 130))); live(c, 30)
    assert c.frames - n < 45, f"{c.frames - n} repaints in 2 s"


def the_box_with_open_gate():
    """The Open Gate mod can show its 3:2 video in Sony's window for photos: from row 26, or at the top."""
    for top, y0 in ((False, 26), (True, 0)):
        c = cam(auto=False, rec=record())
        c.poke(0x03E0D798, bytes.fromhex("600cd20f")); c.poke(0x03E0D7A0, bytes.fromhex("600cb00f"))
        c.poke(0x03D7B22A, bytes.fromhex("4368012b05d006d3022b0ed1"))
        if top:
            c.poke(0x03A6E928, bytes.fromhex("012b12d03ae0122171f706f3"))
        c.pick(NAME, "Mod Status"); c.close_menu(); live(c, 4500)
        x, y, w, h = boxes(c)
        assert abs(x + w / 2 - 240) <= 3 and abs(y + h / 2 - (y0 + 130 * 428 / 360)) <= 3, (top, x, y, w, h)


def core_does_not_take_it():
    """The core never runs our code (caches, or manual focus): it says so once, shows no box, and OFF is clean."""
    c = cam(rec=record(), core=False, start=300)
    said_it = 0
    for _ in range(300):
        live(c, 30)
        said_it += said(c).startswith("EYE EYE SEEN BUT NOT USED")
    assert said_it and not boxes(c) and len([x for x in c.log(LOG) if x.startswith("ve_eye_seen_not_used")]) == 1, c.log(LOG)
    finish(c)


def photo_mode():
    c = cam(movie=False, rec=record())
    assert c.phys(WISH) == bytes(4) and not boxes(c)
    c.poke(PATH, struct.pack("<I", 8)); live(c, 500)
    assert on_eye(c, (240, 130))
    c.poke(PATH, struct.pack("<I", 2)); live(c, 200)
    assert c.phys(WISH) == bytes(4)


def power_switch():
    """The core starts anew: its data are Sony's again, or all of its memory is."""
    c = cam(rec=record())
    c.poke(WISH, bytes(8)); live(c, 200)
    assert on_eye(c, (240, 130))
    c.poke(HOOK, OLD); c.poke(CAVE, bytes(256)); live(c, 1200)
    assert c.phys(HOOK) == JUMP and on_eye(c, (240, 130))
    finish(c)


def not_while_recording():
    c = cam(rec=record(), start=0)
    c.poke(PATH, struct.pack("<I", 9)); c.poke(REC, b"\1")
    c.poke(HOOK, OLD); live(c, 1500)
    assert c.phys(HOOK) == OLD, "changed Sony's code in a recording"
    c.poke(PATH, struct.pack("<I", 8)); c.poke(REC, b"\0"); live(c, 1500)
    assert c.phys(HOOK) == JUMP


def somebody_else_in_the_core():
    c = cam(rec=record())
    c.poke(HOOK, b"\1\2\3\4"); live(c, 1000)
    assert c.phys(HOOK) == b"\1\2\3\4" and c.phys(WISH) == bytes(4) and any(x.startswith("ve_core_changed") for x in c.log(LOG))
    c.open_menu(); off(c)
    assert c.phys(HOOK) == b"\1\2\3\4"


def order_of_the_writes():
    """The jump only after the code stands there; the jump back only after the wish is gone; the jump always as one whole word."""
    c = cam(auto=False, rec=record())
    seen = []

    def wrote(u, access, at, size, value, _):
        for m, (n, pa) in c.maps.items():
            if pa and m <= at < m + n and pa + at - m in range(0x035C6000, 0x04800000):
                seen.append((pa + at - m, size, value & 0xFFFFFFFF, c.phys(CAVE, len(CORE)) == CORE, c.now))
        u.reg_write(CPSR, u.reg_read(CPSR) & ~0x0600FC00)              # Unicorn 2.1.4 loses track of IT blocks here
    c.u.hook_add(uc.UC_HOOK_MEM_WRITE, wrote)
    c.pick(NAME, "Mod Status"); c.close_menu(); live(c, 1500)
    c.open_menu(); off(c)
    j = [s for s in seen if HOOK <= s[0] < HOOK + 4]
    assert [s[:3] for s in j] == [(HOOK, 4, struct.unpack("<I", JUMP)[0]), (HOOK, 4, struct.unpack("<I", OLD)[0])], j
    assert j[0][3] and j[0][4] - max(s[4] for s in seen if CAVE <= s[0] < WISH) >= 60
    assert not [s for s in seen if CAVE <= s[0] < WISH and s[4] > j[0][4]], "our code was touched while in use"
    assert not {s[0] for s in seen} - set(range(CAVE, CAVE + len(CORE))) - {HOOK, WISH, MARK}, {hex(s[0]) for s in seen}
    last = [s for s in seen if s[0] == WISH and s[4] <= j[1][4]][-1]
    assert last[2] == 0 and j[1][4] - last[4] >= 60


def off_at_any_moment():
    for rec, path in ((record(), 8), (None, 8), (record(), 2), (record(a=None), 9)):
        c = cam(rec=rec, start=0)
        c.poke(PATH, struct.pack("<I", path))
        live(c, 700)
        finish(c)


def apart_from_the_system_table():
    """Sony's driver saves and restores 0x344 bytes from 0x035c60d8 (liro suspend/resume): our code lies behind them, before the header's end."""
    assert 0x035C60D8 + 0x344 <= CAVE and CAVE + 256 <= 0x035C68D8
    c = cam(auto=False, rec=record())
    c.poke(0x035C60D8, bytes(range(1, 210)) * 4)                       # as in the running camera: filled
    before = c.phys(0x035C6000, CAVE - 0x035C6000)
    c.pick(NAME, "Mod Status"); c.close_menu(); live(c, 1500)
    assert c.phys(HOOK) == JUMP and on_eye(c, (240, 130))
    finish(c)
    assert c.phys(0x035C6000, CAVE - 0x035C6000) == before


def another_camera():
    RAM[TABLE - RAM_LO:TABLE - RAM_LO + 256] = table()                 # filled at the camera's start
    assert refuses_another_camera(MODFILE, ()) > 10


def left_by_the_first_build():
    """The camera saved the first build's wish in Sony's table (0x4X): the mod works, writes it down and does not touch it."""
    c = cam(rec=record(), byte=0x45)
    assert on_eye(c, (240, 130)) and "ve_tuning_byte 00000045" in c.log(LOG), c.log(LOG)
    finish(c)


def strange_faces():
    """Nonsense in the record: no crash, no wild box, no wish outside its bits."""
    rnd, c = random.Random(5), cam(rec=record())
    c.runs = False
    for i in range(400):
        r = bytearray(record(**some_face(rnd)))
        for _ in range(rnd.randrange(1, 5)):
            struct.pack_into("<I", r, 4 * rnd.randrange(27), rnd.choice([0, 1, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, rnd.getrandbits(32)]))
        c.poke(FACE + 4, r); c.poke(FACE + 0xDC, struct.pack("<I", rnd.choice([0, 0, 1, 7])))
        c.go(20)
        if rnd.random() < .5:
            c.poke(MARK, struct.pack("<I", rnd.choice([1, 2])))
        assert struct.unpack("<I", c.phys(WISH))[0] in (0, 1, 2) and c.phys(TABLE, 256) == c.sony_table
        assert all(0 <= q[0] <= 640 and 0 <= q[1] <= 480 and q[0] + q[2] <= 640 and q[1] + q[3] <= 480 for q, _ in c.rects), c.rects
    quiet(c)


TESTS = [v for k, v in list(globals().items()) if type(v) is type(page) and v.__module__ == __name__ and not v.__code__.co_argcount and k not in ("ram_copy", "_jump")]


def one(name):
    import traceback
    try:
        globals()[name]()
        return name, ""
    except Exception as e:  # noqa: BLE001
        return name, f"{type(e).__name__} {str(e)[:500]} {[f'{x.name}:{x.lineno}' for x in traceback.extract_tb(e.__traceback__)][-4:]}"


if __name__ == "__main__":
    import multiprocessing
    names = sys.argv[1:] or [t.__name__ for t in TESTS]
    with multiprocessing.get_context("spawn").Pool(int(os.environ.get("JOBS", 2))) as p:
        bad = 0
        for name, err in p.imap_unordered(one, names):
            bad += bool(err)
            print("FAIL" if err else "ok  ", name, err, flush=True)
    print("FAILED" if bad else "OK", len(names), "tests,", bad, "failed")
    sys.exit(bad > 0)
