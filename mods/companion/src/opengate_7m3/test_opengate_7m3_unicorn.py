#!/usr/bin/env python3
"""Exercise the actual OpenGate ARM tick and AST1 publication with the local MPR harness.
The complementary pasp suite executes Sony's real serializer and hook code.
"""
import struct
import unittest
import test_opengate_pasp_unicorn as p

class Cam(p.LibmprHarness):
    def _hk_intr(self,mu,intno,ud):
        if mu.reg_read(p.A.UC_ARM_REG_R7)==263:
            mu.mem_write(mu.reg_read(p.A.UC_ARM_REG_R1),struct.pack('<II',1,0))
            mu.reg_write(p.A.UC_ARM_REG_R0,0)
        else: super()._hk_intr(mu,intno,ud)

class OpenGateMailbox(unittest.TestCase):
    def test_publish_live_top_and_pending(self):
        cam=Cam(); u=cam.mu
        ge,hub=0x54000000,0x54002000
        u.mem_map(ge,4096); u.mem_map(hub,4096)
        u.mem_write(ge+0x22c,struct.pack('<I',hub+0x41))
        u.mem_write(hub,struct.pack('<II',0x31485250,0))
        u.mem_write(hub+0x200,struct.pack('<II',0x31545341,1))
        # ARM layout offsets from the target compiler's og_state record layout.
        b=cam.bss
        u.mem_write(b+200,struct.pack('<II',ge,1000))
        u.mem_write(b+16,b'\x0d'); u.mem_write(b+217,b'\1')
        u.mem_write(b+221,b'\2'); u.mem_write(b+223,b'\1')
        cam.call(p.MOD_ADDR+cam.syms['og_tick_cb'])
        self.assertEqual(bytes(u.mem_read(hub+0x200+120,4)),bytes((1,1,2,1)))
        u.mem_write(b+25,b'\1')
        cam.call(p.MOD_ADDR+cam.syms['og_tick_cb'])
        self.assertEqual(bytes(u.mem_read(hub+0x200+120,4)),bytes((1,0,2,1)))
        u.mem_write(b+217,b'\0')
        u.mem_write(hub+0x200+120,bytes(4))
        cam.call(p.MOD_ADDR+cam.syms['og_tick_cb'])
        self.assertEqual(bytes(u.mem_read(hub+0x200+120,4)),bytes(4))

if __name__=='__main__': unittest.main()
