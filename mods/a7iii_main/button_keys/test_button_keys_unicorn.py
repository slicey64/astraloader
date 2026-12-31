#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Tests of ButtonC1.mod, ButtonC2.mod, ButtonC3.mod and ButtonTrash.mod in a simulated camera (camera_sim.py): the built files,
the real loader, the real mods of the master pack and Sony's real libraries, in Unicorn.

  test_button_keys_unicorn.py            everything
  test_button_keys_unicorn.py 1 ... 5    a fifth of it (each under a minute; they may run at the same time)
  test_button_keys_unicorn.py NAME ...   single tests
  test_button_keys_unicorn.py --faults   breaks the source in many places, one at a time: the tests must notice every one

What this cannot show: the picture itself, the feel of the real buttons, and Sony's code that is played by camera_sim.py.
"""
import concurrent.futures
import os
import pathlib
import re
import struct
import subprocess
import sys
import tempfile
import time

from camera_sim import *

ALL = {n: Mod(b) for n, b in PACKED.items() if n.endswith(".mod") and n[:-4] not in BUTTONS}      # the pack may hold the buttons too
FILE = {m.name: n for n, m in ALL.items()}
LINES = [t for _, _, o in next(iter(BUTTONS.values())).items for t in o]
KEY = {"ButtonC1": (C1A, C1B), "ButtonC2": C2, "ButtonC3": C3, "ButtonTrash": TRASH}
TAG = {"ButtonC1": "C1", "ButtonC2": "C2", "ButtonC3": "C3", "ButtonTrash": "TRASH"}
SONY = {"ButtonC1": "C1", "ButtonC2": "C2", "ButtonC3": "C3", "ButtonTrash": "C4"}
NAME = {f: m.name for f, m in BUTTONS.items()}
FAVOURITES = [16, 21, 14, 19, 22, 23, 52, 53, 46, 26, 43, 30]
FS, RL = "Film Sims 3D", "Recipe Lab"
DRIVEN = {f + ".mod" for f in ("FilmSims3D", "RecipeLab", "ArriCurves", "SLog3Ext", "FalseColor", "CinemaHUD", "FocusLab", "ShotLab", "PreCapture", "MultiShot",
                               "FrameLab", "ExpoLab")}                     # the mods that a button drives or asks about
FS_MOD, RL_MOD = ALL["FilmSims3D.mod"], ALL["RecipeLab.mod"]
TESTS = []


def test(part):
    def add(f):
        TESTS.append((part, f))
        return f
    return add


# ---------------- helpers ----------------
def boot(buttons=None, on=(), values=None, movie=False, core=None, only=None, change=None, settle=1200, **k):
    """A camera with the mods of the pack and these buttons {file: line}, after the first MENU press. on: mods that are switched
    on by the loader then. values: {mod name: {item: option}}. only: these files instead of DRIVEN. change: {file: bytes}."""
    mods = {}
    for n, m in ALL.items():
        if n not in (DRIVEN if only is None else only):
            continue
        m = Mod((change or {}).get(n, m.raw)).setup(auto=m.name in on)
        for i, v in (values or {}).get(m.name, {}).items():
            m.raw[m.smnu + 12 + 136 * i + 1] = v
        mods[n] = m.seal() if m.smnu > 0 else bytes(m.raw)
    for f, line in (buttons or {}).items():
        m = Mod((change or {}).get(f + ".mod", BUTTONS[f].raw))
        mods[f + ".mod"] = m.raw if line is None else m.setup(choice=LINES.index(line), auto=True).raw
    c = Cam(mods, core=core, movie=movie, **k)
    c.open_menu()
    c.close_menu()
    return c.go(settle)


def screen(c):
    """The message as it is right now (nothing is redrawn: a message that has ended must be gone from the last redraw)."""
    return read_box(c)


def press(c, b="ButtonC1", ms=80, after=200):
    c.key(KEY[b], 1)
    c.go(ms)
    c.key(KEY[b], 0)
    c.go(after)
    return screen(c)


def hold(c, b="ButtonC1"): return press(c, b, ms=700)


def wait(c, ms=3200):
    """The last message is gone."""
    c.go(ms)
    assert screen(c) == "", screen(c)
    return c


FIELDS = {}
at = 0
for kind, rest in re.findall(r"^    (uint8_t|uint32_t|char) +([^;]+);", re.search(r"struct bk_state \{(.*?)\n\};", SRC, re.S)[1], re.M):
    for f in rest.split(","):
        f, _, n = f.strip().partition("[")
        n = {"": 1, "8": 8, "K_N": 5, "2": 128}[n.split("]")[0]]
        FIELDS[f] = (at, n, kind)
        at += n * (4 if kind == "uint32_t" else 1)


def state(c, field, b="ButtonC1"):
    at, _, kind = FIELDS[field]
    return (c.r32 if kind == "uint32_t" else c.r8)(c.bss(NAME[b]) + at)


def lab_page(c):
    hub = c.r32(GE + 0x22C) & ~0xFFF
    return c.r32(hub + 8 + 28) & ~0xFFF if hub else 0


def places(c):
    """What stands in the table of the four buttons."""
    p = lab_page(c)
    return [c.r32(p + 0x904 + 4 * i) for i in range(9)] if p else [0] * 9


def sony_key(c, ident, **regs):
    """A key as Sony posts it: a real event through the real EventManager::push with every hook in it."""
    ev = c.new(16)
    c.call(OBJ + 0x8629DC, ev, ident, 4, 1, **regs)
    c.call(OBJ + 0x863F88, MGR, ev, 1, **regs)


def quiet(c, allow=()):
    """Nothing that a camera would not have allowed, and no mod left with its own arrow keys on."""
    odd = [x for x in c.odd if not x.startswith(tuple(allow))]
    assert not odd, odd[:5]
    for name in (FS, RL):
        try:
            if c.on(name) and c.armed_by_us:
                assert c.words(name, 3)[1] == 0, f"{name} is left armed"
        except AssertionError as e:
            if "is not loaded" not in str(e):
                raise
    return c


Cam.armed_by_us = False

SHM = 0x04860000


def live_look(c):
    """What the camera core is given: 0 = Sony's picture, else the active bank without its running number."""
    magic, _, mode, bank = struct.unpack("<4I", c.phys(SHM, 16))
    if magic != 0x5A50434C or mode != 1:
        return 0
    return c.phys(SHM + BANKS + bank * BANK, BANK)[4:]


BANK = 4 + 4 + 4 + 18 * 2 + 16 * 2 + 4 + 405 * 4 + 2 * 218 + 64            # struct zvp_color_bank
BANKS = 0
_ref = {}


def reference():
    """Every look and recipe as the author's own arrow keys give them, on a camera without our mods."""
    global BANKS
    if _ref:
        return _ref
    c = boot(on=(FS,), settle=300)
    blob = FS_MOD.code[0x2E92:]
    lut = lambda n: blob[24 + (n - 1) * 2604 + 192:][:1620]
    kit = c.phys(SHM, 0x4000)
    bank = struct.unpack("<4I", kit[:16])[3]
    BANKS = kit.index(lut(16)) - (4 + 4 + 4 + 36 + 32 + 4) - bank * BANK
    looks = {}
    for n in list(range(16, 57)) + [0] + list(range(1, 16)):
        assert c.words(FS, 5)[4] == n
        looks[n] = live_look(c)
        assert n == 0 and looks[n] == 0 or looks[n] and looks[n][80:80 + 1620] == lut(n), n
        sony_key(c, RIGHT)
    assert len({v for v in looks.values()}) >= 55, "the looks differ"
    c = boot(on=(RL,), settle=300)
    recipes, n = {11: c.requests[-4:]}, 11
    for _ in range(76):
        c.requests.clear()
        sony_key(c, RIGHT)
        n = (n + 1) % 77
        assert c.words(RL, 5)[4] == n
        recipes[n] = list(c.requests)
    _ref.update(looks=looks, recipes=recipes,
                look_names=[""] + [blob[24 + i * 2604 + 32:][:32].split(b"\0")[0].decode() for i in range(56)],
                recipe_names=[RL_MOD.code[0x1748 + 48 * i + 12:][:36].split(b"\0")[0].decode() for i in range(77)])
    return _ref


def shown_name(text):
    """How a look or recipe name is written on the screen."""
    return re.sub(r"([a-z])([A-Z])", r"\1 \2", text.replace("_", " ")).upper().replace("&", "+")


# ================ the files, the MODS page, looks and recipes ================
@test(1)
def files():
    for f, m in BUTTONS.items():
        r = m.raw
        assert m.version == 2 and m.hooks == 0 and m.bss == 512 and m.name == {"ButtonTrash": "Button Trash"}.get(f, "Button " + f[-2:])
        assert m.flags & 0x24 == 0x24 and not m.flags & ~0x24 and m.fnv == fnv(m.code), hex(m.flags)
        assert m.menu_flags == 3 and struct.unpack_from("<I", r, len(r) - 4)[0] == fnv(r[m.smnu:-4])
        assert [len(o) for _, _, o in m.items] == [6, 6, 4] and all(d == 0 for _, d, _ in m.items) and m.bss_off == 0
        assert all(len(t) <= 17 for _, _, o in m.items for t in o) and all(len(t) <= 23 for t, _, _ in m.items)
        assert r.count(b"BKF1") == 1 and m.code.index(b"BKF1") % 4 == 0
        block = m.code[m.code.index(b"BKF1"):][:28]
        assert block == b"BKF1" + bytes([12, 1, 0, 0]) + bytes(FAVOURITES) + bytes(8)
        assert m.on == m.off and m.on & 1
    sha = lambda b: hashlib.sha256(b).hexdigest()[:8]
    return (f"4 files, 16 lines, favourites {' '.join(map(str, FAVOURITES))}; with core.bin {sha(CORE_BIN.read_bytes())}, "
            f"Film Sims 3D {sha(PACKED['FilmSims3D.mod'])}, Recipe Lab {sha(PACKED['RecipeLab.mod'])}, pack {sha(PACK.read_bytes())}")


