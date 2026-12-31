# SPDX-License-Identifier: GPL-3.0-only
"""One mod in its own process under the real loader (core.bin), with its own thread, on a piece of camera core memory that several mods can share.
The memory starts as a copy of the running virtual camera (t/fixes/core_base.npy); without that file as Sony's program file plus the known settings block.
Time goes on only while somebody sleeps: then the mod's thread runs, and Sony's core works out its limits anew (here in Python; test_limits.py holds
that arithmetic against Sony's real code)."""
import json, os, struct, sys
from pathlib import Path
from unicorn import *
from unicorn.arm_const import *
H = Path(__file__).resolve().parent; SRC = H.parent; LAB = H.parents[2]
sys.path.insert(0, str(SRC / 'mod_common'))
from core_sim import CoreSim, SHA
PAGES = (0x35c6, 0x4614, 0x4702, 0x431f, 0x4613, 0x4320)
AT = {p: 0x60000000 + i * 0x10000 for i, p in enumerate(PAGES)}
BLOCK = bytes.fromhex('2521ff1e0000003208300064c064f0000000c000000001000000f4013c050000000000000000320f')
IMG = Path(os.environ['AVCAM']); LIB = (Path(os.environ['FW_LIB']) / 'libObj.so').read_bytes()
REGS = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4, UC_ARM_REG_R5]
SV = [1, 9, 38, 55, 90, 108, 98, 60, 61]; SP = [16 * x for x in (1, 8, 35, 65, 160, 200, 300, 500, 1000)]
WORD0 = 0x053c01f4


def start_memory():
    dump = LAB / 't/fixes/core_base.npy'; mem = {}
    if dump.is_file():
        f = dump.open('rb'); assert b"'|u1'" in f.read(128) and dump.stat().st_size == 0x80 + 6400 * 4096
        for p in PAGES: f.seek(0x80 + (p << 12) - 0x3000000); mem[p] = bytearray(f.read(0x1000))
    else:
        f = IMG.open('rb')
        for p in PAGES:
            f.seek(max(0, (p << 12) + 0x60000000 - 0x635c6000)); mem[p] = bytearray(f.read(0x1000).ljust(0x1000, b'\0'))
        mem[0x4614][0xa9e:0xa9e + 0x28] = BLOCK; mem[0x431f][0xb50] = 4
    assert mem[0x35c6][4:8] == b'ORIL' and mem[0x4614][0xa9e:0xac6] == BLOCK and list(mem[0x4702][0xee4:0xeed]) == SV
    assert list(struct.unpack_from('<9I', mem[0x4702], 0xef0)) == SP and u32(mem, 0x431f, 0xb50) == 4
    return mem


def u32(mem, page, off): return struct.unpack_from('<I', mem[page], off)[0]
def u16(mem, page, off): return struct.unpack_from('<H', mem[page], off)[0]
def table(mem): return list(mem[0x4702][0xee4:0xeed]), list(struct.unpack_from('<9I', mem[0x4702], 0xef0))


def look(v, p, f):
    """Sony's look-up 0x63d22f84."""
    if f < p[0]: return v[0]
    if f >= p[8]: return v[8]
    i = 1
    while i < 8 and f >= p[i]: i += 1
    d = (p[i] - p[i - 1]) << 3; r = (((f - p[i - 1]) << 11) + (d >> 1)) // d if d else 0
    return (v[i - 1] + (((r * (v[i] - v[i - 1])) & 0xffffffff) >> 8)) & 0xffff


def limits(mem, f16, kind, photo, lens=0, own=(0xffff, 0xffff)):
    """(live view word, exposure word) as Sony's two routines work them out; None = no limits worked out for this kind of lens."""
    w = u32(mem, 0x4614, 0xab8); cap, k = w & 0xffff, w >> 16; kf = f16 * k >> 12 & 0xffff
    if kind == 4:
        t = max(lens, look(*table(mem), f16) * 10 & 0xffff)
        return (min(t, kf), t) if photo else (min(t - (t * 0x32 >> 8), cap, kf, *own), t)
    if kind == 5: return (kf, kf) if photo else (min(cap, kf, *own), kf)
    return None


