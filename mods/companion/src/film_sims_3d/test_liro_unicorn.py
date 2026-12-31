#!/usr/bin/env python3
"""Execute the no-FPU LIRO image with synthetic RTOS state and original-call stubs."""
import os
from pathlib import Path
import struct
import subprocess
import tempfile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP, UC_ARM_REG_LR

HERE = Path(__file__).resolve().parent
BLOB = HERE/'build_liro/a7m3_color_hook.bin'
CODE, SHM, EC = 0x64864000, 0x64860000, 0x64729000
PARAM, COORD, ORIGINAL, STACK, STOP = 0x62000000, 0x62001000, 0x63000000, 0x70000000, 0x71000000


def offsets():
    fields = {
        's': ('zvp_color_shm_t', ['magic','mode','active_bank','orig_cap_fn','orig_live_fn',
             'orig_ec_dir','ec_dir_redirected','banks','stock_restores','matrix_writes','coef_writes','lut3d_writes']),
        'b': ('zvp_color_bank_t', ['generation','ch_mask','flags','photo_mat3x3','live_mat3x3',
             'photo_coef8','live_coef8','lut3d_hw','ec_rec_sub0','ec_rec_sub1']),
    }
    source = ['#include <stddef.h>', '#include <stdio.h>', '#include "zvp_color_shm.h"', 'int main(void) {']
    for prefix, (typ, names) in fields.items():
        for name in names:
            source.append(f'printf("{prefix}_{name} %zu\\n", offsetof({typ}, {name}));')
    source += ['printf("bank_size %zu\\n", sizeof(zvp_color_bank_t));', 'return 0;', '}']
    with tempfile.TemporaryDirectory(prefix='a7-liro-layout-') as tmp:
        c, exe = Path(tmp)/'layout.c', Path(tmp)/'layout'
        c.write_text('\n'.join(source))
        subprocess.run([os.environ.get('CC','clang'), '-I', str(HERE), str(c), '-o', str(exe)], check=True)
        return {k:int(v) for k,v in (line.split() for line in subprocess.check_output([exe],text=True).splitlines())}


def main():
    o = offsets()
    raw = BLOB.read_bytes()
    hdr = struct.unpack_from('<24I', raw)
    assert hdr[:4] == (0x5a504348, 1, CODE, SHM)
    u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    for base, size in ((CODE,0x4000),(SHM,0x4000),(EC,0x1000),(PARAM,0x10000),
                       (ORIGINAL,0x1000),(STACK,0x10000),(STOP,0x1000)):
        u.mem_map(base,size)
    u.mem_write(CODE,raw)
    u.mem_write(ORIGINAL,b'\x70\x47')  # bx lr
    def word(at, value=None):
        if value is None: return struct.unpack('<I',u.mem_read(at,4))[0]
        u.mem_write(at,struct.pack('<I',value))
    def sw(name, value=None): return word(SHM+o['s_'+name],value)
    def call(fn):
        u.reg_write(UC_ARM_REG_R0,PARAM+0x2000)
        u.reg_write(UC_ARM_REG_R1,PARAM)
        u.reg_write(UC_ARM_REG_SP,STACK+0xff00)
        u.reg_write(UC_ARM_REG_LR,STOP|1)
        u.emu_start(fn,STOP,count=100000)
    hits=[]
    u.hook_add(UC_HOOK_CODE,lambda *_: hits.append(1),begin=ORIGINAL,end=ORIGINAL)
    sw('magic',0x5a50434c)
    sw('orig_cap_fn',ORIGINAL|1); sw('orig_live_fn',ORIGINAL|1)
    word(PARAM+0x64,COORD)
    saved = bytes((i*7+3)&255 for i in range(0x100))
    u.mem_write(COORD,saved)
    ec_orig=[0 if i%9==0 else 0x63001000+4*i for i in range(72)]
    u.mem_write(SHM+o['s_orig_ec_dir'],struct.pack('<72I',*ec_orig))
    ec_start=0x647293a0
    u.mem_write(ec_start,struct.pack('<72I',*ec_orig))
    bank=SHM+o['s_banks']
    word(bank+o['b_generation'],1)
    word(bank+o['b_ch_mask'],15)
    word(bank+o['b_flags'],0)
    matrix=(1024,0,0,0,1024,0,0,0,1024)
    coef=(1,2,3,4,5,6,7,8)
    for kind in ('photo','live'):
        u.mem_write(bank+o['b_'+kind+'_mat3x3'],struct.pack('<9h',*matrix))
        u.mem_write(bank+o['b_'+kind+'_coef8'],struct.pack('<8h',*coef))
    sw('mode',1)
    call(hdr[5])  # sync EC directory
    ec_now=struct.unpack('<72I',u.mem_read(ec_start,288))
    assert ec_now==tuple((bank+o['b_ec_rec_sub1' if i&1 else 'b_ec_rec_sub0']) if v else 0
                         for i,v in enumerate(ec_orig))
    for fn in (hdr[6],hdr[13]):  # capture slot 0, live slot 0
        call(fn)
        assert struct.unpack('<9h',u.mem_read(COORD+0x50,18))==matrix
        assert struct.unpack('<8h',u.mem_read(COORD+0x36,16))==coef
        assert word(COORD+0x14)==bank+o['b_lut3d_hw']
        assert bytes(u.mem_read(COORD+0x0c,1))==b'\1'
    assert len(hits)==2, hits
    assert sw('matrix_writes')==2 and sw('coef_writes')==2 and sw('lut3d_writes')==2
    sw('mode',0)
    for _ in range(3): call(hdr[13])
    assert len(hits)==5 and sw('stock_restores')==1
    assert struct.unpack('<9h',u.mem_read(COORD+0x50,18))==struct.unpack_from('<9h',saved,0x50)
    assert struct.unpack('<8h',u.mem_read(COORD+0x36,16))==struct.unpack_from('<8h',saved,0x36)
    assert word(COORD+0x14)==struct.unpack_from('<I',saved,0x14)[0]
    assert struct.unpack('<72I',u.mem_read(ec_start,288))==tuple(ec_orig)
    print('PASS LIRO capture/live, original callbacks, matrix/coef/LUT, EC redirect and bypass restore')


if __name__=='__main__':
    main()