@test(1)
def mods_page():
    c = boot({f: None for f in BUTTONS}, only=ALL, settle=100)
    assert not c.threads and not lab_page(c)
    for f in BUTTONS:
        assert c.state(NAME[f]) == "OFF" and c.value(NAME[f]) == 0
    c.pick("Button C2")
    rows = [c.rows(p) for p in range(len(c.pages()))]
    assert [t for p in rows for t, _ in p] == ["< Back"] + LINES and [len(p) for p in rows] == [6, 6, 5], rows
    assert [v for p in rows for _, v in p if v] == ["ON"] and rows[0][1] == ("Off", "ON"), rows
    c.enter(*c.find_row("False Color"))                                    # on, stored, and the menu is told to close
    assert c.state("Button C2") == "ON" and c.value("Button C2") == LINES.index("False Color") and c.posted_menu == 1
    c.go(600)
    assert not c.menu_open and screen(c) == "C2 IS NOW: FALSE COLOR", screen(c)
    c.pick("Button C2", "Shot Lab mode")                                   # another line, on the third page
    assert c.value("Button C2") == LINES.index("Shot Lab mode") and c.state("Button C2") == "ON"
    c.go(600)
    assert screen(c) == "C2 IS NOW: SHOT LAB MODE", screen(c)
    c.open_menu()
    c.enter(*c.find_row("Button C2"))
    assert [t for p in range(3) for t, v in c.rows(p) if v] == ["Shot Lab mode"]
    c.enter(*c.find_row("Off"))
    c.go(300)
    assert c.state("Button C2") == "OFF" and c.value("Button C2") == 0 and not any(t.alive for t in c.threads) and places(c) == [0] * 9
    c.go(300)
    c.events.clear()
    assert press(c, "ButtonC2") == "" and not c.events
    quiet(c)
    return "3 pages, pick = on and back to the live view, Off = off"


@test(1)
def on_right_after_loading():
    """The setup app's way: flag 8, a start value, own favourites; both checksums done again."""
    for f in BUTTONS:
        m = Mod(BUTTONS[f].raw).setup(favourites=[52, 1, 30])
        c = boot({f: "Favourite looks"}, change={f + ".mod": m.raw}, settle=10)
        assert c.state(NAME[f]) == "ON" and c.value(NAME[f]) == 1 and any("auto_on" in x for x in c.log("mod_loader"))
        c.go(900)
        assert screen(c) == f"{TAG[f]} IS NOW: FAVOURITE LOOKS", screen(c)
        assert [press(c, f) for _ in range(4)] == [f"{TAG[f]} FAVOURITE {n}/3: {t}" for n, t in ((1, "VISION"), (2, "M2 ST"), (3, "GR HARD MONO"), (1, "VISION"))]
        c.open_menu().close_menu()                                         # the next MENU press starts nothing again
        assert len(c.threads) == 1 + sum(t.name != NAME[f] for t in c.threads)
        c.pick(NAME[f], "Off")
        c.open_menu().close_menu()
        assert c.state(NAME[f]) == "OFF", "OFF stays off"
    c = boot({"ButtonC1": "Off"})                                          # the flag without a choice
    assert c.state("Button C1") == "ON" and screen(c) == "C1 CHOOSE WHAT IT DOES IN MODS", screen(c)
    m = Mod(BUTTONS["ButtonC1"].raw).setup(choice=2)                       # a choice without the flag: nothing runs
    c = boot({"ButtonC1": None}, change={"ButtonC1.mod": m.raw})
    assert c.state("Button C1") == "OFF" and c.value("Button C1") == 2 and not c.threads and press(c) == ""
    c.pick("Button C1")
    assert [t for p in range(3) for t, v in c.rows(p) if v] == ["Off"], [c.rows(p) for p in range(3)]
    bad = bytearray(m.raw)                                                 # a favourite changed without the checksum: the loader says no
    bad[bad.index(b"BKF1") + 8] = 1
    c = boot({"ButtonC1": None}, change={"ButtonC1.mod": bytes(bad)}, settle=50)
    c.pick("Button C1", "Film look next")
    assert c.state("Button C1") == "ERR" and not c.threads
    return "all four; flag without choice, choice without flag, wrong checksum"


@test(1)
def favourite_looks():
    ref = reference()
    c = boot({"ButtonC1": "Favourite looks"})
    c.armed_by_us = True
    assert c.state(FS) == "OFF"
    want = lambda k: f"C1 FAVOURITE {k + 1}/12: {shown_name(ref['look_names'][FAVOURITES[k]])}"
    for k in list(range(12)) + [0, 1]:
        got = press(c)
        assert got == want(k) and live_look(c) == ref["looks"][FAVOURITES[k]] and c.words(FS, 5)[4] == FAVOURITES[k], (got, want(k))
        quiet(c)
    assert hold(c) == "C1 LOOK: OFF" and live_look(c) == 0 and c.on(FS)
    assert press(c) == want(1) and live_look(c) == ref["looks"][21]        # on again as it was
    hold(c)
    assert hold(c) == want(1) and live_look(c) == ref["looks"][21]
    c.call(c.base(FS) + 0x301, _event(c, RIGHT))                           # not armed: its own key does nothing
    assert c.words(FS, 5)[4] == 21
    quiet(wait(c))
    for block, says in ((b"BKF1" + bytes([0, 1, 0, 0]) + bytes(20), "C1 NO FAVOURITE LOOKS SET"),
                        (b"BKF1" + bytes([3, 1, 0, 0]) + bytes([0, 99, 57]) + bytes(17), "C1 NO FAVOURITE LOOKS SET"),
                        (b"BKF1" + bytes([13, 1, 0, 0]) + bytes([5] * 12) + bytes(8), "C1 NO FAVOURITE LOOKS SET"),
                        (b"BKF1" + bytes([2, 2, 0, 0]) + bytes([5] * 12) + bytes(8), "C1 NO FAVOURITE LOOKS SET"),
                        (b"BKF1" + bytes([4, 1, 0, 0]) + bytes([0, 7, 99, 7]) + bytes(16), "C1 FAVOURITE 2/4: M2 FL2")):
        m = Mod(BUTTONS["ButtonC1"].raw).setup(block=block)
        c = boot({"ButtonC1": "Favourite looks"}, change={"ButtonC1.mod": m.raw})
        assert press(c) == says, screen(c)
        assert c.state(FS) == ("OFF" if "NO" in says else "ON")
    assert [press(c) for _ in range(3)] == ["C1 FAVOURITE 4/4: M2 FL2", "C1 FAVOURITE 2/4: M2 FL2", "C1 FAVOURITE 4/4: M2 FL2"], "the same look twice does not trap it"
    return "12 in turn, off and back, five other lists"


def _event(c, ident):
    ev = c.new(16)
    c.call(OBJ + 0x8629DC, ev, ident, 4, 1)
    return ev


@test(1)
def film_looks():
    """All 56, forwards and backwards: what the camera core gets is byte for byte what the author's arrow keys give."""
    ref = reference()
    c = boot({"ButtonC1": "Film look next", "ButtonC2": "Film look back"}, settle=3400)
    c.armed_by_us = True
    say = lambda t, n: f"{t} LOOK {n}/56: {shown_name(ref['look_names'][n])}"
    n = 16
    for i in range(58):
        got = press(c, after=100)
        assert got == say("C1", n) and live_look(c) == ref["looks"][n], (got, n)
        n = n % 56 + 1
    n = (n - 2) % 56 + 1
    for i in range(20):
        n = n - 1 or 56
        got = press(c, "ButtonC2", after=100)
        assert got == say("C2", n) and live_look(c) == ref["looks"][n], (got, n)
    assert hold(c, "ButtonC2") == "C2 LOOK: OFF" and live_look(c) == 0
    assert press(c) == say("C1", n)                                        # both buttons know the last one
    quiet(wait(c))
    return "56 looks, both ways, no step through Sony's picture"


@test(1)
def picked_by_hand():
    """Film Sims 3D and Recipe Lab picked on the MODS page keep their own arrow keys, as always. A press of our button takes them back."""
    for mod, line, first, name in ((FS, "Film look next", 16, "LOOK"), (RL, "Recipe next", 11, "RECIPE")):
        c = boot({"ButtonC1": line}, settle=5000)
        c.pick(mod)
        c.go(1000)
        assert c.words(mod, 5)[1:5:3] == (1, first) and not c.menu_open, (mod, c.words(mod, 5), c.menu_open)
        c.events.clear()
        sony_key(c, RIGHT), sony_key(c, RIGHT_UP)
        assert c.words(mod, 5)[4] == first + 1 and not c.events
        assert press(c).startswith(f"C1 {name} {first + 2}/") and c.words(mod, 5)[1:5:3] == (0, first + 2), (mod, screen(c))
        c.events.clear()
        sony_key(c, RIGHT), sony_key(c, RIGHT_UP)
        assert c.words(mod, 5)[4] == first + 2 and c.events == [RIGHT, RIGHT_UP]
        quiet(wait(c))
    return "their arrow keys until our first press"


