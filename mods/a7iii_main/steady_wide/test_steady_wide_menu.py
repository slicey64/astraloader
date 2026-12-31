#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""SteadyWide.mod as a file in Sony's real 4.04 menu code: the loader finds it, checks it, moves its two library addresses to where libObj.so lies in this run,
shows the page with the two settings, and hands every change to the mod. The mod's own thread does not run here (test_steady_wide_unicorn.py does that).
Uses the loader's own harness (src/loader_big/test/test_big.py), so it needs that build. CORE_BIN = the loader."""
import os, struct, sys
from pathlib import Path
H = Path(__file__).resolve().parent; LAB = H.parents[2]; sys.path[:0] = [str(H), str(H.parent / 'mod_common')]
import core_sim
from wide_sim import start_memory, PAGES, LIB, SV, SP, WORD0, u32, table
src = (LAB / 'dev/src/loader_big/test/test_big.py').read_text(); sys.argv = ['x', str(core_sim.CORE_BIN)]
G = {'__name__': 'harness'}; exec(compile(src[:src.index('t0 = time.time()')], 'test_big', 'exec'), G)
Menu, A, HG = G['Cam'], G['A'], G['G']; ROWS, STRIDE, LABEL, VALUE, MENU, PAGE, VB, OI = (G[k] for k in ('ROWS', 'STRIDE', 'LABEL', 'VALUE', 'MENU', 'PAGE', 'VB', 'OI')); OB = HG['OB']
RAW = (H / 'build/SteadyWide.mod').read_bytes(); CODE = struct.unpack_from('<I', RAW, 44)[0]; API = __import__('json').loads((H / 'build/symbols.json').read_text())['symbols']['sw_api']


class Cam(Menu):
    """The loader's menu harness + the camera core's memory behind /dev/mem + the two entries of libObj.so."""
    def __init__(s, **k):
        s.mem, s.at, s.threads, s.naps = start_memory(), {}, 0, 0
        super().__init__({'/tmp_bt/mods/SteadyWide.mod': RAW}, libobj=True, **k); m = s.m
        for p in range(0x101000, 0x105000, 0x1000): m.mem_map(OB + p, 0x1000); m.mem_write(OB + p, LIB[p:p + 0x1000])
        m.mem_map(OB + 0x126B000, 0x2000); m.mem_map(0x0E000000, 0x1000); m.mem_write(0x0E000000, struct.pack('<4I', 0xef000000, 0xe12fff1e, 0xef000000, 0xe12fff1e))
        m.mem_write(OB + 0x126C4CC, struct.pack('<I', 0x0E000000)); m.mem_write(OB + 0x126B8F4, struct.pack('<I', 0x0E000008))

    def code_va(s): return s.u32(s.rec(0) + 0x9C)

    def C(s):
        for a in range(HG['MMAP0'], s.mm, 0x1000):
            try:
                if s.m.mem_read(a, 4) == b'2CTX' and s.u32(a + 4) == core_sim.VERSION: return a
            except G['uc'].UcError: pass
    def rec(s, i): return s.C() + core_sim.REC0 + core_sim.REC_SIZE * i

    def syscall(s, m, intno, x):
        r = [m.reg_read(getattr(A, f'UC_ARM_REG_R{i}')) for i in range(8)]; out = lambda v: m.reg_write(A.UC_ARM_REG_R0, v & 0xFFFFFFFF); pc = m.reg_read(A.UC_ARM_REG_PC)
        if 0x0E000000 <= pc < 0x0E000008:
            assert r[2] == s.code_va() + SW | 1 and r[1] == 0; s.threads += 1; m.mem_write(r[0], struct.pack('<I', 0x55)); return out(0)
        if 0x0E000008 <= pc < 0x0E000010: assert r[0] == 0x55; return out(0)
        if r[7] == 5 and s.cstr(r[0]) == '/dev/mem': return out(900)
        if r[7] == 6 and r[0] == 900: return out(0)
        if r[7] == 192 and r[4] == 900:
            a = s.mm; m.mem_map(a, 0x1000); s.mm += 0x2000; m.mem_write(a, bytes(s.mem[r[5]])); s.at[a] = r[5]; return out(a)
        if r[7] == 91 and r[0] in s.at: s.sync(); m.mem_unmap(r[0], 0x1000); del s.at[r[0]]; return out(0)
        if r[7] == 144:
            try: m.mem_read(r[0], r[1]); return out(0)
            except G['uc'].UcError: return out(-12)
        if r[7] == 162:
            s.naps += 1; b = s.code_va() + CODE
            if s.u32(b + 8) == 0: m.mem_write(b + 12, bytes(4))                     # OFF waits for the thread: here it is gone at once
            return out(0)
        super().syscall(m, intno, x)

    def sync(s):
        for a, p in s.at.items(): s.mem[p][:] = s.m.mem_read(a, 0x1000)

    def row(s, r): s.m.mem_write(PAGE, struct.pack('<3I', 7, 1, r)); s.enter(0, r); s.sync()