class Loader(CoreSim):
    cam = None

    def call(self, fn):
        mu = self.mu
        mu.reg_write(UC_ARM_REG_R0, self.REC); mu.reg_write(UC_ARM_REG_SP, self.sp); mu.reg_write(UC_ARM_REG_LR, self.stop | 1)
        mu.ctl_flush_tb(); mu.reg_write(UC_ARM_REG_CPSR, mu.reg_read(UC_ARM_REG_CPSR) & ~0x0600FC00)
        self.cam.run(self.BASE + fn, self.stop)
        return mu.reg_read(UC_ARM_REG_R0)

    def call_mod(self, off, arg):
        mu = self.mu
        mu.reg_write(UC_ARM_REG_R0, arg); mu.reg_write(UC_ARM_REG_SP, self.sp); mu.reg_write(UC_ARM_REG_LR, self.stop | 1)
        self.cam.run(self.code_va + off, self.stop)


class Clock:
    """The camera's time, shared by all mods of one camera."""
    def __init__(self, mem): self.now, self.mem, self.cams, self.f16, self.photo = 0, mem, [], 35 * 16, 0

    def core(self):
        r = limits(self.mem, self.f16, u32(self.mem, 0x431f, 0xb50), self.photo)
        struct.pack_into('<H', self.mem[0x4613], 0xfbe, self.f16)
        if r: struct.pack_into('<H', self.mem[0x4613], 0xfae, r[0]); struct.pack_into('<H', self.mem[0x4613], 0xfba, r[1])

    def pass_(self, ms):
        end = self.now + ms
        while True:
            todo = [c for c in self.cams if c.th and c.th['alive'] and not c.frozen and c.th['wake'] <= end]
            if not todo: break
            c = min(todo, key=lambda c: c.th['wake']); self.now = max(self.now, c.th['wake']); self.core(); c.slice()
        self.now = end; self.core()