@test(1)
def recipes():
    ref = reference()
    c = boot({"ButtonC1": "Recipe next", "ButtonC2": "Recipe brand"}, settle=100)
    said = {screen(c.go(100)) for _ in range(80)} - {""}                   # a recipe writes the owner's settings: said before the first one
    assert said == {f"C{i} IS NOW: RECIPE {t} (CHANGES COLOUR SETTINGS)" for i, t in ((1, "NEXT"), (2, "BRAND"))} and not c.requests, said
    c.armed_by_us = True
    say = lambda t, n: f"{t} RECIPE {n}/76: {shown_name(ref['recipe_names'][n])}"
    n, longest = 11, 0
    for i in range(78):
        c.requests.clear()
        got = press(c, after=100)
        full = say("C1", n)
        assert got and full.startswith(got) and (got == full or len(got) >= 45), (got, full)
        assert c.requests[-4:] == ref["recipes"][n] and c.words(RL, 5)[4] == n, (n, c.requests, ref["recipes"][n])
        longest = max(longest, len(got))
        n = n % 76 + 1
        quiet(c)
    starts, now = [0, 8, 24, 29, 43, 47, 55, 59, 60, 65, 69, 72], c.words(RL, 5)[4]
    for i in range(14):
        now = next((s for s in starts if s > now), 1)
        assert press(c, "ButtonC2", after=100).startswith(say("C2", now)[:40]) and c.words(RL, 5)[4] == now, (screen(c), now)
    c.requests.clear()
    assert hold(c) == "C1 RECIPE OFF: FACTORY COLOURS" and c.requests[-4:] == ref["recipes"][0]
    assert press(c, "ButtonC2") == say("C2", now)
    assert RIGHT not in c.events and RIGHT_UP not in c.events, "no arrow key reaches Sony"
    assert c.r8(OBJ + 0x863F88) == 0xDF, "Recipe Lab is hooked in for real"
    quiet(wait(c))
    return f"76 recipes, 12 brands, longest line {longest} signs"


# ================ display tools, the other mods, who may do what ================
@test(1)
def false_color():
    names = [t.upper() for t in ALL["FalseColor.mod"].items[0][2]]
    for movie in (False, True):
        c = boot({"ButtonC3": "False Color"}, movie=movie)
        assert c.state("False Color") == "OFF"
        got = [press(c, "ButtonC3") for _ in range(4)]
        first = c.value("False Color") or 1
        assert got == [f"C3 FALSE COLOR: {t}" for t in (names[first], "OFF", names[first], "OFF")], got
        press(c, "ButtonC3")
        got = [hold(c, "ButtonC3") for _ in range(4)]
        assert got == [f"C3 FALSE COLOR: {names[(first - 1 + k) % 4 + 1]}" for k in range(1, 5)], got
        hold(c, "ButtonC3")
        k = first % 4 + 1
        assert press(c, "ButtonC3") == "C3 FALSE COLOR: OFF" and press(c, "ButtonC3") == f"C3 FALSE COLOR: {names[k]}", "the last palette comes back"
        assert c.on("False Color")
        quiet(c)
    c = boot({"ButtonC3": "False Color"}, on=("False Color",), values={"False Color": {0: 3}})
    got = [press(c, "ButtonC3") for _ in range(3)]
    assert got in (["C3 FALSE COLOR: OFF", "C3 FALSE COLOR: ATOMOS", "C3 FALSE COLOR: OFF"], ["C3 FALSE COLOR: ATOMOS", "C3 FALSE COLOR: OFF", "C3 FALSE COLOR: ATOMOS"]), got
    return "off/on, four palettes, photo and movie"


@test(1)
def guides_and_grid():
    names = "OFF|1:1|4:5|9:16|16:9 + 9:16|16:9 + 4:5|16:9 + 1:1|4:3|13:9|14:9|15:9|1.66:1|1.85:1|2.35:1".split("|")
    c = boot({"ButtonC1": "Guides", "ButtonC2": "Grid"}, movie=True, settle=3400)
    got = [press(c) for _ in range(15)]
    assert got == [f"C1 GUIDES: {names[k]}" for k in list(range(1, 14)) + [1, 2]], got
    assert hold(c) == "C1 GUIDES: OFF" and press(c) == "C1 GUIDES: 4:5" and press(c) == "C1 GUIDES: 9:16"
    was = press(c, "ButtonC2")
    assert was in ("C2 GRID: ON", "C2 GRID: OFF")
    got = [press(c, "ButtonC2"), hold(c, "ButtonC2"), press(c, "ButtonC2")]
    assert {got[0], was} == {"C2 GRID: ON", "C2 GRID: OFF"} and got[1] == was and got[2] == got[0], (was, got)
    c.set_movie(False)
    assert press(c) == "C1 GUIDES: MOVIE MODE ONLY" and press(c, "ButtonC2") == "C2 GRID: MOVIE MODE ONLY"
    quiet(c)
    return "13 guides, grid, photo mode says no"


@test(1)
def curves():
    c = boot({"ButtonC1": "Curve (S-Log3)"})
    assert [press(c), press(c), press(c), hold(c)] == ["C1 CURVE: ARRI CLASSIC", "C1 CURVE: S-CINETONE", "C1 CURVE: ARRI CLASSIC", "C1 ARRI CURVES: OFF"]
    assert c.state("Arri Curves") == "OFF" and press(c) == "C1 CURVE: ARRI CLASSIC" and c.on("Arri Curves")
    press(c)
    hold(c)
    assert hold(c) == "C1 CURVE: S-CINETONE" and c.value("Arri Curves") == 1
    quiet(c)
    c = boot({"ButtonC1": "Curve (S-Log3)"}, change={"ArriCurves.mod": (LAB / "dev/components/ArriCurves.mod").read_bytes()})
    assert [press(c), c.state("Arri Curves"), press(c), c.state("Arri Curves")] == ["C1 ARRI CURVES: ON", "ON", "C1 ARRI CURVES: OFF", "OFF"], screen(c)
    return "two curves, off and back; the author's one curve"


@test(3)
def switching_mods():
    done = []
    for line, name in (("Frame Lab", "Frame Lab"), ("Focus Lab", "Focus Lab"), ("Pre-Capture", "Pre-Capture"), ("Multi Shot", "Multi Shot")):
        c = boot({"ButtonC2": line})
        got = [press(c, "ButtonC2", after=400), c.state(name), press(c, "ButtonC2", after=400), c.state(name), hold(c, "ButtonC2"), c.state(name), hold(c, "ButtonC2"), c.state(name)]
        assert got == [f"C2 {name.upper()}: ON", "ON", f"C2 {name.upper()}: OFF", "OFF"] * 2, got
        assert not any(t.alive and t.name == name for t in c.threads)
        quiet(c, ("setting ", "syscall 240"))
        done.append(name)
    c = boot({"ButtonC2": "Expo Lab"})                                     # it finds no camera model in this simulation and refuses
    assert [press(c, "ButtonC2"), c.state("Expo Lab")] * 2 == ["C2 EXPO LAB DID NOT START: SEE MODS", "ERR"] * 2 and press(c, "ButtonC2").endswith("SEE MODS")
    for line in ("Pre-Capture", "Multi Shot"):
        c = boot({"ButtonC2": line}, movie=True)
        assert press(c, "ButtonC2") == f"C2 {line.upper()}: PHOTO MODE ONLY" and c.state(line) == "OFF"
        c = boot({"ButtonC2": line}, on=(line,))                           # switched off it can be in movie mode too
        c.set_movie(True)
        assert press(c, "ButtonC2", after=400) == f"C2 {line.upper()}: OFF" and c.state(line) == "OFF"
    return ", ".join(done) + "; Expo Lab's own refusal is told"


@test(3)
def shot_lab_modes():
    names = [t.upper() for t in ALL["ShotLab.mod"].items[0][2]]
    assert names[5] == "FOCUS PULL"
    c = boot({"ButtonC1": "Shot Lab mode"})
    assert [press(c) for _ in range(7)] == [f"C1 SHOT LAB: {names[k]}" for k in (0, 1, 2, 3, 4, 0, 1)]
    assert hold(c) == "C1 SHOT LAB: OFF" and c.state("Shot Lab") == "OFF" and press(c) == f"C1 SHOT LAB: {names[1]}"
    hold(c)
    c.set_movie(True)
    assert press(c) == "C1 SHOT LAB: FOCUS PULL" and c.value("Shot Lab") == 5 and press(c) == "C1 SHOT LAB: FOCUS PULL"
    assert hold(c) == "C1 SHOT LAB: OFF"
    c.set_movie(False)
    assert press(c) == f"C1 SHOT LAB: {names[0]}", "focus pull is nothing for photos"
    quiet(c)
    return "five modes for photos, focus pull for videos"


@test(3)
def one_colour_mod_at_a_time():
    look, recipe = "NOT NOW: A FILM LOOK IS ON", "NOT NOW: A RECIPE IS ON"
    for on, line, says in (((FS,), "Recipe next", look), ((FS,), "Recipe brand", look), ((FS,), "Curve (S-Log3)", look),
                           ((RL,), "Favourite looks", recipe), ((RL,), "Film look next", recipe), ((RL,), "Film look back", recipe), ((RL,), "Curve (S-Log3)", recipe),
                           (("Arri Curves",), "Film look next", "NOT NOW: ARRI CURVES IS ON"), (("Arri Curves",), "Recipe next", "NOT NOW: ARRI CURVES IS ON"),
                           (("S-Log3 Ext",), "Film look next", "NOT NOW: S-LOG3 EXT IS ON"), (("S-Log3 Ext",), "Recipe next", "NOT NOW: S-LOG3 EXT IS ON"),
                           (("S-Log3 Ext",), "Curve (S-Log3)", "NOT NOW: S-LOG3 EXT IS ON")):
        c = boot({"ButtonC1": line}, on=on)
        assert c.on(on[0]), on
        before, asked = live_look(c), len(c.requests)
        states = {n: c.state(n) for n in (FS, RL, "Arri Curves", "S-Log3 Ext")}
        assert press(c) == "C1 " + says and hold(c) == "C1 " + says, (on, line, screen(c))
        assert states == {n: c.state(n) for n in states} and live_look(c) == before and len(c.requests) == asked, (on, line)
    c = boot({"ButtonC1": "Film look next", "ButtonC2": "Recipe next", "ButtonC3": "Curve (S-Log3)"}, settle=5000)
    assert "LOOK 16" in press(c) and press(c, "ButtonC2") == "C2 " + look
    assert hold(c) == "C1 LOOK: OFF" and "RECIPE 11" in press(c, "ButtonC2") and press(c) == "C1 " + recipe      # off = the other may
    assert hold(c, "ButtonC2") == "C2 RECIPE OFF: FACTORY COLOURS" and "CURVE" in press(c, "ButtonC3") and press(c) == "C1 NOT NOW: ARRI CURVES IS ON"
    assert hold(c, "ButtonC3") == "C3 ARRI CURVES: OFF" and "LOOK 16" in press(c)
    return "12 pairs"


