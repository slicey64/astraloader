#!/usr/bin/env python3
"""Offline ARM tests for the shared GPU pickers. Physical appliers are intercepted."""
import json
import os
from pathlib import Path
import struct
import sys
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE, UC_HOOK_INTR
import unicorn.arm_const as A

ROOT=Path(__file__).resolve().parent
FW=Path(os.environ.get('A7M3_FW_LIB','/Users/brennanprice/a7iii/fw_unpacked/firmware.tar_unpacked/0700_part_image/dev/nflasha15_unpacked/lib'))
BASE,STACK,STOP,GE,CV,HUB,EV,FS=0x50000000,0x51000000,0x51010000,0x54000000,0x54010000,0x54020000,0x54030000,0x55000000
REGS=[A.UC_ARM_REG_R0,A.UC_ARM_REG_R1,A.UC_ARM_REG_R2,A.UC_ARM_REG_R3]

class Picker:
    def __init__(self,kind,shift,vfs=None):
        self.kind=kind; self.film=kind=='film_sims_3d'
        self.vfs=vfs or {}
        self.heap_next=0x60000000; self.heap_maps={}
        self.fds={}; self.next_fd=20
        self.u=u=Uc(UC_ARCH_ARM,UC_MODE_THUMB)
        folder=ROOT/'src'/kind/'build'
        raw=next(folder.glob('*.mod')).read_bytes()
        with (folder/(kind+'.elf')).open('rb') as f:
            self.syms={s.name:s['st_value'] for s in ELFFile(f).get_section_by_name('.symtab').iter_symbols()}
        size=struct.unpack_from('<I',raw,44)[0]; nh=struct.unpack_from('<I',raw,64)[0]
        start=68+40*nh; image=bytearray(raw[start:start+size]); tail=raw[start+size:]
        magic,nlib,nrel=struct.unpack_from('<IHH',tail); assert magic==0x31434c52
        for i in range(nrel):
            ent=struct.unpack_from('<I',tail,8+32*nlib+4*i)[0]
            off=ent&0xffffff
            v=struct.unpack_from('<I',image,off)[0]; struct.pack_into('<I',image,off,(v+shift)&0xffffffff)
        self.obj=0x062c0000+shift; self.view=0x1436c000+shift
        u.mem_map(BASE,(size+0x10000+4095)&~4095); u.mem_write(BASE,bytes(image))
        u.mem_map(self.obj,0x900000)
        for p in (STACK,STOP,GE,CV,HUB,EV,FS): u.mem_map(p,0x10000 if p==STACK else 4096)
        for p in ((self.obj+0x614ca8+0xcde788)&~4095,(self.view+0x2ef584)&~4095,(self.view+0x2f2fcc)&~4095): u.mem_map(p,4096)
        obj=(FW/'libObj.so').read_bytes(); view=(FW/'viewUnified2.so').read_bytes()
        for off,n in ((0x5e1426,16),(0x614ca8,32),(0x865224,16),(0x8f9052,16),(0x8f903c,16),(0x8f9010,16),(0x8f8fe4,16)):
            u.mem_write(self.obj+off,obj[off:off+n])
        u.mem_write(self.view+0x2ef584,view[0x2ef584:0x2ef594])
        u.mem_write(self.view+0x2f2fcc,view[0x2f2fcc:0x2f2fe0])
        u.mem_write(GE+0x22c,struct.pack('<I',HUB+0x41)); u.mem_write(GE+0x231,b'\1')
        u.mem_write(HUB,struct.pack('<II',0x31485250,0))
        u.mem_write(HUB+0x200,struct.pack('<II',0x31545341,1))
        u.mem_write(HUB+0x208,bytes((1,0,1,0,0,0))+struct.pack('<HHBB',0,426,0,0))
        self.ms=100; self.playback=0; self.stock=0; self.upm=[]; self.rects=[]; self.paint=[]; self.applied=[]; self.wakes=0; self.syscalls=[]
        u.hook_add(UC_HOOK_INTR,self.intr)
        def hook(addr,fn): u.hook_add(UC_HOOK_CODE,fn,begin=addr&~1,end=addr&~1)
        hook(self.obj+0x5e1078,lambda *_:self.ret(GE))
        hook(self.obj+0x60dfb0,lambda *_:self.ret(CV))
        for off in (0x611fb4,0x6120e8,0x61211e): hook(self.obj+off,lambda *_:self.ret())
        hook(self.obj+0x812344,self.fill)
        hook(self.obj+0x865224,self.wake)
        hook(self.view+0x2ef584,lambda *_:self.ret(self.playback))
        hook(self.view+0x2f2fcc,lambda *_:self.ret(self.stock))
        hook(self.obj+0x8f9052,self.upm_gen)
        for off in (0x8f903c,0x8f9010,0x8f8fe4):
            hook(self.obj+off,lambda u,a,*_:self.upm_call(a))
        hook(BASE+(self.syms['apply_3d_look' if self.film else 'apply_recipe']&~1),self.apply)
        if not self.film: hook(BASE+(self.syms['rl_original_event_push']&~1),lambda *_:self.ret(0x1234))
    def upm_gen(self,*_):
        self.u.mem_write(self.u.reg_read(A.UC_ARM_REG_R1),struct.pack('<I',123))
        self.upm.append('generate'); self.ret()
    def upm_call(self,addr):
        self.upm.append(addr-self.obj); self.ret()
    def ret(self,v=0):
        self.u.reg_write(A.UC_ARM_REG_R0,v); self.u.reg_write(A.UC_ARM_REG_PC,self.u.reg_read(A.UC_ARM_REG_LR))
    def fill(self,*_):
        r1,r2=(self.u.reg_read(x) for x in REGS[1:3])
        rect=struct.unpack('<hhhh',self.u.mem_read(r2,8)); self.rects.append(rect)
        self.paint.append((*rect,*bytes(self.u.mem_read(r1,4))))
        self.ret()
    def wake(self,*_): self.wakes+=1; self.ret()
    def apply(self,*_): self.applied.append(self.u.reg_read(A.UC_ARM_REG_R0)); self.ret()
    def intr(self,u,*_):
        nr=u.reg_read(A.UC_ARM_REG_R7); self.syscalls.append(nr); ret=0
        if nr==263:
            u.mem_write(u.reg_read(A.UC_ARM_REG_R1),struct.pack('<II',self.ms//1000,(self.ms%1000)*1000000))
        elif nr==5:
            ptr=u.reg_read(A.UC_ARM_REG_R0)
            path=bytes(u.mem_read(ptr,160)).split(b'\0',1)[0].decode('ascii','replace')
            if path=='/dev/mem':
                ret=(-2)&0xffffffff
            elif path in self.vfs:
                fd=self.next_fd; self.next_fd+=1
                val=self.vfs[path]
                if isinstance(val,dict):
                    self.fds[fd]=('dir',list(val.keys()),0)
                else:
                    self.fds[fd]=('file',val,0)
                ret=fd
            elif path.startswith('/tmp_bt/luts') or path.startswith('/tmp_bt/presets'):
                ret=(-2)&0xffffffff
            else:
                ret=10
        elif nr==3:
            fd,buf,cnt=(u.reg_read(r) for r in REGS[:3])
            ent=self.fds.get(fd)
            if ent and ent[0]=='file':
                data,pos=ent[1],ent[2]
                chunk=data[pos:pos+cnt]
                if chunk: u.mem_write(buf,chunk)
                self.fds[fd]=('file',data,pos+len(chunk))
                ret=len(chunk)
            else:
                ret=0
        elif nr==217:
            fd,buf,cnt=(u.reg_read(r) for r in REGS[:3])
            ent=self.fds.get(fd)
            if ent and ent[0]=='dir':
                names,idx=ent[1],ent[2]
                out=bytearray()
                while idx<len(names):
                    nm=names[idx].encode('ascii')+b'\0'
                    reclen=(19+len(nm)+7)&~7
                    if len(out)+reclen>cnt: break
                    rec=struct.pack('<QqHB',idx+1,idx+1,reclen,8)+nm
                    rec+=b'\0'*(reclen-len(rec))
                    out.extend(rec); idx+=1
                if out: u.mem_write(buf,bytes(out))
                self.fds[fd]=('dir',names,idx)
                ret=len(out)
            else:
                ret=0
        elif nr==192:
            length=(u.reg_read(A.UC_ARM_REG_R1)+4095)&~4095
            if length==0: length=4096
            addr=self.heap_next; self.heap_next+=length+0x1000
            u.mem_map(addr,length); u.mem_write(addr,b'\0'*length)
            self.heap_maps[addr]=length
            ret=addr
        elif nr==91:
            addr=u.reg_read(A.UC_ARM_REG_R0)
            if addr in self.heap_maps:
                u.mem_unmap(addr,self.heap_maps.pop(addr))
            ret=0
        elif nr==6:
            fd=u.reg_read(A.UC_ARM_REG_R0)
            self.fds.pop(fd,None)
            ret=0
        elif nr not in (4,162): raise AssertionError(('unexpected syscall',nr))
        u.reg_write(A.UC_ARM_REG_R0,ret)
    def call(self,name,*args):
        addr=BASE+self.syms[name] if isinstance(name,str) else name
        for reg,v in zip(REGS,(*args,0,0,0,0)): self.u.reg_write(reg,v)
        self.u.reg_write(A.UC_ARM_REG_SP,STACK+0xff00); self.u.reg_write(A.UC_ARM_REG_LR,STOP|1)
        self.u.emu_start(addr|1,STOP,count=4000000)
        assert self.u.reg_read(A.UC_ARM_REG_PC)==STOP, name
        return self.u.reg_read(A.UC_ARM_REG_R0)
    def read(self,off,n): return bytes(self.u.mem_read(HUB+0x200+off,n))
    def event(self,id):
        self.u.mem_write(EV,struct.pack('<II',0,id))
        return self.call('fs3d_event_filter',EV) if self.film else self.call('rl_event_push',0,EV,0)
    def test(self):
        owner=2 if self.film else 1; off=20 if self.film else 64
        prefix='fs3d' if self.film else 'rl'
        self.call(prefix+'_life',1)
        assert self.read(off,2)==b'\1\1' and self.read(18,1)==bytes((owner,))
        assert struct.unpack('<I',self.u.mem_read(HUB+8+4*owner,4))[0]==(BASE+self.syms[prefix+'_post_render_cb'])|1
        self.rects.clear(); self.call(prefix+'_post_render_cb')
        assert 1<len(self.rects)<=680
        assert all(0<=x and 358<=y and x+w<=640 and y+h<=426 for x,y,w,h in self.rects)
        peak=len(self.rects); applied=len(self.applied); calls=len(self.syscalls)
        before=self.wakes
        self.event(0x15010092)
        assert self.wakes==before+1 and len(self.applied)==applied and len(self.syscalls)==calls
        self.call(prefix+'_post_render_cb')
        assert len(self.applied)==applied+1
        # A stock menu remains visible and all keys pass through until it closes.
        self.u.mem_write(HUB+0x208,b'\0'); self.stock=1
        self.rects.clear(); self.ms+=15000
        self.call(prefix+'_post_render_cb'); assert not self.rects and self.read(off+1,1)==b'\1'
        result=self.event(0x15010092)
        assert result==(0 if self.film else 0x1234)
        self.stock=0; self.call(prefix+'_post_render_cb')
        assert self.read(off+1,1)==b'\1' and self.upm
        self.u.mem_write(HUB+0x208,b'\1')
        # Astra owns Menu/Fn. Pickers must yield without drawing.
        self.u.mem_write(HUB+0x209,b'\1')
        self.rects.clear(); self.event(0x15010092); self.call(prefix+'_post_render_cb')
        assert not self.rects
        self.u.mem_write(HUB+0x209,b'\0')
        self.event(0x15010112)
        assert self.read(18,1)==b'\0'
        op=struct.unpack('<I',self.read(off+36 if self.film else off+48,4))[0]
        assert op
        self.call(op); assert self.read(18,1)==bytes((owner,))
        self.ms+=9999; self.call(prefix+'_post_render_cb'); assert self.read(off+1,1)==b'\1'
        self.ms+=1; self.call(prefix+'_post_render_cb'); assert self.read(off+1,1)==b'\0'
        self.call(op); self.playback=1; self.call(prefix+'_post_render_cb')
        assert self.read(off+1,1)==b'\0' and self.read(18,1)==b'\0'
        self.playback=0
        if not self.film:
            # Test the actual PE guard against a simulated active Film Sims SHM page.
            self.u.mem_write(FS,struct.pack('<III',0x5a50434c,0,1))
            self.u.mem_write(BASE+self.syms['__smod_bss']+84,struct.pack('<I',FS))
            # The generated table marks at least one PE recipe. Probe each index.
            skipped=[i for i in range(77) if self.call('pe_guard',BASE+self.syms['__smod_bss'],i,1)!=i]
            assert skipped, 'no Picture Effect recipes were guarded'
        self.call(prefix+'_life',0)
        assert self.read(off,2)==b'\0\0' and self.read(18,1)==b'\0'
        assert self.read(off+36 if self.film else off+48,8)==bytes(8)
        assert struct.unpack('<I',self.u.mem_read(HUB+8+4*owner,4))[0]==0
        print(f'PASS {prefix}: shift={self.obj-0x062c0000:#x}, GPU peak={peak}, wake, queue, AST1, timeout, playback, OFF'+(' and PE guard' if not self.film else ''))

    def measure(self):
        prefix='fs3d' if self.film else 'rl'
        off=20 if self.film else 64
        self.call(prefix+'_life',1)
        setter=struct.unpack('<I',self.read(off+(40 if self.film else 52),4))[0]
        peak=0
        for idx in range(57 if self.film else 77):
            self.call(setter,idx)
            self.rects.clear(); self.paint.clear()
            self.call(prefix+'_post_render_cb')
            peak=max(peak,len(self.rects))
            assert len(self.rects)<=680
            assert all(0<=x and 358<=y and x+w<=640 and y+h<=426 for x,y,w,h in self.rects)
        self.call(prefix+'_life',0)
        print(f'PASS {prefix}: all {57 if self.film else 77} indices, peak {peak} fillRect calls')
        return peak
    def preview(self,index,path):
        prefix='fs3d' if self.film else 'rl'
        off=20 if self.film else 64
        self.call(prefix+'_life',1)
        setter=struct.unpack('<I',self.read(off+(40 if self.film else 52),4))[0]
        self.call(setter,index)
        self.rects.clear(); self.paint.clear(); self.call(prefix+'_post_render_cb')
        Path(path).write_text(''.join(' '.join(map(str,row))+'\n' for row in self.paint))
        self.call(prefix+'_life',0)

def main():
    for kind in ('film_sims_3d','recipe_lab'):
        for shift in (0,0x1000000): Picker(kind,shift).test()
        Picker(kind,0).measure()
if __name__=='__main__': main()
