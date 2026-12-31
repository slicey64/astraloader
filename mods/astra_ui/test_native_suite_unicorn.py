#!/usr/bin/env python3
"""Execute the rebuilt core's MAPI and AstraUI's stock-menu/AST1 handoff offline."""
import importlib.util
from pathlib import Path
import struct
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_PC

HERE=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('astra_tests',HERE/'test_astra_ui_unicorn.py')
t=importlib.util.module_from_spec(spec); spec.loader.exec_module(t)
CORE=HERE.parents[1]/'companion_v097/components/core.bin'
SYMS=HERE.parents[1]/'companion_v097/src/mods_control/mlv2_core/build_ilce7m3/symbols.json'

def native_core(m):
    import json
    syms=json.loads(SYMS.read_text())
    base,ctx,shim=0x20000000,0x21000000,t.DATA+0xc000
    raw=CORE.read_bytes(); payload=raw[20:]
    m.u.mem_map(base,(len(payload)+4095)&~4095); m.u.mem_write(base,payload)
    m.u.mem_map(ctx,0x20000)
    m.u.mem_write(ctx,struct.pack('<III',0x58544332,6,2))
    # Seed two real core Mod entries; native callbacks read this exact layout.
    for idx,name in enumerate((b'AstraUI',b'Open Gate 3:2')):
        at=ctx+0x528+idx*0x670
        m.u.mem_write(at,name.ljust(32,b'\0'))
        m.u.mem_write(at+0xac,bytes((2,0 if idx else 1,0,0x20 if idx else 0,0,1)))
        if idx:
            m.u.mem_write(at+0x214,bytes((1,0)))
            sub=at+0x224
            m.u.mem_write(sub,bytes((2,0,0,0))+b'Mode'.ljust(24,b'\0'))
            m.u.mem_write(sub+0x1c,b'Off'.ljust(18,b'\0')+b'Top'.ljust(18,b'\0'))
    m.u.mem_write(m.cmd+0x2800,struct.pack('<I',shim))
    m.u.mem_write(shim,struct.pack('<11I',0x4853324d,struct.unpack_from('<I',raw,12)[0],base,1,ctx,0,0,0,0x3159414c,(m.view-0x155e6000)&0xffffffff,(m.cmd-0x05660000)&0xffffffff))
    # Stop as soon as core_init has stored the final MAPI function pointer.
    def published(u,*_):
        if struct.unpack('<II',u.mem_read(shim+0x100,8))==(0x4950414d,1) and struct.unpack('<I',u.mem_read(shim+0x120,4))[0]==base+syms['mapi_action']:
            u.emu_stop()
    stop=m.u.hook_add(UC_HOOK_CODE,published,begin=base,end=base+len(payload)-1)
    m.u.reg_write(UC_ARM_REG_SP,t.STACK+0xff00); m.u.reg_write(UC_ARM_REG_LR,t.STOP|1)
    m.u.reg_write(UC_ARM_REG_R0,shim)
    m.u.emu_start(base|1,t.STOP,count=100000)
    m.u.hook_del(stop)
    assert struct.unpack('<II',m.u.mem_read(shim+0x100,8))==(0x4950414d,1)
    return shim

def test(obj_delta,view_delta):
    m=t.Machine(obj_delta,view_delta)
    shim=native_core(m)
    m.stock_menu=1
    m.call('astra_life',1)
    assert any('MAPI_BOUND' in x for x in m.logs)
    assert m.call('astra_should_skip')==0
    before=len(m.forwarded)
    m.event(0x15010110,1,0,200); m.event(0x15010110,0,1,210)
    assert len(m.forwarded)==before+2
    m.call('astra_post_render')
    m.stock_menu=0; m.now=220
    m.call('astra_post_render')
    assert m.call('astra_should_skip')==1
    ast=t.HUB+0x200
    assert struct.unpack('<II',m.u.mem_read(ast,8))==(0x31545341,1)
    assert bytes(m.u.mem_read(ast+8,1))==b'\1'
    assert m.call('astra_registry_count',m.state,3)==1
    api=struct.unpack('<9I',m.u.mem_read(shim+0x100,36))
    buf=t.DATA+0x9800
    assert m.call(api[2])==2
    m.u.mem_write(t.STACK+0xff00,struct.pack('<I',buf+40))
    assert m.call(api[4],1,0,buf,buf+32)==1
    assert t.cstring(m.u,buf)==b'Mode' and bytes(m.u.mem_read(buf+32,2))==bytes((0,2))
    assert m.call(api[5],1,0,1,buf+40)==1 and t.cstring(m.u,buf+40)==b'Top'
    assert m.call(api[7],1,0,1)==1
    assert bytes(m.u.mem_read(0x21000000+0x528+0x670+0x218,1))==b'\1'

    # Publish Open Gate Top (dsq=2), Centred 3:2 (dsq=1), Desqueeze Off (dsq=0), and Deactivate (og_live=0)!
    m.movie=1
    st=m.read_state(); st.mode=1; st.valid|=1; m.write_state(st)
    m.u.mem_write(ast+120,bytes((1,1,2,0)))
    m.now=400; m.call('astra_post_render')
    assert struct.unpack('<HH',m.u.mem_read(ast+14,4))==(0,426)
    assert m.read_state().og_top==1 and m.read_state().og_live==1
    m.u.mem_write(ast+120,bytes((1,1,1,0)))
    m.now=420; m.call('astra_post_render')
    assert struct.unpack('<HH',m.u.mem_read(ast+14,4))==(26,454)
    assert m.read_state().og_top==2 and m.read_state().og_live==1
    # Desqueeze Off while Open Gate live -> standard 16:9 bars
    m.u.mem_write(ast+120,bytes((1,1,0,0)))
    m.now=425; m.call('astra_post_render')
    assert struct.unpack('<HH',m.u.mem_read(ast+14,4))==(55,426)
    assert m.read_state().og_top==0 and m.read_state().og_live==1
    # Deactivating Open Gate MUST immediately swap UI back (zero self-latch!)
    m.u.mem_write(ast+120,bytes((0,0,0,0)))
    m.now=430; m.call('astra_post_render')
    assert struct.unpack('<HH',m.u.mem_read(ast+14,4))==(55,426)
    assert m.read_state().og_top==0 and m.read_state().og_live==0
    # Re-enable Top to confirm clean round-trip
    m.u.mem_write(ast+120,bytes((1,1,2,0)))
    m.now=435; m.call('astra_post_render')
    assert m.read_state().og_top==1 and m.read_state().og_live==1
    # A picker owns input in Live View, including MENU, without opening Astra.
    m.u.mem_write(ast+18,b'\2')
    before=len(m.forwarded)
    m.event(0x15010110,1,0,450); m.event(0x15010110,0,1,460)
    assert len(m.forwarded)==before+2 and m.read_state().view==0
    m.u.mem_write(ast+18,b'\0')
    # Stock Escape releases the display as soon as the stock menu is reported.
    m.stock_menu=1; m.now=600; m.call('astra_post_render')
    assert m.call('astra_should_skip')==0 and bytes(m.u.mem_read(ast+8,1))==b'\0'
    m.stock_menu=0; m.now=601; m.call('astra_post_render')
    assert m.call('astra_should_skip')==1
    m.call('astra_life',0)
    assert bytes(m.u.mem_read(ast+8,1))==b'\0'
    print(f'PASS native MAPI, stock Menu startup/escape, slot 0, AST1, Open Gate Top, modal yield obj={obj_delta:#x} view={view_delta:#x}')

if __name__=='__main__':
    for pair in ((0,0),(0x1000000,-0x1000000),(-0x253000,0x300000)): test(*pair)