@test(3)
def another_mod_has_the_button():
    """Focus Lab polls a Go and a Step button, Shot Lab uses the trash button in movie mode."""
    labels = ALL["FocusLab.mod"].items
    go, step = (next(i for i, (t, _, _) in enumerate(labels) if t == n) for n in ("Go button", "Step button"))
    for f, opt in (("ButtonC1", "C1"), ("ButtonC2", "C2"), ("ButtonC3", "C3"), ("ButtonTrash", "Trash")):
        for item in (go, step):
            other = go + step - item
            c = boot({f: "Film look next"}, on=("Focus Lab",), values={"Focus Lab": {item: labels[item][2].index(opt), other: 0}}, settle=600, threads=("Button",))
            assert c.on("Focus Lab") and screen(c) == f"{TAG[f]} IS USED BY FOCUS LAB", screen(c)
            wait(c)
            assert press(c, f) == "" and hold(c, f) == "" and c.state(FS) == "OFF", "said once, then quiet"
            r = c.rec("Focus Lab")
            c.w8(r + 0x1F8 + item, 0)                                      # the user gives the button back
            assert "LOOK 16/56" in press(c, f), screen(c)
            c.w8(r + 0x1F8 + item, labels[item][2].index(opt))
            wait(c)
            assert press(c, f) == f"{TAG[f]} IS USED BY FOCUS LAB" and c.words(FS, 5)[4] == 16
    c = boot({"ButtonC1": "Film look next"}, on=("Focus Lab",), values={"Focus Lab": {go: 2, step: 3}})
    assert "LOOK 16/56" in press(c), "other buttons are no clash"
    c = boot({"ButtonC1": "Film look next"}, values={"Focus Lab": {go: 1, step: 1}})
    assert "LOOK 16/56" in press(c), "Focus Lab is OFF"
    for movie, mode, clash in ((True, 5, True), (False, 5, False), (True, 0, False)):
        c = boot({"ButtonTrash": "False Color", "ButtonC1": "False Color"}, on=("Shot Lab",), values={"Shot Lab": {0: mode}}, movie=movie, settle=5000)
        assert c.on("Shot Lab")
        got = press(c, "ButtonTrash")
        assert (got == "") == clash and (clash or "FALSE COLOR" in got), (movie, mode, got)
        assert "FALSE COLOR" in press(c)                                   # only the trash button is taken
    c = boot({"ButtonTrash": "False Color"}, on=("Shot Lab",), values={"Shot Lab": {0: 5}}, movie=True, settle=600)
    assert screen(c) == "TRASH IS USED BY SHOT LAB", screen(c)
    return "Go and Step on all four; focus pull and Trash"


@test(4)
def one_lens_mod_at_a_time():
    for line, name, other in (("Shot Lab mode", "Shot Lab", "Pre-Capture"), ("Shot Lab mode", "Shot Lab", "Multi Shot"), ("Pre-Capture", "Pre-Capture", "Shot Lab"),
                              ("Pre-Capture", "Pre-Capture", "Multi Shot"), ("Multi Shot", "Multi Shot", "Shot Lab"), ("Multi Shot", "Multi Shot", "Pre-Capture")):
        c = boot({"ButtonC1": line}, on=(other,))
        assert c.on(other), other
        assert press(c) == f"C1 NOT NOW: {other.upper()} IS ON" and c.state(name) == "OFF", screen(c)
    for who, text in ((1, "SHOT LAB"), (2, "FOCUS LAB"), (3, "MULTI SHOT"), (4, "PRE-CAPTURE")):      # one of them is at work right now
        for line, busy in (("Film look next", 1), ("Recipe next", 1), ("Curve (S-Log3)", 1), ("Shot Lab mode", 1), ("Focus Lab", 1), ("Pre-Capture", 1), ("Multi Shot", 1),
                           ("False Color", 0), ("Frame Lab", 0)):
            if who != 2 and line != "Film look next":
                continue
            c = boot({"ButtonC1": line})
            c.w32(lab_page(c) + 0x800, who)
            got = press(c)
            assert (got == f"C1 NOT NOW: {text} IS RUNNING") == bool(busy), (who, line, got)
            assert not busy or not any(t.alive and not t.name.startswith("Button") for t in c.threads)
    return "6 pairs; nothing moves while a series runs"


# ================ when it must not act, switching off, broken cameras ================
@test(4)
def nothing_over_the_live_view():
    """A menu, playback, a warning, the Fn menu ...: a press does nothing at all, not even a message."""
    c = boot({"ButtonC1": "False Color", "ButtonTrash": "Film look next"}, settle=5000)
    for bits, at in ((2, 0), (0x10, 0), (0x20000000, 0), (0x4000, 0), (0x08000000, 0), (0x00800000, 0), (0x00100000, 0), (0x00400000, 0), (1, 0x11), (1, 0x20), (1, 0x23)):
        c.over(bits, at)
        c.go(300)
        c.events.clear()
        press(c), hold(c), press(c, "ButtonTrash"), hold(c, "ButtonTrash")
        assert not c.events and c.state("False Color") == "OFF" and c.state(FS) == "OFF", hex(bits)
        c.key(KEY["ButtonC1"], 1)                                          # still held when the live view comes back
        c.go(300)
        c.over(0)
        c.go(1000)
        c.key(KEY["ButtonC1"], 0)
        c.go(300)
        assert not c.events and c.state("False Color") == "OFF", hex(bits)
    c.key(KEY["ButtonC1"], 1)                                              # something opens during the press
    c.go(100)
    c.over(2)
    c.go(50)
    c.key(KEY["ButtonC1"], 0)
    c.go(50)
    c.over(0)
    c.go(1000)
    assert not c.events and c.state("False Color") == "OFF"
    assert "FALSE COLOR" in press(c)
    return "11 kinds"


@test(4)
def something_opens_while_it_waits():
    c = boot({"ButtonC1": "False Color"}, settle=3400)
    c.blind = True                                                         # Sony's UI loop is busy
    c.key(KEY["ButtonC1"], 1), c.go(80), c.key(KEY["ButtonC1"], 0), c.go(300)
    c.over(2)
    c.blind = False
    c.go(3000)
    c.over(0)
    c.go(3000)
    assert c.state("False Color") == "OFF" and state(c, "wish") == 0, "a press from before the menu must not act later"
    c.blind = True
    press(c)
    assert screen(c) == "" and c.state("False Color") == "OFF"
    c.go(500)
    c.blind = False
    c.go(300)
    assert "FALSE COLOR" in screen(c), "a short stop of the UI loop is waited out"
    c = boot({"ButtonC1": "False Color"}, settle=3400)
    c.blind = True
    press(c)
    c.go(4000)
    c.blind = False
    c.go(1000)
    assert c.state("False Color") == "OFF" and state(c, "wish") == 0, "a long one is not"
    assert "FALSE COLOR" in press(c)
    return "nothing happens late"


@test(4)
def sonys_custom_key():
    """The button must be "Not set" in Sony's menu: photo setting, movie setting, and "as for photos" (0xa2)."""
    for f in BUTTONS:
        photo, movie = CUSTOM[SONY[f]]
        says = f"{TAG[f]} SONY MENU: SET CUSTOM BUTTON {SONY[f][1]} TO NOT SET"
        c = boot({f: "False Color"}, movie=False, settle=3400)
        def ask(p, m, in_movie):
            c.set_movie(in_movie)
            c.backup[photo], c.backup[movie] = p, m
            return press(c, f)
        assert ask(0x0B, 0, False) == says and c.state("False Color") == "OFF"
        assert ask(0, 0x0B, True) == says and c.state("False Color") == "OFF"
        assert ask(0x0B, 0xA2, True) == says and c.state("False Color") == "OFF"
        c.backup = {n: 0x0B for n in c.backup}                             # the other buttons may have anything
        assert "FALSE COLOR" in ask(0, 0x0B, False), screen(c)
        assert "FALSE COLOR" in ask(0x0B, 0, True) and "FALSE COLOR" in ask(0, 0xA2, True), screen(c)
        quiet(c)
    c = boot({"ButtonC1": "Film look next"}, settle=10)
    c.backup[CUSTOM["C1"][0]] = 5
    c.go(800)
    assert screen(c) == "C1 SONY MENU: SET CUSTOM BUTTON 1 TO NOT SET", "told right after switching on"
    return "4 buttons, both settings"


