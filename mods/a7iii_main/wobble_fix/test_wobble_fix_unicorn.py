#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Tests of WobbleFix.mod: the finished file, the real loader and Sony's real libraries, Sony's real sending program and the stabiliser
chip's real receiving and loading (world.py).
  test_wobble_fix_unicorn.py [NAME ... | 1 | 2 | 3]      single tests, or a third of them
What this cannot show: the motors, the sensor, and whether the picture gets steadier."""
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from world import *  # noqa: E402,F403
from world import World  # noqa: E402
import world  # noqa: E402
import meter4  # noqa: E402  (t/wobfix: the same sum in Python)

NAME = "Wobble Fix"
WAY = [(5, 0x7C), (19, 0xD8), (19, 0xDC), (19, 0xE0), (5, 0x7C)]


def set_motors(c, close=True):
    """One press on the line "Motors": Sony -> Calm -> Sony."""
    c.pick(NAME, "Motors")
    if close:
        c.close_menu()
    return c.value(NAME, 0)


def log(c): return c.log("wobble_fix")
def lines(c, tag): return [x for x in log(c) if x.startswith(tag)]


def side(c):
    """What the mod could have changed in the camera's memory. Motion Log leaves the sender's place at 0 instead of 0xffff (Sony's program treats
    both alike); where it is in the camera, that counts as unchanged."""
    a = c.camera_side()
    return a[:2] + (c.stock[2] if getattr(c, "with_motion_log", False) and a[2] == struct.pack("<HH", 0, 22) else a[2],)


def is_stock(c):
    assert side(c) == c.stock, "something of Sony's memory is still changed"
    assert c.chip.loop() == c.stock_loop and c.chip.numbers() == S2_SONY, c.chip.numbers()
    assert all(c.chip.page(n) == PAGES[n] for n in (5, 19)), "the chip's settings"


def is_calm(c):
    now, was = side(c), c.stock
    changed = {0x0467E000 + i: (a, b) for i, (a, b) in enumerate(zip(was[0], now[0])) if a != b}
    want = {at + 0xDB + i: (SONY[i], CALM[i]) for at in (COPY[19], SENT[19]) for i in range(6)}
    assert changed == want and now[1:] == was[1:], {hex(a): v for a, v in changed.items()}
    page = c.chip.page(19)
    assert c.chip.numbers() == S2_CALM and page == PAGES[19][:0xDB] + CALM + PAGES[19][0xE1:] and c.chip.page(5) == PAGES[5], c.chip.numbers()


# ---------------- what it is there for ----------------
def page():
    c = camera(auto=False)
    c.pick(NAME)
    r = [x for p in range(len(c.pages())) for x in c.rows(p)]
    assert r == [("< Back", ""), ("Mod Status", "OFF"), ("Motors", "Sony"), ("Show wobble", "On")], r


def there_and_back():
    c = camera(start=3000)
    is_stock(c)
    assert not c.sent and re.fullmatch(r"WOBBLE 0\.\d PX(   MOST 0\.\d)?   SONY", said(c)), said(c)
    for turn in range(2):
        c.sent.clear(); c.chip.seen = [c.chip.numbers()]
        assert set_motors(c) == 1
        c.go(200)
        assert said(c) == "WOBBLE ONE MOMENT", said(c)
        c.go(500)
        is_calm(c)
        assert c.chip.seen == [S2_SONY, S1_SONY, S2_CALM] and [x[1:3] for x in c.sent] == WAY, (c.chip.seen, c.sent)
        for want, runs in ((1, S1_SONY), (2, S2_CALM), (0, S0_SONY), (2, S2_CALM)):      # a photo's jump to the centre; a long lens
            c.chip.wants = want
            c.go(40)
            assert c.chip.numbers() == runs
        assert "CALM" in said(c, 2000), said(c)
        c.sent.clear(); c.chip.seen = [c.chip.numbers()]
        assert set_motors(c) == 0
        c.go(700)
        is_stock(c)
        assert c.chip.seen == [S2_CALM, S1_SONY, S2_SONY] and [x[1:3] for x in c.sent] == WAY
        assert said(c, 2000).endswith("SONY")
    c.before_on = {pa for n, pa in c.maps.values() if pa} - {pa for n, pa in c.maps.values() if pa}
    off(c)
    is_stock(c)
    quiet(c)
    assert len(lines(c, "wf_calm_numbers_in")) == len(lines(c, "wf_sony_numbers_in")) == 2, log(c)


def saved_as_calm():
    """Calm is still chosen from last time and the mod goes ON with the camera."""
    c = camera(values={0: 1}, start=0)
    c.go(1000)
    is_calm(c)
    c.before_on = set()
    off(c)
    is_stock(c)


def no_line_on_the_screen():
    c = camera(values={1: 0}, start=2500)
    assert said(c) == "", said(c)
    set_motors(c)
    assert said(c, 700) == "WOBBLE CALM MOTORS" and said(c, 3500) == ""
    set_motors(c)
    assert said(c, 700) == "WOBBLE SONY MOTORS" and said(c, 3500) == ""
    is_stock(c)


# ---------------- the number ----------------
def number_of(text):
    m = re.match(r"WOBBLE (\d+\.\d) PX", text)
    return float(m[1]) if m else None


def made_up_swing():
    for um, hz in ((0, 22), (10, 22), (50, 20.6), (50, 23), (50, 5), (50, 29)):
        c = camera(source=Made(swing=um, hz=hz), start=4000)
        want = um / 0.1831 * meter4.ans(hz) / 600
        assert abs(number_of(said(c)) - want) <= .06 + .02 * want, (um, hz, said(c), want)
    assert abs(meter4.ans(22) / 600 / 0.1831 - meter4.PX / 0.1831) < .03 * meter4.PX / 0.1831


def six_clips(names=("C0001", "C0002", "C0003", "C0004", "C0020", "C0021")):
    """What stands on the screen while the packets of the real clips come in, against the same sum made in Python."""
    import numpy as np
    for name in names:
        src, wobble = Clip(name), name in ("C0001", "C0002")
        c, seen = camera(source=src, start=0), []
        while c.k < src.length - 2:
            c.go(250)
            seen.append(number_of(said(c)))
        got = [v for v in seen if v is not None]
        turn = lambda v: (v[0x4C // 2] & 0xFFFF) - (v[0x48 // 2] & 0xFFFF)
        want = meter4.px(np.array([turn(src.pk[1][k]) for k in sorted(src.pk[1])], float))
        print(f"     {name}: median {np.median(got):.1f} px, 90 % {np.percentile(got, 90):.1f}, most {max(got):.1f};  by hand {np.median(want):.2f}, {np.percentile(want, 90):.2f}, {want.max():.2f};  {len(got)} of {len(seen)} looks; {said(c)}")
        assert len(got) > .7 * len(seen) and (np.median(got) > 5 and max(got) > 12 if wobble else np.median(got) < 2.2 and max(got) < 3.2), name
        assert abs(np.median(got) - np.median(want)) < .15 + .15 * np.median(want) and abs(max(got) - want.max()) < .15 + .15 * want.max(), name
        assert not lines(c, "back to Sony"), log(c)
        is_stock(c)
        big = [x for x in log(c) if " most " in x]
        assert (big or not wobble) and all(re.fullmatch(r"sony most \d+\.\d mean \d+\.\d px, place( -?\d+){2} um, buzz \d+\.\d", x) for x in big), log(c)
        print("       ", big)
        assert all(float(x.split()[-1]) < 5 for x in big), "a buzz where there is none"


def fast_record_in_the_packet():
    """667 a second leaves the two turns alone; 2000 a second can lie over them: then no number, not a wrong one."""
    c = camera(source=Made(swing=20, words=10), start=4000)
    assert 2.8 < number_of(said(c)) < 3.6, said(c)
    c.source = Made(swing=20, words=11)
    assert said(c, 1700) == "WOBBLE NO NUMBERS IN THIS MODE", said(c)


# ---------------- the safety net ----------------
def buzz():
    c = camera(values={0: 1}, source=Made(buzz=2, at=160), start=8000)
    is_calm(c)
    c.source = Made(buzz=18, at=160)                                   # what the model does with much stronger motors
    t = c.now
    while c.chip.numbers() != S2_SONY:
        c.go(50)
        assert c.now - t < 5000, log(c)
    print(f"     back after {c.now - t} ms: {said(c)}")
    c.go(200)
    is_stock(c)
    assert said(c).startswith("WOBBLE BUZZ - BACK TO SONY MOTORS"), said(c)
    c.source = Made()
    assert "(WENT BACK)" in said(c, 6000), said(c)
    is_stock(c)
    set_motors(c); set_motors(c)                                       # Sony, Calm: chosen anew
    c.go(800)
    is_calm(c)
    c = camera(source=Made(buzz=18, at=160), start=9000)               # with Sony's numbers nothing is touched
    is_stock(c)
    assert not c.sent and not lines(c, "back to Sony")


def protection():
    c = camera(values={0: 1}, start=2500)
    is_calm(c)
    c.source = Made(code=3)
    c.go(700)
    is_stock(c)
    assert said(c).startswith("WOBBLE MOTOR PROTECTION - BACK TO SONY MOTORS") and lines(c, "wf_protection") == ["wf_protection 00000003"], (said(c), log(c))


# ---------------- OFF, and everything that can come in between ----------------
def off_at_any_moment():
    """OFF 0 to 480 ms after the choice, on the way to Calm and on the way back."""
    for back in (0, 1):
        for at in range(0, 490, 40):
            c = camera(values={0: back}, start=1500)
            c.before_on = set()
            set_motors(c).__index__()
            c.go(at + 7)
            off(c)
            is_stock(c)
            assert not c.odd, c.odd


def on_and_off_again():
    off_and_on(MOD, [lambda c: None, lambda c: c.go(3000), lambda c: (set_motors(c), c.go(1000)), lambda c: c.key(S1, True), lambda c: c.record(True)])


def menu_stops_the_pictures():
    """Then the chip cannot be told while the MODS page is open: it says so, and does it as soon as the picture is back."""
    World.rest = True
    try:
        c = camera(values={0: 1}, start=1500)
        is_calm(c)
        c.before_on = set()
        t = c.now
        c.pick(NAME, "Mod Status")
        assert c.state(NAME) == "ERR" and c.text(c.rec(NAME), 32) == NAME + ": leave the menu" and 1400 < c.now - t < 2200, (c.state(NAME), c.now - t)
        assert c.chip.numbers() == S2_CALM and [t for t in c.threads if t.name == c.mod and t.alive]
        c.close_menu().go(600)
        is_stock(c)
        assert said(c) == "WOBBLE SONY MOTORS AGAIN - NOW SWITCH THE MOD OFF", said(c)
        c.go(3000)
        t = c.now
        c.open_menu()
        c.enter(*c.find_row(NAME + ": leave the menu"))                # the next press ends it
        assert c.state(NAME) == "OFF" and c.text(c.rec(NAME), 32) == NAME and not [t for t in c.threads if t.name == c.mod and t.alive]
        assert c.now - t < 700, c.now - t
        is_stock(c)
        c.pick(NAME, "Mod Status")                                     # and ON again
        assert c.state(NAME) == "ON"
        c.close_menu().go(900)
        is_calm(c)
        set_motors(c, close=False)                                     # the choice is made in the menu, the change comes after it
        c.go(2000)
        assert c.chip.numbers() == S2_CALM
        c.close_menu().go(700)
        is_stock(c)
        off(c)                                                         # nothing is changed: OFF at once also without pictures
        is_stock(c)
    finally:
        World.rest = False


def chip_or_camera_starts_again():
    """The chip gets the camera's copies at every start (after a sleep); the camera's own start brings Sony's copies."""
    for back in (0, 1):
        for at in range(0, 490, 60):
            c = camera(values={0: back}, start=1500)
            set_motors(c)
            c.go(at + 3)
            c.restart_chip()
            c.go(900)
            (is_stock if back else is_calm)(c)
    for at in list(range(0, 490, 60)) + [2000]:
        c = camera(start=1500)
        set_motors(c)
        c.go(at + 3)
        for n in range(22):
            c.poke(COPY[n], PAGES[n]); c.poke(SENT[n], PAGES[n])
        c.poke(COPY[21] + 0x48, b"\1\2\3\4")
        c.restart_chip()
        c.go(1500)
        is_calm(c)


