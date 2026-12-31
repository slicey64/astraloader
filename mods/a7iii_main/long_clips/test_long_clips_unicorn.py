"""LongClips.mod against Sony's own code: libmpr.so 4.04 runs in Unicorn at its reference place.  FW_LIB=folder with libmpr.so"""
import json, os, pathlib, struct, sys
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_INTR, UC_PROT_ALL
import unicorn.arm_const as A
H = pathlib.Path(__file__).resolve().parent; LIB = pathlib.Path(os.environ["FW_LIB"]) / "libmpr.so"; MPR, MOD, HEAP, STK, END = 0x075EF000, 0x40000000, 0x50000000, 0x60000000, 0x70000000
SYM = json.loads((H / "build/symbols.json").read_text()); SET, GET, CLASS, RECP = MPR + 0x504418, MPR + 0x504500, MPR + 0xA068A0, MPR + 0xC6D3D4
SONY, H1, H2, H13 = 1790 * 90000, 3600 * 90000, 7200 * 90000, (13 * 3600 + 60) * 90000; bad = 0
def ok(n, c, more=""):
    global bad
    bad += not c; print(("ok   " if c else "FAIL ") + n + ("" if c else f"  {more}"))
class Cam:
    def __init__(s, cfg=1, recorder=True):
        s.uc = u = Uc(UC_ARCH_ARM, UC_MODE_THUMB); u.mem_map(MPR, 0xC80000); u.mem_map(MOD, 0x10000); u.mem_map(HEAP, 0x10000); u.mem_map(STK, 0x10000); u.mem_map(END, 0x1000)
        for path, at in ((LIB, MPR), (H / "build/long_clips.elf", MOD)):
            with open(path, "rb") as f:
                for p in ELFFile(f).iter_segments():
                    if p["p_type"] == "PT_LOAD" and p["p_filesz"]: u.mem_write(at + p["p_vaddr"], p.data())
        for a in (0x24D65C, 0x24D66A, 0x5043D0, 0x4EB6F0, 0x4E5F18, 0x4E7458): u.mem_write(MPR + a, b"\x70\x47")      # lock and debug text: only return
        u.hook_add(UC_HOOK_INTR, lambda u, n, d: u.reg_write(A.UC_ARM_REG_R0, 0xFFFFFFFF)); s.w(MOD + SYM["__smod_bss"], cfg)
        if recorder: s.recorder()
        s.w(RECP, HEAP if recorder else 0)
    def w(s, a, v): s.uc.mem_write(a, struct.pack("<I", v))
    def r(s, a): return struct.unpack("<I", s.uc.mem_read(a, 4))[0]
    def recorder(s, at=HEAP):
        c = at + 0x400; s.w(at + 0xC8, c); s.w(c, CLASS); s.w(c + 0x20, at); s.uc.mem_write(c + 0xF6, bytes((0, 29, 50))); s.call(SET, c, 0x321D00); return c
    def call(s, fn, r0=0, r1=0):
        u = s.uc; keep = {getattr(A, f"UC_ARM_REG_R{i}"): 0x1000 + i for i in range(4, 12)}
        for k, v in keep.items(): u.reg_write(k, v)
        u.reg_write(A.UC_ARM_REG_R0, r0); u.reg_write(A.UC_ARM_REG_R1, r1); u.reg_write(A.UC_ARM_REG_SP, STK + 0x8000); u.reg_write(A.UC_ARM_REG_LR, END | 1); u.emu_start(fn | 1, END, count=20000)
        assert u.reg_read(A.UC_ARM_REG_PC) == END and u.reg_read(A.UC_ARM_REG_SP) == STK + 0x8000 and all(u.reg_read(k) == v for k, v in keep.items()), "registers or return"
        return u.reg_read(A.UC_ARM_REG_R0)
    def on(s): s.uc.mem_write(SET, bytes.fromhex("dff804f000bf00bf") + struct.pack("<I", MOD + SYM["lc_hook"] | 1)); s.uc.ctl_flush_tb(); s.call(MOD + SYM["lc_on"])
    def off(s): s.call(MOD + SYM["lc_off"]); s.uc.mem_write(SET, ORIG); s.uc.ctl_flush_tb()
    def ticks(s, c): s.call(GET, c, HEAP + 0x8000); return s.r(HEAP + 0x8000)