@test(2)
def recording():
    tools = {"False Color": "False Color", "Guides": "Cinema HUD", "Grid": "Cinema HUD"}
    for line in LINES[1:]:
        c = boot({"ButtonC1": line}, movie=True, settle=3400)
        c.record()
        names = [c.text(r) for r in c.records()]
        off = [c.state(n) for n in names]
        got = press(c)
        assert got == "C1 NOT WHILE RECORDING" and off == [c.state(n) for n in names] and not c.requests, (line, got)
        if line in tools:                                                  # their mod is on already: only what is drawn changes
            c = boot({"ButtonC1": line}, on=(tools[line],), movie=True, settle=3400)
            c.record()
            got = [press(c), press(c), hold(c)]
            assert all(t.startswith("C1 " + line.upper() + ":") for t in got) and len(set(got)) >= 2, got
        c.record(False)
    c = boot({"ButtonC1": "Film look next"}, movie=True, settle=3400)
    c.poke(T_REC, b"\1")                                                   # either sign of a recording is enough
    assert press(c) == "C1 NOT WHILE RECORDING"
    c.poke(T_REC, b"\0")
    c.poke(T_PATH, struct.pack("<I", 9))
    assert press(c) == "C1 NOT WHILE RECORDING"
    return "15 lines"


@test(4)
def while_a_photo_is_taken():
    c = boot({"ButtonC1": "Film look next"}, settle=3400)
    c.taking = 1
    assert press(c, after=600) == "" and c.state(FS) == "OFF"
    c.taking = 0
    c.go(300)
    assert "LOOK 16/56" in screen(c), "done as soon as the photo is finished"
    c.taking = 1
    wait(c)
    assert press(c, after=2000) == "" and press(c, after=1500) == "C1 NOT WHILE A PHOTO IS TAKEN" and c.words(FS, 5)[4] == 16, screen(c)
    c.taking = 0
    wait(c)
    for other in (S1, S2, POWER):                                          # half pressed shutter: this is no press for us
        for first in (True, False):
            c.key(other, first)
            c.key(KEY["ButtonC1"], 1), c.go(60), c.key(other, 1), c.go(60), c.key(KEY["ButtonC1"], 0), c.go(60), c.key(other, 0), c.go(300)
            assert screen(c) == "" and c.words(FS, 5)[4] == 16, hex(other)
    quiet(c)
    return "waits up to 2.5 s; shutter and power button"


def lock_word(c):
    """The loader's own word "a mod is being switched": found while it switches one."""
    core = c.files["/tmp_bt/mlv2/core.bin"][20:]                           # without its header
    at = next(a + k for a, (n, pa) in c.maps.items() if pa is None and (k := bytes(c.u.mem_read(a, n)).find(core[:64])) >= 0)
    before, during = bytes(c.u.mem_read(at, len(core))), []
    f = c.base("Button C1") + BUTTONS["ButtonC1"].on - 1
    h = c.u.hook_add(uc.UC_HOOK_CODE, lambda u, a, n, _: during.append(bytes(u.mem_read(at, len(core)))), begin=f, end=f + 1)
    c.pick("Button C1", "Off")
    c.u.hook_del(h)
    hits = [i for i in range(0, len(core) - 3, 4) if before[i:i + 4] == b"\0\0\0\0" and during[0][i:i + 4] == b"\1\0\0\0"]
    assert len(hits) == 1, hits
    return at + hits[0]


@test(4)
def the_loader_is_busy():
    lock = lock_word(boot({"ButtonC1": "Film look next"}))
    for line, name in (("Film look next", FS), ("False Color", "False Color"), ("Curve (S-Log3)", "Arri Curves"), ("Shot Lab mode", "Shot Lab"), ("Focus Lab", "Focus Lab"), ("Guides", "Cinema HUD")):
        c = boot({"ButtonC1": line}, settle=3400, movie=line == "Guides")
        c.w32(lock, 1)
        assert press(c, after=150) == "" and c.state(name) == "OFF"
        c.w32(lock, 0)
        c.go(400)
        assert screen(c) and "BUSY" not in screen(c) and c.on(name), (line, screen(c))
        wait(c)
        c.pick(name) if line == "Focus Lab" else None
    c = boot({"ButtonC1": "Film look next"}, settle=3400)
    c.w32(lock, 1)
    t = c.now
    press(c)
    while not screen(c) and c.now < t + 4000:
        c.go(20)
    assert screen(c) == "C1 BUSY: PRESS AGAIN" and 300 <= c.now - t <= 1200 and c.state(FS) == "OFF", (screen(c), c.now - t)
    c.w32(lock, 0)
    assert "LOOK 16/56" in press(c)
    c = boot({"ButtonC1": "Shot Lab mode"}, on=("Shot Lab",), settle=3400)
    c.w32(lock, 1)
    press(c, after=100)
    c.w32(lock, 0)
    c.go(300)
    assert c.value("Shot Lab") == 1, "a step that was tried twice is one step"
    return "six kinds of action wait for it, then say so"


@test(2)
def mods_that_are_missing_or_changed():
    for line, file, says in (("Favourite looks", "FilmSims3D.mod", "FILM SIMS 3D"), ("Film look next", "FilmSims3D.mod", "FILM SIMS 3D"), ("Recipe next", "RecipeLab.mod", "RECIPE LAB"),
                             ("False Color", "FalseColor.mod", "FALSE COLOR"), ("Curve (S-Log3)", "ArriCurves.mod", "ARRI CURVES"), ("Shot Lab mode", "ShotLab.mod", "SHOT LAB"),
                             ("Frame Lab", "FrameLab.mod", "FRAME LAB"), ("Multi Shot", "MultiShot.mod", "MULTI SHOT")):
        c = boot({"ButtonC1": line}, only=DRIVEN - {file})
        assert press(c) == f"C1 {says} IS NOT LOADED", screen(c)
    c = boot({"ButtonC1": "Guides"}, only=DRIVEN - {"CinemaHUD.mod"}, movie=True)
    assert press(c) == "C1 CINEMA HUD IS NOT LOADED"
    def changed(m, at):
        r = Mod(m.raw)
        r.raw[r.code_at + at] ^= 1
        return r.seal()
    for m, file, line, name, spots in ((FS_MOD, "FilmSims3D.mod", "Film look next", FS, (0x300, 0x21A0, 0x2E00, 0x26B00)), (RL_MOD, "RecipeLab.mod", "Recipe next", RL, (0x2CC, 0x15C0, 0x1700, 0x2700))):
        for at in spots:
            c = boot({"ButtonC1": line}, change={file: changed(m, at)})
            assert press(c) == f"C1 {name.upper()}: VERSION NOT KNOWN" and c.state(name) == "OFF", (hex(at), screen(c), c.state(name))
            if at in (0x300, 0x2CC, 0x15C0):                               # this very code runs while it is on: it would fall over by itself
                continue
            c = boot({"ButtonC1": line}, change={file: changed(m, at)}, on=(name,))
            assert press(c) == f"C1 {name.upper()}: VERSION NOT KNOWN" and c.state(name) == "ON", (hex(at), screen(c))
            if name == FS:                                                 # an unknown one that is on counts as a live look
                c = boot({"ButtonC1": "Recipe next"}, change={file: changed(m, at)}, on=(name,))
                assert press(c) == "C1 NOT NOW: A FILM LOOK IS ON"
    own = Mod(FS_MOD.raw)                                                  # add-look.sh: another look and name at place 29
    e = own.code_at + 0x2E92 + 24 + 28 * 2604
    own.raw[e + 32:e + 64] = b"MyLook_7".ljust(32, b"\0")
    own.raw[e + 192:e + 400] = bytes(range(208))
    m = Mod(BUTTONS["ButtonC1"].raw).setup(favourites=[29])
    c = boot({"ButtonC1": "Favourite looks"}, change={"FilmSims3D.mod": own.seal(), "ButtonC1.mod": m.raw})
    assert press(c) == "C1 FAVOURITE 1/1: MY LOOK 7", screen(c)
    return "9 missing, 8 changed places, own looks are fine"


@test(5)
def authors_loader():
    """The 16-place loader has no interface for mods: what is on already can be driven, the rest says what to do."""
    core = AUTHOR_CORE.read_bytes()
    few = {"FilmSims3D.mod", "RecipeLab.mod", "FalseColor.mod", "CinemaHUD.mod", "ArriCurves.mod", "OpenGate7M3.mod"}
    says = {"Favourite looks": FS, "Film look next": FS, "Recipe next": RL, "False Color": "False Color"}
    for line, mod in says.items():
        c = boot({"ButtonC1": line}, core=core, only=few)
        assert state(c, "api") == 0 and c.state("Button C1") == "ON"
        assert press(c) == f"C1 SWITCH {mod.upper()} ON FIRST" and c.state(mod) == "OFF", screen(c)
        c = boot({"ButtonC1": line}, core=core, only=few, on=(mod,))
        if mod in (FS, RL):                                                # these two are switched on by hand there; then the arrow keys choose
            c.pick(mod)
            c.go(1000)
            first = c.words(mod, 5)[4]
            sony_key(c, RIGHT), sony_key(c, RIGHT_UP), sony_key(c, LEFT), sony_key(c, LEFT_UP)
            assert c.words(mod, 5)[1:5:3] == (1, first)
        got = [press(c), press(c)]
        if mod in (FS, RL):                                                # and our press takes them back to the camera
            sony_key(c, RIGHT), sony_key(c, RIGHT_UP)
            assert c.words(mod, 5)[1:5:3] == (0, first + 2 if "next" in line else FAVOURITES[2])
        want = {"Favourite looks": ["FAVOURITE 2/12: CLASSIC NEG", "FAVOURITE 3/12: VELVIA"], "Film look next": ["LOOK 17/56: PRO NEG STD", "LOOK 18/56: PRO NEG HI"],
                "Recipe next": ["RECIPE 12/76: CLASSIC NEGATIVE", "RECIPE 13/76: NOSTALGIC NEG"], "False Color": ["FALSE COLOR: REC709", "FALSE COLOR: OFF"]}[line]
        assert got == ["C1 " + t for t in want], (line, got)
        c.armed_by_us = True
        quiet(c)
    c = boot({"ButtonC1": "Guides"}, core=core, only=few, on=("Cinema HUD",), movie=True)
    assert [press(c), press(c)] == ["C1 GUIDES: 1:1", "C1 GUIDES: 4:5"]
    c = boot({"ButtonC1": None}, core=core, only=few, settle=50)          # by hand on its page: one line per item, each with its options
    c.pick("Button C1")
    page = [c.rows(p) for p in range(len(c.pages()))]
    assert ("Button C1", "OFF") in page[0] or any("Off" in str(v) for _, v in page[0]), page
    m = Mod(BUTTONS["ButtonC1"].raw).setup(choice=0, auto=True)
    m.raw[m.smnu + 12 + 136 + 1] = 2                                       # the second item stands on Curve
    c = boot({"ButtonC1": None}, change={"ButtonC1.mod": m.seal()}, core=core, only=few)
    assert screen(c) == "C1 THAT LINE NEEDS THE NEW LOADER", screen(c)
    c = boot({"ButtonC1": "Off"}, core=core, only=few)
    assert screen(c) == "C1 CHOOSE WHAT IT DOES IN MODS"
    c = boot({"ButtonC1": "Film look next"}, core=core, only=few, on=("Arri Curves",))
    c.pick(FS)
    c.go(1000)
    assert c.on("Arri Curves") and c.on(FS) and press(c) == "C1 NOT NOW: ARRI CURVES IS ON", screen(c)
    c.pick("Button C1")
    return "five lines work when their mod is on"