def not_for_ever():
    """Something puts Sony's numbers back every second: after 20 times the mod leaves it."""
    c = camera(values={0: 1}, start=1000)
    for i in range(25):
        c.poke(COPY[19], PAGES[19]); c.poke(SENT[19], PAGES[19])
        c.restart_chip()
        c.go(1000)
    assert lines(c, "wf_refused") == ["wf_refused 00000007"] and "(CALM REFUSED)" in said(c), (lines(c, "wf_refused"), said(c))
    is_stock(c)


def place_lost():
    """Sony's program writes its place back in the same moment as the mod sets it, every second time."""
    for lose in (1, 2, 3):
        c = camera(start=1500)
        state = [22, 0]

        def before(w):
            page = struct.unpack("<H", w.phys(PLACE + 2, 2))[0]
            if page != state[0] and page in (5, 19):
                state[1] += 1
                if state[1] % (lose + 1):
                    w.poke(PLACE, struct.pack("<HH", 0, state[0]))
                    return
            state[0] = page
        c.before = before
        set_motors(c)
        c.go(2500)
        is_calm(c)
        set_motors(c)
        c.go(2500)
        is_stock(c)
        assert state[1] > 6, state


def no_exchange():
    c = camera(start=2500)
    c.dead = True
    assert said(c, 1700) == "WOBBLE NO NUMBERS IN THIS MODE", said(c)
    set_motors(c)
    assert said(c, 600) == "WOBBLE ONE MOMENT"
    assert said(c, 3500) == "WOBBLE WAITING FOR THE STABILISER", said(c)
    c.dead = False
    c.go(700)
    is_calm(c)