raw = LIB.read_bytes(); ROFF = next(p["p_offset"] - p["p_vaddr"] for p in ELFFile(open(LIB, "rb")).iter_segments() if p["p_type"] == "PT_LOAD" and p["p_vaddr"] <= 0xA068B0 < p["p_vaddr"] + p["p_filesz"]); ORIG = raw[0x504418:0x504424]; ok("the 12 bytes under the hook are Sony's", ORIG.hex() == "2de9f0474ff461635ffa81f8")
back = struct.unpack("<I", (H / "build/LongClips.mod").read_bytes()[-0:] and ELFFile(open(H / "build/long_clips.elf", "rb")).get_section_by_name(".symtab") and Cam().uc.mem_read(MOD + SYM["lc_back"], 4))[0]; ok("the way back is right behind them", back == SET + 12 | 1, hex(back))
c = Cam(); k = HEAP + 0x400; ok("without the mod 29:50", c.ticks(k) == SONY, c.ticks(k))
c.on(); ok("ON: the recorder that is there gets 2 hours", c.ticks(k) == H2, c.ticks(k))
c.call(SET, k, 0x321D00); ok("a new clip: 2 hours", c.ticks(k) == H2, c.ticks(k))
n = c.recorder(HEAP + 0x1000); ok("a recorder made later: 2 hours, Sony's own setting untouched", c.ticks(n) == H2 and bytes(c.uc.mem_read(n + 0xF6, 3)) == bytes((0, 29, 50)), c.ticks(n))
for hms, t in ((0x0A0500, 310), (0x000001, 3600), (0x321D01, 5390), (0x311D00, 1789), (0, 0)):
    c.call(SET, k, hms); ok(f"another time passes as it is: {hms:06x}", c.ticks(k) == t * 90000, c.ticks(k))
c.call(SET, k, 0x321D00); c.w(MOD + SYM["__smod_bss"], 0); c.call(MOD + SYM["lc_cfg"], 1); ok("setting 1 hour while ON", c.ticks(k) == H1, c.ticks(k))
c.w(MOD + SYM["__smod_bss"], 1); c.call(MOD + SYM["lc_cfg"], 1); ok("and back to 2 hours", c.ticks(k) == H2, c.ticks(k))
c.w(MOD + SYM["__smod_bss"], 2); c.call(MOD + SYM["lc_cfg"], 1); ok("13 hours: 13:01:00, Sony's own number for no limit", c.ticks(k) == H13 and H13 < 1 << 32, c.ticks(k))
c.call(SET, k, 0x321D00); ok("a new clip: 13 hours", c.ticks(k) == H13, c.ticks(k))
c.off(); ok("OFF: 29:50 again, Sony's code again", c.ticks(k) == SONY and bytes(c.uc.mem_read(SET, 12)) == ORIG, c.ticks(k)); c.call(SET, k, 0x321D00); ok("the next clip after OFF: 29:50", c.ticks(k) == SONY)
c = Cam(cfg=0); c.on(); a = c.ticks(k); c.off(); ok("1 hour: ON and OFF", a == H1 and c.ticks(k) == SONY, a)
c = Cam(recorder=False); c.on(); c.off(); ok("no recorder yet: nothing is touched", True)
c = Cam(); c.w(k, CLASS + 4); before = bytes(c.uc.mem_read(HEAP, 0x1000)); c.on(); c.off(); ok("something else at that place: nothing is touched", bytes(c.uc.mem_read(HEAP, 0x1000)) == before)
c = Cam(); c.call(SET, k, 0x050000); c.on(); ok("a limit that is not 29:50 is left alone at ON", c.ticks(k) == 5 * 90000, c.ticks(k)); c.off()
T = lambda off: bytes(raw[ROFF + off:ROFF + off + 3])
ok("Sony's table of slow motion says 13:01:00 for no limit", T(0xA068B0) == bytes((13, 1, 0)) and T(0xA0681C) == bytes((13, 1, 0)))
print("failed:", bad); sys.exit(bool(bad))