@test(1)
def everything_at_once():
    """All mods of the pack that can start in this simulation ON together with the four buttons, in both orders."""
    names = [m.name for m in ALL.values() if m.name not in ("Encoder Modes", "Expo Lab")]
    lines = {"ButtonC1": "Film look next", "ButtonC2": "False Color", "ButtonC3": "Frame Lab", "ButtonTrash": "Curve (S-Log3)"}
    alone = boot(on=names, only=ALL, threads=("Button",))
    on = [n for n in names if alone.on(n)]
    assert len(on) >= 18, on
    c = boot(lines, on=names, only=ALL, threads=("Button",), settle=5000)
    assert all(c.on(n) for n in on) and all(c.on(NAME[f]) for f in BUTTONS)
    assert "FALSE COLOR" in press(c, "ButtonC2") and press(c, "ButtonC3") == "C3 FRAME LAB: OFF" and press(c, "ButtonC3") == "C3 FRAME LAB: ON"
    assert press(c).startswith("C1 NOT NOW:") and press(c, "ButtonTrash").startswith("TRASH NOT NOW:")
    c = boot(lines, only=ALL, threads=("Button",))                         # the buttons first
    for n in on:
        assert c.call(c.r32(state(c, "api") + 0x94), c.index(n), 1) == 1, n
    assert all(c.on(n) for n in on), [n for n in on if not c.on(n)]
    c.go(5000)
    assert "FALSE COLOR" in press(c, "ButtonC2") and press(c, "ButtonC3") == "C3 FRAME LAB: OFF"
    return f"{len(on)} mods and four buttons"


@test(4)
def interface_is_checked():
    """r5 at ON must be our loader's interface: magic and version. Anything else counts as another loader."""
    def swap(u, at, size, make):
        if u.reg_read(R[0]) == 1:
            u.mem_write(WORLD + 0x1E000, make(bytearray(u.mem_read(u.reg_read(R[5]), 0x98))))
            u.reg_write(R[5], WORLD + 0x1E000)
    def broken(at, word):
        def f(b):
            struct.pack_into("<I", b, at, word)
            return bytes(b)
        return f
    for make, works in ((bytes, 1), (broken(0, 0x32304955), 0), (broken(4, 1), 0), (broken(4, 3), 1), (broken(0x94, 0), 0), (lambda b: bytes(0x98), 0)):
        c = boot({"ButtonC1": "Film look next"}, only={"FilmSims3D.mod", "FalseColor.mod"})
        c.pick("Button C1", "Off")                                         # its code stays where it is: now the entry is known
        entry = c.base("Button C1") + BUTTONS["ButtonC1"].on - 1
        c.u.hook_add(uc.UC_HOOK_CODE, swap, make, begin=entry, end=entry + 1)
        c.pick("Button C1", "Film look next")
        c.go(1000)
        assert c.state("Button C1") == "ON" and bool(state(c, "api")) == bool(works), (make, state(c, "api"))
        got = press(c)
        assert ("LOOK" in got and c.on(FS)) if works else (got == "C1 SWITCH FILM SIMS 3D ON FIRST" and c.state(FS) == "OFF"), got
    return "magic, version, functions"


