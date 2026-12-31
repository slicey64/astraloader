"""Shared checks for the mods whose banner Sony's GPU code draws (Film Sims 3D, Recipe Lab): when it locks, and that nothing
of it is left on the screen.

SonyScreen = Sony's UI picture as the camera keeps it: the offscreen buffer lives on from frame to frame. A render first
asks Sony's own two 4.04 functions (their real bytes, run here) whether everything is painted again, see full_repaint.h;
without that, whatever a mod drew before stays. Then it calls postRender.

The checks take an object with: on(), off(), key(id) -> True when the event goes on to the camera, draw() -> the rects the
postRender callback drew, look() -> anything that changes with the look, log() -> the log text so far, clock = [ms],
screen = the SonyScreen.
"""
from unicorn import arm_const as A

ASK, DONE, COUNT = 0x614CA8, 0x614CC0, 0x12F3430                       # libObj.so 4.04
ASK_FP = bytes.fromhex("044b80b57b4400af1878003818bf012080bd00bf80e7cd00")
DONE_FP = bytes.fromhex("044b80b57b4400af1a780ab1013a1a7080bd00bf68e7cd00")

RIGHT, DOWN, ENTER, ENTER_REL, MENU, OTHER = 0x15010092, 0x15010082, 0x15010062, 0x15010061, 0x15010112, 0x15010052
NOTICE = 0x150701A0                                                    # an event that is no key


class SonyScreen:
    def __init__(self, mu, obj_base, call):
        self.mu, self.base, self.call = mu, obj_base, call
        for a in (obj_base + ASK, obj_base + COUNT):
            if not any(lo <= a <= hi for lo, hi, _ in mu.mem_regions()):
                mu.mem_map(a & ~0xFFF, 0x1000)
        self.known(True)
        self.buffer, self.full = [], 0

    def known(self, yes):
        """Sony's two functions, or another firmware's (one byte of the second differs)."""
        self.mu.mem_write(self.base + ASK, ASK_FP)
        self.mu.mem_write(self.base + DONE, DONE_FP if yes else DONE_FP[:20] + b"\x6c" + DONE_FP[21:])

    def count(self, v=None):
        if v is not None:
            self.mu.mem_write(self.base + COUNT, bytes([v]))
        return self.mu.mem_read(self.base + COUNT, 1)[0]

    def render(self, draw):
        """One GraphicsEngine::render. Returns what the callback drew this time; `buffer` = what is on the screen."""
        self.call(self.base + ASK)
        if self.mu.reg_read(A.UC_ARM_REG_R0):
            self.call(self.base + DONE)
            self.buffer, self.full = [], self.full + 1
        new = draw()
        self.buffer = self.buffer + new
        return new


def _frame(c, ms=0):
    c.clock[0] += ms
    return bool(c.screen.render(c.draw))


def check_idle_lock(c, refuse=None, mend=None):
    """~10 s without a d-pad press lock the look also where no keeper thread runs: at the next frame, or at the next event.
    refuse()/mend() = make an ON refuse / work again (its banner locks the same way)."""
    # frames only
    c.clock[0] = 5_000_000
    c.on()
    look = c.look()
    assert _frame(c) and _frame(c, 9_999), "the banner is there for the whole 10 s"
    assert "autolock_idle" not in c.log()
    assert not _frame(c, 1), "locked at 10 s: not drawn any more"
    assert "autolock_idle" in c.log()
    assert c.key(RIGHT) and c.key(ENTER) and c.key(ENTER_REL) and c.look() == look, "arrows and Enter are the camera's again"
    # not one frame in between: the late press itself already belongs to the camera
    for late in (RIGHT, DOWN, ENTER):
        c.on()
        look = c.look()
        c.clock[0] += 10_000
        assert c.key(late) and c.look() == look, f"{late:#x} after 10 s without a frame goes to the camera"
        assert c.key(ENTER_REL), "and so does the release"
        assert not _frame(c)
    # a d-pad press starts the 10 s again, another event does not
    c.on()
    look = c.look()
    c.clock[0] += 9_000
    assert not c.key(RIGHT) and c.look() != look, "within 10 s the arrows are the mod's"
    look = c.look()
    assert _frame(c, 8_000) and c.key(NOTICE) and _frame(c, 1_999)
    assert not c.key(RIGHT) and c.look() != look
    assert _frame(c, 9_999) and c.key(NOTICE) and not _frame(c, 1)
    # a notice after 10 s is enough
    c.on()
    look = c.look()
    c.clock[0] += 12_000
    assert c.key(NOTICE) and not _frame(c) and c.key(RIGHT) and c.look() == look
    # the clock's 32-bit milliseconds run over after 49.7 days
    c.clock[0] = (1 << 32) - 4_000
    c.on()
    assert _frame(c, 9_999) and not _frame(c, 1), "locks at 10 s over the wrap"
    if refuse:
        refuse()
        c.on()
        assert _frame(c) and _frame(c, 9_999) and not _frame(c, 1), "a refusal is readable for 10 s"
        assert c.key(RIGHT) and c.key(ENTER) and c.key(ENTER_REL)
        c.off()
        mend()
    c.off()


def check_clean_screen(c, refuse=None, mend=None):
    """After every way to lock, the next render paints Sony's whole picture once, so no piece of the banner stays."""
    def ends(what, how, goes_on):
        c.on()
        s = c.screen
        assert _frame(c) and _frame(c, 500) and s.buffer, "banner on the screen"
        assert s.count() == 0, "nothing asked for while it is shown"
        full = s.full
        assert how() in (goes_on, None), what
        assert s.count() == 1, f"{what}: one full repaint asked for"
        assert not _frame(c) and s.buffer == [], f"{what}: a piece of the banner is left on the screen"
        assert not _frame(c, 100) and (s.count(), s.full) == (0, full + 1), f"{what}: one full repaint"

    ends("Enter", lambda: c.key(ENTER), False)
    assert not c.key(ENTER_REL) and c.screen.count() == 0
    ends("MENU", lambda: c.key(MENU), True)
    ends("another key", lambda: c.key(OTHER), True)
    ends("Enter as the late press", lambda: (c.clock.__setitem__(0, c.clock[0] + 10_000), c.key(ENTER))[1], True)
    ends("10 s", lambda: _frame(c, 10_000), False)                      # asked for inside a render: holds for the next one
    ends("OFF", lambda: (c.off(), None)[1], None)
    if refuse:
        refuse()
        ends("first key after a refusal", lambda: c.key(RIGHT), True)
        c.off()
        mend()
    # Sony has asked for repaints itself: its count is not touched
    c.on()
    _frame(c)
    c.screen.count(2)
    assert not c.key(ENTER) and c.screen.count() == 2, "Sony's own count is neither raised nor lowered"
    c.screen.count(0)
    c.key(ENTER_REL)
    c.off()
    c.screen.count(0)
    c.screen.buffer = []
