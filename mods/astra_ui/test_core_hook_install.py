#!/usr/bin/env python3
"""Exercise rebuilt v0.9.7 core hook fixups and executable stores offline."""
import json
from pathlib import Path
import struct
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_INTR
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                               UC_ARM_REG_R7, UC_ARM_REG_SP, UC_ARM_REG_LR)

ROOT = Path(__file__).resolve().parents[3]
COMP = ROOT / 'source/companion_v097'
CORE = COMP / 'components/core.bin'
SYMS = COMP / 'src/mods_control/mlv2_core/build_ilce7m3/symbols.json'
MOD = Path(__file__).resolve().parent / 'build/AstraUI.mod'
CODE, DATA, TARGET, STACK, STOP = 0x10000000, 0x20000000, 0x30000000, 0x40000000, 0x50000000


def run(delta):
    payload = CORE.read_bytes()[20:]
    syms = json.loads(SYMS.read_text())
    raw = MOD.read_bytes()
    nh, = struct.unpack_from('<I', raw, 64)
    assert nh == 2
    for i in range(nh):
        addr, size, fix, orig, template = struct.unpack_from('<IBB2x16s16s', raw, 68 + 40*i)
        target = TARGET + (addr & 0xffe) + delta
        u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        for base, length in ((CODE, (len(payload)+4095)&~4095), (DATA, 0x4000),
                             (TARGET+delta, 0x2000), (STACK, 0x10000), (STOP, 0x1000)):
            u.mem_map(base, length)
        u.mem_write(CODE, payload)
        mod, hook, out = DATA, DATA+0x800, DATA+0x1000
        module = 0x12000000
        u.mem_write(mod+172, b'\x02')  # Mod.kind
        u.mem_write(mod+188, struct.pack('<I', module))  # Mod.addr
        u.mem_write(hook, struct.pack('<IBB2x16s16s', target, size, fix, orig, template))
        u.mem_write(target, orig[:size])
        calls = []
        def svc(mu, *_):
            nr = mu.reg_read(UC_ARM_REG_R7)
            a, b, c = (mu.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
            calls.append((nr, a, b))
            if nr == 242: mu.mem_write(c, struct.pack('<I', 15))
            assert nr in (241, 242, 0xf0002), hex(nr)
            mu.reg_write(UC_ARM_REG_R0, 0)
        u.hook_add(UC_HOOK_INTR, svc)
        def call(symbol, args):
            for reg, val in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2), args):
                u.reg_write(reg, val)
            u.reg_write(UC_ARM_REG_SP, STACK+0xff00)
            u.reg_write(UC_ARM_REG_LR, STOP|1)
            u.emu_start(CODE+syms[symbol], STOP, count=100000)
        call('hook_bytes', (mod, hook, out))
        expected = bytearray(template)
        if fix != 255:
            value, = struct.unpack_from('<I', expected, fix)
            struct.pack_into('<I', expected, fix, (value+module)&0xffffffff)
        assert bytes(u.mem_read(out, 16)) == expected
        call('patch_code_words', (target, out, size))
        assert bytes(u.mem_read(target, size)) == expected[:size]
        flush = [(a,b) for nr,a,b in calls if nr == 0xf0002]
        assert flush == [(target,target+size)]*4, flush
        assert any(nr == 241 for nr,_,_ in calls)
        print(f'PASS rebuilt core hook size={size} fix={fix}: fixup, ordered copy, 4 CPU flushes')


if __name__ == '__main__':
    for delta in (0, 0x100000, 0x200000):
        run(delta)