@test(5)
def a_key_while_it_is_switched_on():
    """Sony's keys come on a thread of their own. Film Sims 3D and Recipe Lab wait for the loader's own MENU key right after their
    ON and take the trash button for it: from the end of their ON to our two words, a few log lines. A real press of the trash
    button just then opens the menu, and that is all. Before and after it is Sony's, like the arrow keys."""
    lengths = []
    for mod, line, magic, first, name in ((FS, "Film look next", 0x46533344, 16, "LOOK"), (RL, "Recipe next", 0x524C4142, 11, "RECIPE")):
        for moment, key in [(m, k) for m in ("in its ON", "between", "after") for k in (TRASH | 2, RIGHT)]:
            c, count, writes, seen = boot({"ButtonC1": line}, settle=400), [0], [], []
            c.u.hook_add(uc.UC_HOOK_BLOCK, lambda u, at, size, _: count.__setitem__(0, count[0] + size // 2))

            def look():
                now = {(0, 1, 1): "in its ON", (magic, 1, 1): "between", (magic, 0, 0): "after"}.get(c.words(mod, 3)) if c.base(mod) else None
                if now and not writes:
                    writes.append((0, 0, 0))
                    return lambda: c.u.hook_add(uc.UC_HOOK_MEM_WRITE, lambda u, _, at, n, v, d: writes.append((count[0], at - d, v)),
                                                c.bss(mod), begin=c.bss(mod), end=c.bss(mod) + 11)
                if now == moment and not seen:
                    seen.append(now)
                    return a_press
                return None

            def a_press():
                c.events.clear()
                sony_key(c, key, sp=STACKS + 0x1F0000)
                seen.extend(c.events)
            c.watch = look
            got = press(c)
            c.watch = None
            trash = key != RIGHT
            assert seen == [moment] + ([key] if moment != "between" else [MENU_KEY] if trash else []), (mod, moment, seen)      # an arrow is swallowed
            opened = moment == "between" and trash
            assert c.menu_open == opened and got.startswith("" if opened else f"C1 {name} {first}/") and bool(got) != opened, (mod, moment, got)
            assert c.words(mod, 3)[1:] == (0, 0) and c.on(mod)
            if opened:
                c.close_menu()
                assert press(c.go(300)).startswith(f"C1 {name} {first + 1}/")      # it goes on from there
            if moment == "after":
                lengths.append(next(n for n, w, v in writes if (w, v) == (8, 0)) - next(n for n, w, v in writes if (w, v) == (0, magic)))
            quiet(c)
    assert max(lengths) < 1500, lengths                                    # the long look at the mod's code comes later
    return f"the moment is {max(lengths)} half-words of code and three log lines long"


@test(5)
def refuses_another_camera():
    """Every Sony function that is called or relied on, the camera core and the loader's block: ERR, a name that says why, nothing else."""
    table = [int(a, 16) for a in re.findall(r"\.word (0x[0-9a-f]+)", (HERE / "button_keys_trampoline.S").read_text())][:18]
    for a in table:
        lib, ref = (OBJ, 0x062C0000) if a < 0x08000000 else (VIEW, 0x1436C000)
        c = Cam({"B.mod": Mod(BUTTONS["ButtonC1"].raw).setup(choice=2, auto=True).raw})
        at = lib + (a & ~1) - ref + 9
        c.w8(at, c.r8(at) ^ 0x10)
        c.open_menu()
        name = c.text(c.records()[0], 32)
        assert name == "Button C1: not for this one" and c.r8(c.records()[0] + 0x8E) == 1 and not c.threads and not lab_page(c), (hex(a), name)
        assert not [1 for n, pa in c.maps.values() if pa], "a camera page is still mapped"
    c = Cam({"B.mod": Mod(BUTTONS["ButtonC1"].raw).setup(choice=2, auto=True).raw})
    good = c.phys(0x0386999C, 1)
    c.poke(0x0386999C, b"\0")
    c.open_menu()
    assert c.text(c.records()[0], 32) == "Button C1: not for this one"
    c.poke(0x0386999C, good)
    c.enter(*c.find_row("Button C1: not for this one"))                    # a press on its line clears the ERR, the next one tries again
    assert c.text(c.records()[0], 32) == "Button C1" and c.state("Button C1") == "OFF"
    c.enter(*c.find_row("Button C1"))
    c.enter(*c.find_row("False Color"))
    assert c.state("Button C1") == "ON" and len(c.threads) == 1
    c = Cam({"B.mod": Mod(BUTTONS["ButtonC1"].raw).setup(choice=2, auto=True).raw})
    c.w32(GE + 0x22C, 0x36000041)                                          # slot 7 of the hub belongs to somebody else
    c.u.mem_map(0x36000000, 0x1000)
    c.w32(0x36000000, 0x31485250)
    c.w32(0x36000008 + 28, 0x36000101)
    c.open_menu()
    assert c.text(c.records()[0], 32) == "Button C1: did not start" and not c.threads
    return f"{len(table)} functions, the core, a hub without a free place"


@test(4)
def off_and_on():
    """OFF at any moment: the thread ends, the place in the redraw is empty, the pages are given back."""
    def off(c, f="ButtonC1"):
        pages = [n for n, pa in c.maps.values() if pa in (0x04339000, 0x04312000)]
        c.pick(NAME[f], "Off")
        assert c.state(NAME[f]) == "OFF" and not any(t.alive for t in c.threads if t.name == NAME[f]), "its thread is still there"
        assert places(c)[list(BUTTONS).index(f)] == 0 and len([n for n, pa in c.maps.values() if pa in (0x04339000, 0x04312000)]) == len(pages) - 2
        assert c.log("button_" + f[6:].lower())[-1].startswith("bk_off "), c.log("button_" + f[6:].lower())[-2:]
        c.go(300)
        assert screen(c) == ""
    c = boot({"ButtonC1": "Film look next"})
    off(c)
    c.pick("Button C1", "Film look next")
    c.go(600)
    assert "LOOK 16/56" in press(c)
    off(c)                                                                 # while its message is on the screen
    c.pick("Button C1", "Film look next")
    c.go(600)
    c.taking = 1
    press(c)                                                               # while it waits for a photo to end
    off(c)
    c.taking = 0
    c.pick("Button C1", "Film look next")
    c.go(3000)
    c.blind = True
    press(c)                                                               # while it waits for the UI thread
    off(c)
    c.blind = False
    assert c.words(FS, 5)[4] == 16
    for f in ("ButtonC1",):
        for _ in range(4):
            c.pick(NAME[f], "Film look next")
            c.go(700)
            off(c)
    quiet(c)
    return "at rest, with a message, waiting for a photo, waiting for the UI, again and again"


@test(4)
def four_at_once():
    c = boot({"ButtonC1": "Film look next", "ButtonC2": "False Color", "ButtonC3": "Guides", "ButtonTrash": "Grid"}, only=ALL, movie=True, settle=100)
    said = []
    for _ in range(700):
        c.go(10)
        if screen(c) and (not said or said[-1] != screen(c)):
            said.append(screen(c))
    assert sorted(said) == ["C1 IS NOW: FILM LOOK NEXT", "C2 IS NOW: FALSE COLOR", "C3 IS NOW: GUIDES", "TRASH IS NOW: GRID"], said
    assert len([p for p in places(c) if p]) == 4 and len({c.r32(c.rec(NAME[f]) + 0x9C) for f in BUTTONS}) == 4
    got = [press(c, f) for f in BUTTONS]
    assert got[0].startswith("C1 LOOK 16/56") and got[1].startswith("C2 FALSE COLOR:") and got[2] == "C3 GUIDES: 1:1" and got[3].startswith("TRASH GRID:"), got
    for f in BUTTONS:                                                      # all four in the same moment: one box, one after the other or not at all
        c.key(KEY[f], 1)
    c.go(80)
    for f in BUTTONS:
        c.key(KEY[f], 0)
    for _ in range(30):
        c.go(10)
        screen(c)
    c.pick("Button C2", "Off")                                             # one leaves, the others stay
    wait(c)
    assert press(c, "ButtonC2") == "" and "GUIDES" in press(c, "ButtonC3") and "GRID" in press(c, "ButtonTrash") and "LOOK" in press(c)
    assert len([p for p in places(c) if p]) == 3
    quiet(c)
    return "four greetings in turn, one box at a time"


@test(4)
def presses():
    """What is a press and what is not; the timing of the box."""
    c = Cam({**{n: bytes(m.raw) for n, m in ALL.items() if n in ("FalseColor.mod", "FilmSims3D.mod")}, "B.mod": Mod(BUTTONS["ButtonC1"].raw).setup(choice=2, auto=True).raw})
    c.key(KEY["ButtonC1"], 1)                                              # held while it is switched on
    c.open_menu().close_menu()
    c.go(3000)
    c.key(KEY["ButtonC1"], 0)
    c.go(300)
    assert c.state(FS) == "OFF"
    c.go(3000)
    c.key(C1A, 1), c.go(40), c.key(C1B, 1), c.go(40), c.key(C1A, 0), c.go(40), c.key(C1B, 0), c.go(200)      # one press has two numbers
    assert c.words(FS, 5)[4] == 16 and "LOOK 16/56" in screen(c)
    t = c.now
    while screen(c):
        c.go(10)
    assert 1200 <= c.now - t <= 1600, c.now - t
    c.key(KEY["ButtonC1"], 1)
    t = c.now
    while not screen(c):
        c.go(10)
    assert 600 <= c.now - t <= 800 and screen(c) == "C1 LOOK: OFF", (c.now - t, screen(c))
    c.go(2000)                                                             # held on and on: once
    assert c.words(FS, 5)[4] == 0
    c.key(KEY["ButtonC1"], 0)
    c.go(300)
    assert c.words(FS, 5)[4] == 0
    c.w32(KIND2, 0)                                                        # Sony's table is gone for a moment
    c.w32(LISTENER + 0x14, 9)
    c.u.mem_write(KEYS, bytes(0x400))
    assert press_quiet(c) == ""
    c.go(2500)
    for i, k in enumerate(KEY_TABLE):
        c.u.mem_write(KEYS + 0x44 * i, struct.pack("<6I", 0, k, 0, k, 0, 0))
    c.w32(KIND2, LISTENER)
    c.w32(LISTENER + 0x14, 3)
    c.go(2500)
    assert "LOOK 16/56" in press(c)
    quiet(c)
    return "held at ON, two numbers, 0.6 s, 1.5 s, table lost and found"


def press_quiet(c):
    c.go(300)
    return screen(c)


@test(5)
def only_its_own_memory():
    """Every single store of the button mod's code, in all kinds of actions: only where it may write."""
    seen = {}
    for lines, movie in (({"ButtonC1": "Film look next"}, False), ({"ButtonC1": "Recipe next"}, False), ({"ButtonC1": "Guides"}, True), ({"ButtonTrash": "Shot Lab mode"}, False)):
        f = next(iter(lines))
        m = Mod(BUTTONS[f].raw).setup(choice=LINES.index(lines[f]), auto=True)
        c = Cam({**{n: Mod(x.raw).setup(auto=False).raw for n, x in ALL.items() if n in DRIVEN}, f + ".mod": m.raw}, movie=movie)
        rng, writes = [0, 0], {}

        def wrote(u, access, at, size, value, _):
            pc = u.reg_read(PC)
            if rng[0] <= pc < rng[1]:
                writes.setdefault(at, pc - rng[0])
            u.reg_write(CPSR, u.reg_read(CPSR) & ~0x0600FC00)              # Unicorn 2.1.4 loses track of IT blocks here

        def started(u, at, size, _):
            r = c.u.reg_read(R[4])
            rng[0], rng[1] = c.r32(r + 0x9C), c.r32(r + 0x9C) + m.code_size
        c.u.hook_add(uc.UC_HOOK_MEM_WRITE, wrote)
        real = c.records
        c.open_menu()                                                      # the loader maps it; its first instruction is not hooked yet
        rng[0] = c.base(NAME[f])
        rng[1] = rng[0] + m.code_size
        c.close_menu()
        c.go(1000)
        press(c, f), press(c, f), hold(c, f), press(c, f)
        c.pick(NAME[f], "Off")
        c.pick(NAME[f], lines[f])
        c.go(600)
        press(c, f)
        lab, hub, bss = lab_page(c), c.r32(GE + 0x22C) & ~0xFFF, rng[1]
        ok = lambda a: (bss <= a < bss + 512 or UI_SP - 0x40000 <= a < UI_SP or STACKS <= a < STACKS + 0x200000 or lab <= a < lab + 0x28 or lab + 0x40 <= a < lab + 0x5C or
                        lab + 0x904 <= a < lab + 0x980 or a in (hub + 8 + 28, GE + 0x22C, GE + 0x231, OBJ + 0x12F3430) or hub <= a < hub + 0x5C)
        words = {}
        for name, w in ((FS, (1, 2, 4, 12, 14)), (RL, (1, 2, 4, 10, 11))):
            if c.r32(c.rec(name) + 0x9C):
                words.update({c.bss(name) + 4 * i + k: name for i in w for k in range(4)})
        bad = {hex(a): hex(p) for a, p in writes.items() if not ok(a) and a not in words}
        assert not bad and len(writes) > 100, bad
        seen[lines[f]] = len(writes)
    return f"{sum(seen.values())} places"


@test(1)
def the_box():
    """The drawing itself: strokes against the font, longest texts inside the screen."""
    ref = reference()
    c = boot({"ButtonTrash": "Recipe brand"}, settle=600)                  # the longest greeting
    box = next(r for r, col in c.rects if col == (0x10, 0x10, 0x14, 0xFF) and r[1] == 38)
    assert screen(c) == "TRASH IS NOW: RECIPE BRAND (CHANGES COLOUR SETTINGS)" and box[0] >= 0 and box[0] + box[2] <= 640, (screen(c), box)
    c = boot({"ButtonTrash": "Recipe next"}, settle=3400)
    n = max(range(1, 77), key=lambda i: len(ref["recipe_names"][i]))
    press(c, "ButtonTrash")
    c.w32(c.bss(RL) + 16, n - 1)                                           # the longest name of all comes next
    got = press(c, "ButtonTrash")
    x, y, w, h = c.rects[next(i for i, (r, col) in enumerate(c.rects) if col == (0x10, 0x10, 0x14, 0xFF) and r[1] == 38)][0]
    full = f"TRASH RECIPE {n}/76: {shown_name(ref['recipe_names'][n])}"
    assert full.startswith(got) and x >= 0 and x + w <= 640 and h == 30, (got, x, w)
    want, end = strokes("TRASH", x + 12, 46)
    more, _ = strokes(got[6:], end + 10, 46)
    assert [r for r, _ in c.rects if 46 <= r[1] < 60] == want + more
    return f"{got!r}, {w} px"


# ================ deliberate faults ================
FAULTS = [
    ("the menu is no hindrance", "return !(rd32(w) & VIEW_HIDES) &&", "return", "nothing_over_the_live_view"),
    ("playback flag bytes ignored", " && !rd8(w + VIEW_REVIEW)", "", "nothing_over_the_live_view"),
    ("arrow keys stay on", "wr32(d + 4u * FS_ARMED, 0u);                                   /* never left", "/* never left", "favourite_looks"),
    ("recipe keys stay on", "        wr32(d + 4u * RL_ARMED, 0u);\n        wr32(d + 4u * RL_SKIP, 0u);\n        __sync_synchronize();\n        ok", "        ok", "recipes"),
    ("one look too far", "wr32(idx, to ? to - 1u : FS_PLACES);", "wr32(idx, to);", "film_looks"),
    ("steps through Sony's picture", "to = now < FS_PLACES ? now + 1u : 1u;", "to = now < FS_PLACES ? now + 1u : 0u;", "film_looks"),
    ("next brand is off by one", "if (first > now &&", "if (first >= now &&", "recipes"),
    ("custom key not asked", "& 0xffu)\n        return note(\"SONY", "& 0u)\n        return note(\"SONY", "sonys_custom_key"),
    ("photo setting only", "(0u, CK_PHOTO, CK_MOVIE)", "(0u, CK_PHOTO, CK_PHOTO)", "sonys_custom_key"),
    ("acts while recording", "if (c != BK_FC && c != BK_GUIDES && c != BK_GRID) return", "if (0) return", "recording"),
    ("switches while recording", "if (recording()) return note(\"NOT WHILE RECORDING\", (const char *)0);", "", "recording"),
    ("one sign of a recording ignored", " || rd8(S->pg_rec + T_REC) == 1u", "", "recording"),
    ("photo not waited for", "(uintptr_t)bk_api[A_CAPTURE])()) return LATER;", "(uintptr_t)bk_api[A_CAPTURE])() & 2u) return LATER;", "while_a_photo_is_taken"),
    ("shutter button ignored", "if (d && (others || !clear)) used = 1u;", "if (d && !clear) used = 1u;", "while_a_photo_is_taken"),
    ("Focus Lab's button taken", "return \"FOCUS LAB\";", "return (const char *)0;", "another_mod_has_the_button"),
    ("Step button forgotten", " || chosen_is(r, \"Step button\", MY_OPT)", "", "another_mod_has_the_button"),
    ("said every time", "        if (s->told) return DONE;\n", "", "another_mod_has_the_button"),
    ("Shot Lab's trash button in photo mode", "if (in_movie() && pulls_focus())", "if (pulls_focus())", "another_mod_has_the_button"),
    ("look on top of a recipe", "return \"NOT NOW: A RECIPE IS ON\";", "return (const char *)0;", "one_colour_mod_at_a_time"),
    ("curve on top of a look", "return \"NOT NOW: A FILM LOOK IS ON\";", "return (const char *)0;", "one_colour_mod_at_a_time"),
    ("S-Log3 Ext forgotten", "return \"NOT NOW: S-LOG3 EXT IS ON\";", "return (const char *)0;", "one_colour_mod_at_a_time"),
    ("a series is disturbed", "return !who || (who", "return who || (who", "one_lens_mod_at_a_time"),
    ("two shutter mods", "return \"NOT NOW: MULTI SHOT IS ON\";", "return (const char *)0;", "one_lens_mod_at_a_time"),
    ("busy is an error", "    if (rc == -3) return BUSY;\n    return rc == 1", "    return rc == 1", "the_loader_is_busy"),
    ("never gives up", "busy++ < 5", "busy++ < 500", "the_loader_is_busy"),
    ("late wish stays", "        if (__sync_bool_compare_and_swap(&s->wish, w, 0u)) continue;\n", "", "something_opens_while_it_waits"),
    ("any version of Film Sims", "fnv(a, FS_A_END) != FS_A_FP || ", "", "mods_that_are_missing_or_changed"),
    ("any version of Recipe Lab", " || fnv(a + RL_B_AT, RL_CODE - RL_B_AT) != RL_B_FP", "", "mods_that_are_missing_or_changed"),
    ("another firmware", "if (fnv(fn, 28u) != FN_FP[i]) return i + 1u;", "", "refuses_another_camera"),
    ("another camera core", "if (!why && !core_is_404()) why = 0x40u;", "", "refuses_another_camera"),
    ("place not cleared at OFF", "    s->on = 0u;\n    __sync_synchronize();\n    place_off();", "    s->on = 0u;\n    __sync_synchronize();", "off_and_on"),
    ("does not wait for its thread", "i < 400 && s->worker", "i < 0 && s->worker", "off_and_on"),
    ("pages kept", "    if (!s->worker) unmap_all();\n}", "}", "off_and_on"),
    ("boxes on top of each other", " || shared()->shown != BK_N) return;", ") return;", "four_at_once"),
    ("greeting lost", "s->hello = act(W_HELLO) ? 0u : s->hello - 1u;", "{ s->hello = 0u; if (BK_N < 3) (void)act(W_HELLO); }", "four_at_once"),
    ("a press from under the menu counts", "if (d && (others || !clear)) used = 1u;", "if (d && others) used = 1u;", "nothing_over_the_live_view"),
    ("half a second", "#define HOLD_MS    600u", "#define HOLD_MS    400u", "presses"),
    ("same look twice traps it", "if (place && k && fav(k - 1u) == place) return k;", "", "favourite_looks"),
    ("favourites beyond the list", "p = n <= BK_FAV_MAX && k < n ?", "p = k < n ?", "favourite_looks"),
    ("interface not checked", "rd32(p) != UI_MAGIC", "0", "interface_is_checked"),
    ("its version not checked", " || rd32(p + UI_VERSION) < 2u", "", "interface_is_checked"),
    ("writes the wrong word", "wr32(d + 4u * FS_IDLE, 0u);", "wr32(d + 4u * 9u, 0u);", "only_its_own_memory"),
    ("the palette is forgotten", "if (to) h->palette = (uint32_t)to;", "", "false_color"),
    ("guides stop at the end", "v < 13 ? v + 1 : 1;", "v < 13 ? v + 1 : 13;", "guides_and_grid"),
    ("focus pull for photos", "if (to == pull) to = to + 1u < n ? to + 1u : 0u;", "", "shot_lab_modes"),
    ("a long moment after ON", "            disarm(r, FS_CODE, FS_MAGIC);                              /* its own arrow keys: off, the button does it */\n"
     "            d = looks_state(r);\n", "            d = looks_state(r);\n            disarm(r, FS_CODE, FS_MAGIC);\n", "a_key_while_it_is_switched_on"),
    ("recipes wait for the loader's key", "            disarm(r, RL_CODE, RL_MAGIC);\n", "", "a_key_while_it_is_switched_on"),
    ("recipes without a warning", "if (w == W_HELLO && (c == BK_RECIPE || c == BK_BRAND))", "if (0)", "recipes"),
    ("no menu call at a new line", "    S->hello = HELLO_TRIES;\n}", "}", "mods_page"),
]


def fault(i, folder):
    import build_button_keys as build
    what, old, new, name = FAULTS[i]
    if SRC.count(old) != 1:
        return i, f"stands {SRC.count(old)} times in the source: {old!r}"
    out = pathlib.Path(folder) / f"f{i}"
    out.mkdir()
    (out / "button_keys.c").write_text(SRC.replace(old, new).replace('#include "../', f'#include "{HERE.parent}/'))
    extra = ["-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-parameter", "-Wno-unused-const-variable"]
    keep, build.CC[:] = list(build.CC), [x for x in build.CC if x not in extra] + extra
    quiet_out = open(os.devnull, "w")
    old_out, sys.stdout = sys.stdout, quiet_out
    try:
        for b in build.BUTTONS:
            build.build(*b, out, out / "button_keys.c")
    except SystemExit as e:
        return i, f"does not build: {str(e)[-300:]}"
    finally:
        sys.stdout, build.CC[:] = old_out, keep
    r = subprocess.run([sys.executable, __file__, name], capture_output=True, text=True, env={**os.environ, "BUTTON_BUILD": str(out)})
    last = [x for x in r.stdout.splitlines() if x.startswith("FAIL")]
    return i, None if r.returncode == 1 and last else f"NOT NOTICED by {name}: {(r.stdout + r.stderr)[-300:]}"


def faults(which):
    t0, bad = time.time(), 0
    with tempfile.TemporaryDirectory() as folder, concurrent.futures.ProcessPoolExecutor(3) as pool:
        for i, wrong in pool.map(fault, which, [folder] * len(which)):
            bad += wrong is not None
            print(f"{'FAIL ' if wrong else 'ok   '}{FAULTS[i][0]}" + (f": {wrong}" if wrong else ""), flush=True)
    print(f"{len(which) - bad} of {len(which)} faults noticed, {time.time() - t0:.0f} s")
    return bad


def main(args):
    if "--faults" in args:
        rest = [a for a in args if a != "--faults"]
        which = [i for i, f in enumerate(FAULTS) if not rest or f[3] in rest or str(i) in rest]
        return faults(which)
    t0, bad, n = time.time(), 0, 0
    for part, f in TESTS:
        if args and str(part) not in args and f.__name__ not in args:
            continue
        t, n = time.time(), n + 1
        try:
            print(f"ok   {f.__name__} ({f() or ''}) {time.time() - t:.1f} s", flush=True)
        except AssertionError as e:
            bad += 1
            where = e.__traceback__
            while where.tb_next and where.tb_next.tb_frame.f_code.co_filename == __file__:
                where = where.tb_next
            print(f"FAIL {f.__name__}, line {where.tb_lineno}: {str(e)[:700]}", flush=True)
    print(f"{n - bad} of {n} ok, {time.time() - t0:.0f} s")
    return bad


if __name__ == "__main__":
    sys.exit(1 if main(sys.argv[1:]) else 0)