def talk_stops_in_the_middle():
    """Four bytes have been handed out, but the exchange that should carry them never comes: nothing goes on until camera and chip talk again."""
    for at in range(0, 480, 30):
        c = camera(start=1500)
        set_motors(c)
        c.go(at + 5)
        c.dead = True
        was = c.chip.numbers()
        c.go(1000)
        page, sent = c.phys(PLACE + 2, 2), len(c.sent)
        c.go(1000)
        assert c.chip.numbers() == was and c.phys(PLACE + 2, 2) == page and len(c.sent) == sent
        c.dead = False
        c.go(700)
        is_calm(c)
        assert [s for s in c.chip.seen if s not in (S2_SONY, S1_SONY, S2_CALM)] == [], c.chip.seen


def in_a_recording_or_with_a_finger_on_it():
    c = camera(movie=True, start=1500)
    set_motors(c, close=False)
    c.record(True)
    c.close_menu().go(2000)
    is_stock(c)
    c.record(False)
    c.go(150)                                                          # and a recording that begins in the middle of the change
    c.record(True)
    c.go(800)
    is_calm(c)
    c = camera(start=1500)
    set_motors(c, close=False)
    c.key(S1, True)
    c.close_menu().go(1500)
    is_stock(c)
    c.key(S1, False)
    c.go(700)
    is_calm(c)
    c.key(S1, True); c.key(S2, True)
    c.go(300)
    c.key(S1, False); c.key(S2, False)
    assert "MEASURING" in said(c, 700), said(c)