class Cam:
    B, END, UISP, THSP, THEND, STUB = 0x50000000, 0x5001f000, 0x5001e000, 0x50018000, 0x5001f100, 0x0e000000

    def __init__(s, build, clock, nomem=(), thread_err=0, lib_ok=True):
        raw = next((SRC / build / 'build').glob('*.mod')).read_bytes(); s.sy = json.loads((SRC / build / 'build/symbols.json').read_text())['symbols']
        s.csz = struct.unpack_from('<I', raw, 44)[0]; code = raw[68:68 + s.csz]; hdr = struct.unpack_from('<III32sIIIIII', raw, 0)
        s.modname = hdr[3].split(b'\0')[0].decode(); s.bss = s.B + (s.sy['__smod_bss'] & ~1); bss_len, on, off = hdr[6], hdr[7], hdr[8]; s.bsslen = bss_len; assert hdr[9] == 0
        s.clock, s.mem, s.nomem, s.thread_err = clock, clock.mem, set(nomem), thread_err; clock.cams.append(s)
        s.th, s.frozen, s.why, s.inth, s.maps, s.w, s.log, s.stuck = None, False, None, False, 0, [], '', {}
        u = s.u = Uc(UC_ARCH_ARM, UC_MODE_THUMB); u.mem_map(s.B, 0x20000); u.mem_write(s.B, code)
        for a in AT.values(): u.mem_map(a, 0x1000)
        u.mem_map(0x063c1000, 0x4000); u.mem_write(0x063c1000, LIB[0x101000:0x105000] if lib_ok else bytes(0x4000))        # the jump table of libObj.so
        u.mem_map(0x0752b000, 0x2000); u.mem_write(0x0752c4cc, struct.pack('<I', s.STUB)); u.mem_write(0x0752b8f4, struct.pack('<I', s.STUB + 0x10))
        u.mem_map(s.STUB, 0x1000)
        for a in (0, 0x10): u.mem_write(s.STUB + a, struct.pack('<2I', 0xef000000, 0xe12fff1e))                              # svc #0 ; bx lr
        u.hook_add(UC_HOOK_INTR, s._svc); u.hook_add(UC_HOOK_MEM_WRITE, s._wr, begin=0x60000000, end=0x6005ffff)
        u.hook_add(UC_HOOK_MEM_READ, s._rd, begin=0x60000000, end=0x6005ffff)
        s.core = Loader(u, s.END, s.UISP, s.modname, s.B, s.csz, bss_len, on, off, hdr[2]); s.core.cam = s
        n = raw.find(b'SMNU'); cnt = raw[n + 4]; s.opts = [raw[n + 12 + 136 * i + 1] for i in range(cnt)]; s.cfgoff = struct.unpack_from('<I', raw, n + 8)[0]
        s.option(s.opts)

    # ---- the camera core's pages: what "stuck" names keeps its old bytes whatever is written
    def _rd(s, u, t, a, n, v, _):
        for (p, o), b in s.stuck.items():
            if AT[p] + o < a + n and a < AT[p] + o + len(b): u.mem_write(AT[p] + o, b)

    def _wr(s, u, t, a, n, v, _):
        p = PAGES[(a - 0x60000000) >> 16]; s.w.append((s.clock.now, p, a & 0xfff, n, v & (1 << 8 * n) - 1, 'thread' if s.inth else 'page'))

    def _in(s):
        for p, a in AT.items(): s.u.mem_write(a, bytes(s.mem[p]))

    def _out(s):
        for p, a in AT.items(): s.mem[p][:] = s.u.mem_read(a, 0x1000)
        for (p, o), b in s.stuck.items(): s.mem[p][o:o + len(b)] = b

    def stick(s, page, off, n): s.stuck[page, off] = bytes(s.mem[page][off:off + n])

    # ---- system calls
    def _svc(s, u, i, _):
        pc = u.reg_read(UC_ARM_REG_PC)
        if s.core.owns(pc): return s.core.svc(u)
        r = [u.reg_read(x) for x in REGS]; ret = 0
        if s.STUB <= pc < s.STUB + 0x10:
            assert r[1] == 0 and not s.inth
            if s.thread_err: ret = s.thread_err
            else: assert not (s.th and s.th['alive']); s.th = dict(fn=r[2], arg=r[3], ctx=None, alive=True, wake=s.clock.now); u.mem_write(r[0], struct.pack('<I', 0x77))
            return u.reg_write(UC_ARM_REG_R0, ret)
        if s.STUB + 0x10 <= pc < s.STUB + 0x20: assert r[0] == 0x77; return u.reg_write(UC_ARM_REG_R0, 0)
        n = u.reg_read(UC_ARM_REG_R7)
        if n == 5:
            name = bytes(u.mem_read(r[0], 40)).split(b'\0')[0]; ret = 9 if name == b'/dev/mem' else 10
            if ret == 9: assert r[1] & 0x101000 == 0                                      # cached, never O_SYNC
        elif n == 192:
            assert r[1] == 0x1000 and r[3] == 1 and r[4] == 9
            if r[5] in s.nomem: ret = 0xfffffff3
            else: ret = AT[r[5]]; s.maps += 1; assert r[2] == 1 or r[5] in (0x4614, 0x4702)
        elif n == 91: assert r[0] in AT.values(); s.maps -= 1
        elif n == 4: ret = r[2]; s.log += bytes(u.mem_read(r[1], r[2])).decode()
        elif n == 144: ret = 0 if s.core.mapped(r[0], r[1]) else 0xfffffff4
        elif n == 162:
            sec, ns = struct.unpack('<2I', u.mem_read(r[0], 8)); s.why = sec * 1000 + ns // 1000000; u.reg_write(UC_ARM_REG_R0, 0); u.emu_stop(); return
        elif n != 6: raise AssertionError(n)
        u.reg_write(UC_ARM_REG_R0, ret)

    # ---- running: the menu's thread (run) and the mod's own thread (slice)
    def run(s, pc, stop):
        s._in()
        while True:
            s.why = None; s.u.emu_start(pc | 1, stop); s._out()
            if s.why is None: assert s.u.reg_read(UC_ARM_REG_PC) == stop; return
            ctx = s.u.context_save(); s.clock.pass_(s.why); s._in(); s.u.context_restore(ctx); pc = s.u.reg_read(UC_ARM_REG_PC)

    def slice(s):
        t = s.th; u = s.u; keep = u.context_save(); s._in()
        if t['ctx'] is None:
            for r, v in ((UC_ARM_REG_R0, t['arg']), (UC_ARM_REG_SP, s.THSP), (UC_ARM_REG_LR, s.THEND | 1)): u.reg_write(r, v)
            pc = t['fn']
        else: u.context_restore(t['ctx']); pc = u.reg_read(UC_ARM_REG_PC)
        s.why = None; s.inth = True; u.emu_start(pc | 1, s.THEND); s.inth = False; s._out()
        if s.why is None: assert u.reg_read(UC_ARM_REG_PC) == s.THEND; t['alive'] = False
        else: t['wake'] = s.clock.now + s.why; t['ctx'] = u.context_save()
        s.why = None; u.context_restore(keep)

    # ---- what a person does
    def press(s):
        if not s.core.byte(0x8d): s.u.mem_write(s.B + s.csz, bytes(s.bsslen)); s.u.mem_write(s.bss, bytes(s.opts))          # an ON: the loader clears the mod's data and puts the settings there
        return s.core.press()
    def page(s): return s.core.state(), s.core.name()
    def option(s, v):
        s.opts = list(v); s.u.mem_write(s.bss, bytes(s.opts))
        if s.cfgoff and s.core.byte(0x8d): s.core.call_mod(s.cfgoff & ~1, 2)