SW = __import__('json').loads((H / 'build/symbols.json').read_text())['symbols']['sw_watch'] & ~1
print('loader', core_sim.SHA[:12], '- libObj.so at', hex(OB), 'instead of 0x62c0000')
c = Cam(); c.open_menu(); assert c.count() == 1; top = c.draw(0); print('list:', top[0]); assert top[0][0] == 'Steady Wide' and top[0][1].startswith('OFF')
c.row(0); page = c.draw(0); print('page:', [x for x in page if x[0]]); names = [x[0] for x in page]
assert ('Live view and video', '1.5x') in page and ('Photos', '1.5x') in page; on, v, p = 1, names.index('Live view and video'), names.index('Photos')
c.row(on); page = c.draw(0); print('ON  :', page[on]); assert page[on][1] == 'ON' and c.threads == 1
words = [c.u32(c.code_va() + API + 4 * i) for i in range(2)]; assert words == [OB + 0x10430C, OB + 0x101D7C], [hex(x) for x in words]; print('the two library addresses were moved to', [hex(x) for x in words])
assert u32(c.mem, 0x4614, 0xab8) == 2011 << 16 | 750 and table(c.mem)[0] == [2, 14, 57, 75, 75, 90, 108, 98, 75]; bss = c.code_va() + CODE; seen = []
for i in range(4): c.row(v); seen.append((c.draw(0)[v][1], c.m.mem_read(bss, 1)[0]))
for i in range(4): c.row(p); seen.append((c.draw(0)[p][1], c.m.mem_read(bss + 1, 1)[0]))
print('settings while ON:', seen); assert [x[1] for x in seen] == [2, 3, 0, 1] * 2 and [x[0] for x in seen] == ['2x', 'Max, 80% of photo', 'Sony', '1.5x', '2x', 'Max', 'Sony', '1.5x']
c.row(on); print('OFF :', c.draw(0)[on]); assert c.draw(0)[on][1] == 'OFF' and u32(c.mem, 0x4614, 0xab8) == WORD0 and table(c.mem) == (SV, SP) and not c.at
struct.pack_into('<I', c.mem[0x431f], 0xb50, 5); c.row(on); print('ON with an adapted lens:', c.draw(0)[on]); assert c.draw(0)[on][1] == 'ERR'; c.row(on); assert c.draw(0)[on][1] == 'OFF'
c.mem[0x431f][0xb50] = 4; c.row(v); c.row(v); c.row(on); assert c.draw(0)[on][1] == 'ON' and u32(c.mem, 0x4614, 0xab8) == 8041 << 16 | 750; c.row(on); assert c.draw(0)[on][1] == 'OFF'; print('set while OFF, then ON: the setting counts')
d = Cam(); d.files['/proc/self/maps'] = b''; d.open_menu(); print('libObj.so not found: %d mods in the list,' % d.count(), d.draw(0)[0]); assert (d.count() == 0 or d.draw(0)[0][1].startswith('ERR')) and d.threads == 0
b = bytearray(RAW); b[200] ^= 1; e = Cam(); e.files['/tmp_bt/mods/SteadyWide.mod'] = bytes(b); e.open_menu(); e.draw(0); e.row(0); e.row(1); print('a damaged file, pressed ON:', e.draw(0)[1]); assert e.draw(0)[1][1] == 'ERR' and e.threads == 0 and u32(e.mem, 0x4614, 0xab8) == WORD0
print(c.files['/tmp_bt/mods/steady_wide.log'].decode()); print('all passed')