# ---------------- other mods, other cameras ----------------
def fast_gyro(c, on):
    """What Motion Log does to the sender while it records with the fast gyro."""
    c.with_motion_log = True
    c.poke(LIST + 24, bytes(4) if on else RAM[LIST + 24 - RAM_LO:LIST + 28 - RAM_LO])
    c.poke(PLACE, struct.pack("<HH", 0, 6 if on else 22))
    c.record(on)


def while_motion_log_has_the_sender():
    c = camera(values={0: 0}, movie=True, start=1500)
    set_motors(c, close=False)
    fast_gyro(c, True)
    c.set_movie(True)                                                  # the recording is over, Motion Log still at it
    c.close_menu().go(1500)
    assert not c.sent and c.chip.numbers() == S2_SONY and log(c).count("waiting for the sender") == 1, log(c)
    fast_gyro(c, False)
    c.go(700)
    is_calm(c)
    fast_gyro(c, True)
    place, lists = c.phys(PLACE + 2, 2), c.phys(LIST, 0xC0)
    c.source = Made(code=3)                                            # the safety net works in the recording too
    c.go(700)
    assert c.chip.numbers() == S2_SONY and c.phys(PLACE + 2, 2) == place and c.phys(LIST, 0xC0) == lists
    fast_gyro(c, False)
    is_stock(c)
    for end in range(0, 400, 40):                                      # the recording ends in the middle of that
        c = camera(values={0: 1}, movie=True, start=1500)
        fast_gyro(c, True)
        c.source = Made(code=3)
        c.go(20 + end)
        fast_gyro(c, False)
        c.go(1000)
        is_stock(c)


def unknown_numbers(part=None):
    """Whatever does not look like 4.04: hands off, and the page and the number go on."""
    c4 = lambda p, off: (COPY[p] + off, SENT[p] + off)
    cases = [(at, 3) for at in c4(19, 0xA3)] + [(at, 4) for at in c4(19, 0xD8) + c4(19, 0xE0)] + [(at, 5) for at in c4(5, 0x7C) + c4(5, 0x7F)] + \
            [(LIST + 4 * n, 2) for n in (5, 6, 19, 20)] + [(LIST + 0x5C + 4 * n, 2) for n in (5, 19)]
    for at, why in cases if part is None else cases[part::3]:
        c = camera(start=0)
        c.poke(at, bytes([c.phys(at, 1)[0] ^ 0x21]))
        c.go(1500)
        was, chip = c.camera_side(), c.chip.loop()
        set_motors(c)
        c.go(1500)
        assert c.camera_side() == was and c.chip.loop() == chip and not c.sent, hex(at)
        assert lines(c, "wf_refused") == [f"wf_refused {why:08x}"] and "(CALM REFUSED)" in said(c, 1500), (hex(at), log(c), said(c))
        assert len(log(c)) < 40
        c.before_on = set()
        off(c)
        assert c.camera_side() == was


