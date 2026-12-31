#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""What every mod on lab_kit.h has to pass, whatever it does (used by the mods' own tests)."""
import re

from kit_sim import *  # noqa: F401,F403
from kit_sim import FSYS, Kit
from lab_kit_build import KIT_BSS, LIBS as FW_LIBS, table

LIVE_BASE = {"libObj.so": OBJ, "viewUnified2.so": VIEW, "libInfraFsys.so": FSYS}
TAB = 0x904                                                            # the table of overlays in our second hub page (button_keys.h)


def camera(mod, auto=True, others=None, values=None, start=1200, **k):
    """The mod on a camera's card, switched on by the loader (auto), its settings as given, the menu closed again."""
    m = Mod(mod.read_bytes())
    for i, v in (values or {}).items():
        m.raw[m.smnu + 12 + 136 * i + 1] = v
    c = Kit({**(others or {}), mod.name: m.setup(auto=auto).raw}, threads=k.pop("threads", (m.name,)), **k)
    c.mod, c.file = m.name, mod
    c.open_menu().close_menu()
    if start:
        c.go(start)
    return c


def said(c, ms=0):
    """What stands in the box, once ms have passed."""
    if ms:
        c.go(ms)
    return read_box(c)


def lab_page(c):
    hub = c.r32(GE + 0x22C) & ~0xFFF
    return c.r32(hub + 8 + 28) & ~0xFFF if hub and c.r32(hub) == 0x31485250 else 0


def quiet(c, events=(0x150701A0,)):
    """Nothing that a mod must not do was seen."""
    assert not c.odd, c.odd[:5]
    assert not c.unknown, c.unknown
    assert not [e for e in c.events if e not in events], sorted({hex(e) for e in c.events})


def off(c):
    mine = [t for t in c.threads if t.name == c.mod]
    c.pick(c.mod, "Mod Status")
    assert c.state(c.mod) == "OFF" and mine and not any(t.alive for t in mine), "its thread is still there"
    place = lab_page(c) + TAB
    assert not [w for w in (c.r32(place + 4 * i) for i in range(9)) if c.base(c.mod) <= w < c.base(c.mod) + 0x10000], "still in the table of overlays"
    assert not [hex(pa) for n, pa in c.maps.values() if pa and pa not in c.before_on], "a camera page is still mapped"
    c.close_menu().woken = True                                            # Sony repaints when its menu closes
    c.go(300)
    assert read_box(c) == ""


def refuses_another_camera(mod, uses):
    """Every function of the table with one other bit, and the camera core: ERR, a name that says why, no thread, no page."""
    done = 0
    for kind, name, at in table("BASE", *uses):
        if kind != "F":
            continue
        lib = next(n for n, (lo, hi) in FW_LIBS.items() if lo <= at < hi)
        c = camera(mod, auto=False)
        c.w8(LIVE_BASE[lib] + (at & ~1) - FW_LIBS[lib][0] + 9, c.r8(LIVE_BASE[lib] + (at & ~1) - FW_LIBS[lib][0] + 9) ^ 0x10)
        c.pick(c.mod, "Mod Status")
        text = c.text(c.records()[0], 32)
        assert text == c.mod + ": not for 4.04" and not c.threads and not lab_page(c), (name, text)
        assert not [1 for n, pa in c.maps.values() if pa], "a camera page is still mapped"
        done += 1
    c = camera(mod, auto=False)
    good = c.phys(0x0386999C, 1)
    c.poke(0x0386999C, b"\0")
    c.pick(c.mod, "Mod Status")
    assert c.text(c.records()[0], 32) == c.mod + ": not for 4.04" and not c.threads
    c.poke(0x0386999C, good)
    c.close_menu().open_menu()
    c.enter(*c.find_row(c.mod + ": not for 4.04"))                         # a press clears the ERR ...
    assert c.text(c.records()[0], 32) == c.mod and c.state(c.mod) == "OFF", c.text(c.records()[0], 32)
    c.enter(*c.find_row(c.mod))
    c.enter(*c.find_row("Mod Status"))                                     # ... and it can be tried again
    assert c.state(c.mod) == "ON" and len(c.threads) == 1
    return done


def off_and_on(mod, moments, **k):
    """OFF at any moment. moments: functions that bring the camera into one; each gets a fresh ON."""
    for m in moments:
        c = camera(mod, auto=False, start=0, **k)
        c.before_on = {pa for n, pa in c.maps.values() if pa}
        for _ in range(2):
            c.pick(c.mod, "Mod Status")
            assert c.state(c.mod) == "ON", c.log(c.file.stem)
            c.close_menu().go(700)
            m(c)
            off(c)
        assert not c.odd, c.odd


def only_its_own_memory(mod, use, may=(), **k):
    """Every single store of the mod's own code while `use` puts it through its paces: only where it may write."""
    c = camera(mod, start=0, **k)
    rng, writes = [c.base(c.mod), c.base(c.mod) + Mod(mod.read_bytes()).code_size], {}

    def wrote(u, access, at, size, value, _):
        pc = u.reg_read(PC)
        if rng[0] <= pc < rng[1]:
            writes.setdefault(at, pc - rng[0])
        u.reg_write(CPSR, u.reg_read(CPSR) & ~0x0600FC00)                  # Unicorn 2.1.4 loses track of IT blocks here
    c.u.hook_add(uc.UC_HOOK_MEM_WRITE, wrote)
    c.go(1200)
    use(c)
    lab, hub, bss = lab_page(c), c.r32(GE + 0x22C) & ~0xFFF, rng[1]
    size = struct.unpack_from("<I", mod.read_bytes(), 52)[0]
    own = [at for at, (n, pa) in c.maps.items() if pa is None and at != c.block() and at not in (lab, hub)]
    ok = lambda a: (bss <= a < bss + size + 8 or UI_SP - 0x40000 <= a < UI_SP or STACKS <= a < STACKS + 0x200000 or lab + 0x904 <= a < lab + 0x9D0 or
                    a in (GE + 0x231, OBJ + 0x12F3430) or lab + 0x800 <= a < lab + 0x804 or any(m <= a < m + c.maps[m][0] for m in own) or any(lo <= a < hi for lo, hi in may))
    bad = {hex(a): hex(p) for a, p in writes.items() if not ok(a)}
    assert not bad and len(writes) > 100, bad
    return len(writes)


def two_on_one_button(mod, other):
    """The other mod of the kit has the button already; or the Button mod of that button is ON."""
    c = camera(mod, others={other.name: Mod(other.read_bytes()).setup(auto=True).raw}, threads=("",), start=0)
    seen = []
    for _ in range(900):
        c.go(10)
        if read_box(c) and (not seen or seen[-1] != read_box(c)):
            seen.append(read_box(c))
    return seen