def another_camera():
    n = refuses_another_camera(MOD, ())
    assert n > 5
    keep = World._open
    World._open = lambda self, p, flags: -13 if p == "/dev/mem" and flags & 2 else keep(self, p, flags)
    try:
        c = camera(auto=False)
        c.pick(NAME, "Mod Status")
        assert c.text(c.records()[0], 32) == NAME + ": no start" and not c.threads and not [1 for n, pa in c.maps.values() if pa], c.text(c.records()[0], 32)
    finally:
        World._open = keep


def nothing_else_is_written():
    may = []

    def use(c):
        for base, pa in ((b, pa) for b, (n, pa) in c.maps.items() if pa):
            for lo, n in ((COPY[5] + 0x7F, 1), (COPY[19] + 0xD8, 12), (PLACE, 4), (LIST + 24, 4), (LIST + 80, 4)):
                size = next(n_ for b, (n_, p) in c.maps.items() if b == base)
                if pa <= lo < pa + size:
                    may.append((base + lo - pa, base + lo - pa + n))
        for _ in range(3):
            set_motors(c)
            c.go(2500)
        is_calm(c)
        c.source = Made(code=3)
        c.go(1500)
        is_stock(c)
        c.before_on = set()
        off(c)
    assert only_its_own_memory(MOD, use, may=may) > 100 and len(may) == 5, may


def next_to_motion_log(speeds=(1, 2)):
    """The real MotionLog.mod of the pack, with the fast gyro, in the same camera."""
    ml = Mod((ME_ML / "build/MotionLog.mod").read_bytes())
    for speed in speeds:
        ml.raw[ml.smnu + 12 + 136 * 3 + 1] = speed
        c = camera(others={"MotionLog.mod": ml.setup(auto=True).raw}, threads=("",), movie=True, start=1500)
        c.with_motion_log = True
        set_motors(c)
        c.go(1000)
        is_calm(c)
        c.record(True)
        c.go(2000)
        fast = c.chip.page(5)[0x82:0x85]
        assert c.chip.numbers() == S2_CALM and fast == bytes(((2, 0x3E, 1), (8, 0x3E, 3))[speed - 1]) and c.phys(LIST + 24, 4) == bytes(4), fast
        c.record(False)
        c.go(2500)
        said_ml = [x for x in c.log("motion_log") if x.startswith("ml_fast")]
        print("     Motion Log:", fast.hex(), said_ml)
        assert "ml_fast_off 00000000" in said_ml
        is_calm(c)
        assert c.chip.page(4) == PAGES[4], "Motion Log's own bytes"
        for moment in range(0, 420, 60):                               # it starts and ends its recording while the numbers change
            set_motors(c)
            c.go(moment)
            c.record(True)
            c.go(1000)
            assert c.chip.numbers() in (S2_CALM, S2_SONY)
            c.record(False)
            c.go(2500)
            (is_calm if c.value(NAME, 0) else is_stock)(c)
            assert c.chip.page(4) == PAGES[4]


ME_ML = pathlib.Path(__file__).resolve().parent.parent / "motion_log_fast"
def unknown_numbers_2(): unknown_numbers(1)
def unknown_numbers_3(): unknown_numbers(2)
def unknown_numbers_1(): unknown_numbers(0)


TESTS = [page, there_and_back, saved_as_calm, no_line_on_the_screen, made_up_swing, six_clips, fast_record_in_the_packet, buzz, protection, off_at_any_moment,
         on_and_off_again, menu_stops_the_pictures, chip_or_camera_starts_again, not_for_ever, place_lost, no_exchange, talk_stops_in_the_middle, in_a_recording_or_with_a_finger_on_it,
         while_motion_log_has_the_sender, unknown_numbers_1, unknown_numbers_2, unknown_numbers_3, another_camera, nothing_else_is_written, next_to_motion_log]

if __name__ == "__main__":
    tested(TESTS, sys.argv[1:])
