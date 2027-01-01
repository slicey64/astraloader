#!/usr/bin/env python3
"""Offline AstraUI ARM/Thumb loader and lifecycle selftest."""
import json
import ctypes
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ui_test_common'))
from build import FW
from emulator_io import SelfMemory, read_self_iovec

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE, UC_HOOK_INTR
from unicorn.arm_const import (
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
    UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
    UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11,
    UC_ARM_REG_R12, UC_ARM_REG_R7, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_CPSR,
)

ROOT = Path(__file__).resolve().parent
META = ROOT / 'build/symbols.json'
MOD = ROOT / 'build/AstraUI.mod'
REF_BASE = 0x062c0000
REGS = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
        UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
        UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11,
        UC_ARM_REG_R12, UC_ARM_REG_SP, UC_ARM_REG_LR)

U32 = ctypes.c_uint32
class State(ctypes.LittleEndianStructure):
    _fields_ = ([(name, U32) for name in ('view tab row fn_slot grid waveform red_frame ev_meter opacity').split()] +
                [('fn_slots', U32 * 8), ('custom_buttons', U32 * 4)] +
                [(name, U32) for name in ('active usb skip_enabled dirty tick_ms draw_count ge valid mode recording iso '
                 'shutter_num shutter_den aperture_tenths battery_pct sd_seconds rec_seconds').split()] +
                [('ev_tenths', ctypes.c_int32), ('wave', ctypes.c_uint8 * 48)] +
                [(name, U32) for name in ('head tail producer_lock nav_reset generation swallow_rel_mask').split()] +
                [('held_ids', U32 * 32), ('menu_down', U32), ('menu_forwarded', U32), ('menu_ms', U32),
                 ('saved_r0', U32), ('saved_r1', U32), ('saved_event', U32 * 6),
                 ('ring', U32 * (32*8))] +
                [(name, U32) for name in ('stock_escape playback playback_ms clr_left scene_warned '
                                          'mod_api mod_detail mod_index').split()] +
                 [('last_row', U32 * 5), ('last_group', U32 * 5)] +
                 [(name, U32) for name in ('rail_focus rail_tab popup popup_parent popup_tab popup_row '
                     'popup_sel popup_first popup_count popup_current group group_sel flash closing anim_active '
                     'anim_kind anim_start_ms').split()] +
                 [('anim_from', ctypes.c_int32), ('anim_to', ctypes.c_int32),
                  ('option_value', U32 * 32), ('option_locked', ctypes.c_uint8 * 32)] +
                 [(name, U32) for name in ('pet_enabled pet_view pet_hunger pet_happiness pet_age_mins '
                     'pet_photos pet_last_save_sec pet_last_age_ms pet_shutter_down pet_shots_pending '
                     'pet_recording pet_record_known pet_dirty pet_last_save_ms pet_style stock_menu_open og_live og_top last_stock_poll').split()])


def cstring(uc, addr, limit=256):
    out = bytearray()
    for i in range(limit):
        c = bytes(uc.mem_read(addr+i, 1))
        if c == b'\0':
            return bytes(out)
        out.extend(c)
    raise AssertionError('unterminated string')


def test_loader_jumps(delta):
    raw = MOD.read_bytes()
    meta = json.loads(META.read_text())
    size, = struct.unpack_from('<I', raw, 44)
    nh, = struct.unpack_from('<I', raw, 64)
    assert nh == 2
    start = 68 + nh * 40
    image = raw[start:start+size]
    mod_base = 0x10000000
    for i in range(nh):
        target, n, fix, orig, patch = struct.unpack_from('<IBB2x16s16s', raw, 68+40*i)
        target += delta
        handler, = struct.unpack_from('<I', patch, fix)
        handler += mod_base
        patch = bytearray(patch[:n])
        struct.pack_into('<I', patch, fix, handler)
        u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        u.mem_map(mod_base, (size + 4095) & ~4095)
        u.mem_write(mod_base, image)
        u.mem_map(target & ~4095, 4096)
        u.mem_write(target, bytes(patch))
        values = [0x11110000 + k*0x101 for k in range(len(REGS))]
        for reg, value in zip(REGS, values):
            u.reg_write(reg, value)
        u.reg_write(UC_ARM_REG_CPSR, 0xa80f0020)
        reached = []
        def stop_at_handler(mu, address, size, _):
            reached.append(address)
            mu.emu_stop()
        u.hook_add(UC_HOOK_CODE, stop_at_handler, begin=handler & ~1, end=handler & ~1)
        u.emu_start(target | 1, 0, count=4)
        assert reached == [handler & ~1], (hex(target), hex(handler), reached)
        assert [u.reg_read(reg) for reg in REGS] == values
        assert u.reg_read(UC_ARM_REG_CPSR) & 0xf80f0000 == 0xa80f0000


MOD_BASE, DATA, HUB, STACK, STOP, FILL = (0x10000000, 0x30000000, 0x31000000,
                                        0x40000000, 0x10000, 0x10100)
GE, DISPATCH, EVENT, CANVAS, MGR = DATA, DATA+0x2000, DATA+0x4000, DATA+0x8000, DATA+0xd000


class Machine:
    def __init__(self, obj_delta=0, view_delta=0):
        self.u = u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        self.obj = REF_BASE + obj_delta
        self.view = 0x1436c000 + view_delta
        self.cmd = 0x05660000 + obj_delta
        self.now = 100
        self.mem = SelfMemory()
        self.logs, self.rects, self.rect_colors, self.calls, self.forwarded = [], [], [], [], []
        self.ui_wakes = 0
        self.upm_ids = 0
        self.upm_disable = 0
        self.upm_clear = 0
        self.upm_release = 0
        self.recording = self.movie = self.playback = self.stock_menu = 0
        self.shutter_num, self.shutter_den = 1, 50
        self.ev_bias, self.mm_ev, self.aperture, self.battery_pct = -3, 6, 280, 84
        self.m00b_status, self.m00b_steps, self.m00b_unit = 0, -4, 1
        self.cam_hot = 0
        self.wall_sec = 1700050000  # ~12:06 UTC (daytime)
        self.diskstats = b''
        self.sd_blocks, self.sd_bavail = 100000, 50000
        self.plists = {}
        self.pnodes = {}
        self.pnext = DATA + 0xe000
        self.sony_vals = {
            0x007: 5, 0x008: 17, 0x035: 2, 0x1df: 1, 0x03c: 0, 0x03d: 26, 0x03e: 0, 0x03f: 1, 0x03b: 0, 0x039: 3,
            0x13c: 1, 0x016: 1,
            0x004: 0, 0x1c0: 0, 0x003: 0, 0x011: 2, 0x012: 0, 0x02f: 2, 0x22a: 0, 0x009: 0, 0x024: 6, 0x037: 1,
            0x05a: 0, 0x124: 0, 0x215: 0, 0x019: 17, 0x02b: 0, 0x02a: 0, 0x044: 2,
            0x13f: 10, 0x028: 0, 0x19c: 0, 0x03a: 0, 0x027: 0,
            0x047: 1, 0x048: 0, 0x111: 0, 0x0b1: 2, 0x107: 0, 0x0c5: 0, 0x053: 0,
        }
        self.sony_gray, self.sony_vgray, self.sony_vdis, self.sony_reject = set(), set(), set(), set()
        self.sony_async_delay = {}
        self.sony_set_calls = []
        self.clears = []
        self.fail_flush = False
        self.capture_at = None
        self.snapshot = None
        self.fd = 10
        self.mount_table = b''
        self.pet_disk = {}
        self.pet_fds = {}
        self.meta = json.loads(META.read_text())
        raw = MOD.read_bytes()
        size, = struct.unpack_from('<I', raw, 44)
        nh, = struct.unpack_from('<I', raw, 64)
        start = 68 + nh*40
        image = bytearray(raw[start:start+size])
        for off, lib in self.meta['relocs']:
            value, = struct.unpack_from('<I', image, off)
            delta = (obj_delta, view_delta, obj_delta)[lib]
            struct.pack_into('<I', image, off, (value + delta) & 0xffffffff)
        u.mem_map(MOD_BASE, (size + self.meta['bss'] + 4095) & ~4095)
        u.mem_write(MOD_BASE, bytes(image))
        self.state = MOD_BASE + self.meta['symbols']['__smod_bss']
        for addr, length in ((self.obj, 0x900000), (DATA, 0x10000), (HUB, 4096),
                             (STACK, 0x10000), (STOP, 4096)):
            u.mem_map(addr, length)
        view_offs = (
            0x2eddb2, 0x2eec14, 0x2ef584, 0x2f2fcc,
            0x2e603c, 0x2e608c, 0x2ccf9c, 0x456638, 0x161950,
            0x2f2a2a, 0x2f28e8, 0x2f28d0, 0x2f2888, 0x2f285c, 0x2f2844,
            0x15d230, 0x15cb30, 0x15dff0, 0x161814, 0x15867c, 0x1617cc, 0x15c7b8,
        )
        mapped_pages = set()
        for off in view_offs:
            page = (self.view + off) & ~4095
            if page not in mapped_pages:
                u.mem_map(page, 4096)
                mapped_pages.add(page)
        u.mem_map((self.cmd+0x2800) & ~4095, 4096)
        firmware = FW.read_bytes()
        for off, n in ((0x5e1078,16), (0x5e1426,16), (0x60dfb0,16), (0x611fb4,16),
                       (0x6120e8,16), (0x61211e,16), (0x812344,16), (0x5e1320,32),
                       (0x614ca8,32), (0x865224,16), (0x8f9052,16), (0x8f903c,16),
                       (0x8f9010,16), (0x8f8fe4,16), (0x805842,16), (0x883c7c,16)):
            u.mem_write(self.obj+off, firmware[off:off+n])
        view_file = FW.with_name('viewUnified2.so').read_bytes()
        for off in view_offs:
            u.mem_write(self.view + off, view_file[off:off+(20 if off==0x2f2fcc else 16)])
        # Fake CmnViewProcessDataMgr singleton + vtable with verified methods.
        vtab = MGR + 0x100
        u.mem_write(MGR, struct.pack('<I', vtab))
        for voff, fn_off in ((0x0c, 0x2f2a2a), (0x24, 0x2f28e8), (0x2c, 0x2f28d0),
                             (0x38, 0x2f2888), (0x40, 0x2f285c), (0x44, 0x2f2844)):
            u.mem_write(vtab + voff, struct.pack('<I', (self.view + fn_off) | 1))
        pend = (self.obj+0x614ca8) + 0xcde788
        u.mem_map(pend & ~4095, 4096)
        self.pend = pend
        for i in range(nh):
            target, n, fix, _, patch = struct.unpack_from('<IBB2x16s16s', raw, 68+40*i)
            handler, = struct.unpack_from('<I', patch, fix)
            p = bytearray(patch[:n])
            struct.pack_into('<I', p, fix, MOD_BASE+handler)
            u.mem_write(target+obj_delta, bytes(p))
        u.hook_add(UC_HOOK_INTR, self.syscall)
        def hook(addr, fn):
            u.hook_add(UC_HOOK_CODE, fn, begin=addr, end=addr+1)
        for off, fn in ((0x5e1078,self.instance), (0x60dfb0,self.canvas),
                        (0x611fb4,self.gpu), (0x6120e8,self.begin_scene), (0x61211e,self.gpu),
                        (0x812344,self.fill), (0x5e1320,self.redraw), (0x865224,self.ui_wake),
                        (0x8f9052,self.upm_gen), (0x8f903c,self.upm_rel),
                        (0x8f9010,self.upm_dis), (0x8f8fe4,self.upm_clr),
                        (0x883c88,self.input_return), (0x805850,self.widget_return),
                        (0x805886,self.widget_skip)):
            hook(self.obj+off, fn)
        for off, fn in ((0x2f2fcc, self.menu_query), (0x2eddb2, self.record_query), (0x2eec14, self.movie_query),
                        (0x2ef584, self.playback_query), (0x2e603c, self.shutter_num_query),
                        (0x2e608c, self.shutter_den_query), (0x2ccf9c, self.ev_bias_query),
                        (0x456638, self.aperture_query), (0x161950, self.procmgr_instance),
                        (0x2f2a2a, self.mgr_get_value), (0x2f28e8, self.mgr_is_grayed),
                        (0x2f28d0, self.mgr_is_vgray), (0x2f2888, self.mgr_is_vdis),
                        (0x2f285c, self.mgr_is_vinv), (0x2f2844, self.mgr_set_value),
                        (0x15d230, self.plist_ctor), (0x15cb30, self.plist_dtor),
                        (0x15dff0, self.get_model_info), (0x161814, self.plist_find_int),
                        (0x15867c, self.op_new), (0x1617cc, self.param_int_ctor),
                        (0x15c7b8, self.plist_add)):
            hook(self.view + off, fn)
        hook(FILL, self.fill)

    def sym(self, name):
        return MOD_BASE + self.meta['symbols'][name]

    def ret(self, value=0):
        lr = self.u.reg_read(UC_ARM_REG_LR)
        self.u.reg_write(UC_ARM_REG_R0, value)
        self.u.reg_write(UC_ARM_REG_PC, lr)

    def instance(self, *_): self.ret(GE)
    def canvas(self, *_): self.ret(CANVAS)
    def gpu(self, *_): self.ret()
    def begin_scene(self, *_):
        ptr = self.u.reg_read(UC_ARM_REG_R0)
        self.clears.append(bytes(self.u.mem_read(ptr, 4)) if ptr else None)
        self.ret()
    def menu_query(self, *_): self.ret(self.stock_menu)
    def record_query(self, *_): self.ret(self.recording)
    def movie_query(self, *_): self.ret(self.movie)
    def playback_query(self, *_): self.ret(self.playback)
    def shutter_num_query(self, *_): self.ret(self.shutter_num)
    def shutter_den_query(self, *_): self.ret(self.shutter_den)
    def ev_bias_query(self, *_): self.ret(self.ev_bias & 0xffffffff)
    def aperture_query(self, *_):
        c, lo, hi = (self.u.reg_read(r) for r in (UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3))
        if c: self.u.mem_write(c, struct.pack('<I', self.aperture))
        if lo: self.u.mem_write(lo, struct.pack('<I', 280))
        if hi: self.u.mem_write(hi, struct.pack('<I', 2200))
        self.ret(1)
    def procmgr_instance(self, *_): self.ret(MGR)
    def mgr_get_value(self, *_):
        pid, out = self.u.reg_read(UC_ARM_REG_R1), self.u.reg_read(UC_ARM_REG_R2)
        if pid in self.sony_vals:
            self.u.mem_write(out, struct.pack('<i', self.sony_vals[pid]))
            self.ret(1)
        else:
            self.ret(0)
    def mgr_is_grayed(self, *_):
        pid = self.u.reg_read(UC_ARM_REG_R1)
        self.ret(1 if pid in self.sony_gray else 0)
    def mgr_is_vgray(self, *_):
        pid, val = self.u.reg_read(UC_ARM_REG_R1), self.u.reg_read(UC_ARM_REG_R2)
        self.ret(1 if (pid, val) in self.sony_vgray else 0)
    def mgr_is_vdis(self, *_):
        pid, val = self.u.reg_read(UC_ARM_REG_R1), self.u.reg_read(UC_ARM_REG_R2)
        self.ret(1 if (pid, val) in self.sony_vdis else 0)
    def mgr_is_vinv(self, *_):
        self.ret(0)
    def mgr_set_value(self, *_):
        pid, val = self.u.reg_read(UC_ARM_REG_R1), self.u.reg_read(UC_ARM_REG_R2)
        self.sony_set_calls.append((pid, val))
        if (pid, val) in self.sony_reject:
            self.ret(0)
            return
        if pid in self.sony_async_delay:
            self.sony_async_delay[pid] = val
        else:
            self.sony_vals[pid] = val
        self.ret(1)
    def plist_ctor(self, *_):
        self.plists[self.u.reg_read(UC_ARM_REG_R0)] = {}
        self.ret(self.u.reg_read(UC_ARM_REG_R0))
    def plist_dtor(self, *_):
        self.plists.pop(self.u.reg_read(UC_ARM_REG_R0), None)
        self.ret(0)
    def op_new(self, *_):
        sz = (self.u.reg_read(UC_ARM_REG_R0) + 7) & ~7
        ptr = self.pnext
        self.pnext += max(sz, 0x20)
        if self.pnext > DATA + 0xf800: self.pnext = DATA + 0xe000
        self.ret(ptr)
    def param_int_ctor(self, *_):
        ptr, val = self.u.reg_read(UC_ARM_REG_R0), self.u.reg_read(UC_ARM_REG_R1)
        self.u.mem_write(ptr + 0x10, struct.pack('<i', val))
        self.ret(ptr)
    def plist_add(self, *_):
        pl, key, node = (self.u.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
        self.plists.setdefault(pl, {})[key] = node
        self.ret(0)
    def _alloc_node(self, val):
        ptr = self.pnext
        self.pnext += 0x20
        if self.pnext > DATA + 0xf800: self.pnext = DATA + 0xe000
        self.u.mem_write(ptr + 0x10, struct.pack('<i', val))
        return ptr
    def get_model_info(self, *_):
        path_ptr, idx, out_pl, in_pl = (self.u.reg_read(r) for r in (
            UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3))
        path = cstring(self.u, path_ptr)
        if path == b'model/POWER' and idx == 0:
            self.plists[out_pl] = {0x100: self._alloc_node(2), 0x105: self._alloc_node(1)}
            self.ret(1)
        elif path == b'model/POWER' and idx == 1 and in_pl in self.plists and 0x107 in self.plists[in_pl]:
            self.plists[out_pl] = {
                0x108: self._alloc_node(1),
                0x10b: self._alloc_node(2),
                0x10c: self._alloc_node(self.battery_pct),
            }
            self.ret(1)
        elif path == b'@M08F' and idx == 9:
            self.plists[out_pl] = {0x113: self._alloc_node(self.mm_ev)}
            self.ret(1)
        elif path == b'@M00B' and idx == 0x2f:
            self.plists[out_pl] = {
                0x19d: self._alloc_node(self.m00b_status),
                0x19e: self._alloc_node(self.m00b_steps),
                0x1a0: self._alloc_node(self.m00b_unit),
            }
            self.ret(1)
        elif path == b'@M05F' and idx == 1:
            self.plists[out_pl] = {0x12016008: self._alloc_node(self.cam_hot)}
            self.ret(1)
        else:
            self.ret(0)
    def plist_find_int(self, *_):
        pl, key = self.u.reg_read(UC_ARM_REG_R0), self.u.reg_read(UC_ARM_REG_R1)
        self.ret(self.plists.get(pl, {}).get(key, 0))
    def redraw(self, *_):
        self.calls.append('redraw')
        self.ret()
    def ui_wake(self, *_):
        self.ui_wakes += 1
        self.ret()
    def upm_gen(self, *_):
        out = self.u.reg_read(UC_ARM_REG_R1)
        self.upm_ids += 1
        if out: self.u.mem_write(out, struct.pack('<I', 0x100 + self.upm_ids))
        self.ret(0)
    def upm_rel(self, *_):
        self.upm_release += 1
        self.ret(0)
    def upm_dis(self, *_):
        self.upm_disable += 1
        self.ret(0)
    def upm_clr(self, *_):
        self.upm_clear += 1
        self.ret(0)

    def fill(self, *_):
        c = self.u.reg_read(UC_ARM_REG_R1)
        r = self.u.reg_read(UC_ARM_REG_R2)
        x,y,w,h = struct.unpack('<hhhh', self.u.mem_read(r, 8))
        assert 0 <= x < 640 and 0 <= y < 480 and w > 0 and h > 0
        assert x+w <= 640 and y+h <= 480, (x,y,w,h)
        self.rects.append((x,y,w,h))
        self.rect_colors.append(tuple(self.u.mem_read(c, 4)))
        self.ret()

    def input_return(self, *_):
        if self.capture('input'): return
        self.forwarded.append('input')
        sp = self.u.reg_read(UC_ARM_REG_SP)
        r4, r5, r7, lr = struct.unpack('<IIII', self.u.mem_read(sp+16, 16))
        for reg, value in ((UC_ARM_REG_R4,r4), (UC_ARM_REG_R5,r5), (UC_ARM_REG_R7,r7),
                           (UC_ARM_REG_SP,sp+32), (UC_ARM_REG_PC,lr)):
            self.u.reg_write(reg, value)

    def widget_return(self, *_):
        if self.capture('widget'): return
        self.calls.append('widget')
        self.widget_finish()

    def widget_skip(self, *_):
        if self.capture('skip'): return
        assert self.u.reg_read(UC_ARM_REG_R5) == 0
        self.calls.append('widget_skip')
        self.widget_finish()

    def capture(self, name):
        if self.capture_at != name: return False
        self.snapshot = ([self.u.reg_read(reg) for reg in REGS], self.u.reg_read(UC_ARM_REG_CPSR))
        self.u.emu_stop()
        return True

    def widget_finish(self):
        sp = self.u.reg_read(UC_ARM_REG_SP)
        r4, r5, r7, lr = struct.unpack('<IIII', self.u.mem_read(sp+8, 16))
        for reg, value in ((UC_ARM_REG_R4,r4), (UC_ARM_REG_R5,r5), (UC_ARM_REG_R7,r7),
                           (UC_ARM_REG_SP,sp+24), (UC_ARM_REG_PC,lr)):
            self.u.reg_write(reg, value)

    def syscall(self, u, *_):
        a,b,c,d = [u.reg_read(reg) for reg in REGS[:4]]
        nr = u.reg_read(UC_ARM_REG_R7)
        modeled = self.mem.syscall(u, nr, a,b,c,d)
        if modeled is not None:
            result = modeled
        elif nr == 263:
            if a == 0:  # CLOCK_REALTIME
                u.mem_write(b, struct.pack('<II', self.wall_sec & 0xffffffff, 0))
            else:
                u.mem_write(b, struct.pack('<II', self.now//1000, (self.now%1000)*1000000))
            result = 0
        elif nr == 266:  # statfs64
            st = bytearray(88)
            struct.pack_into('<IIQQQ', st, 0, 0x4d44, 4096, self.sd_blocks, self.sd_bavail, self.sd_bavail)
            u.mem_write(c, bytes(st))
            result = 0
        elif nr == 192: result = HUB
        elif nr == 242:
            u.mem_write(c, struct.pack('<I', 15)); result = 4
        elif nr == 0xf0002: result = -1 if self.fail_flush else 0
        # Also handle mprotect (125) when executing real core.bin mod_toggle/write_cfg!
        elif nr == 6:
            self.pet_fds.pop(a, None); result = 0
        elif nr in (125, 241, 91, 162, 143, 19, 118): result = 0
        elif nr == 20: result = 123
        elif nr == 376: result = read_self_iovec(u,b,d)
        elif nr == 5:
            path = cstring(u, a)
            if path == b'/proc/mounts':
                if not self.mount_table: result = -2
                else:
                    self.fd += 1; result = self.fd
                    self.pet_fds[result] = (b'mounts', 0)
            elif path == b'/proc/diskstats':
                if not self.diskstats: result = -2
                else:
                    self.fd += 1; result = self.fd
                    self.pet_fds[result] = (b'diskstats', 0)
            elif path == b'/mnt/testcard' and self.mount_table:
                assert b & 0o40000 and b & 0o100000  # ARM O_DIRECTORY | O_NOFOLLOW
                self.fd += 1; result = self.fd
                self.pet_fds[result] = (b'dir', 0)
            else:
                self.fd += 1; result = self.fd
        elif nr == 322:
            assert self.pet_fds[a][0] == b'dir'
            name = cstring(u, b)
            assert c & 0o100000 and c & 0o4000  # ARM O_NOFOLLOW | O_NONBLOCK
            is_tmp = name.endswith(b'.TMP')
            if is_tmp:
                assert c & 0o100 and c & 0o200 and c & 1
            if not is_tmp and name not in self.pet_disk: result = -2
            elif is_tmp and name in self.pet_disk: result = -17
            else:
                if is_tmp: self.pet_disk[name] = b''
                self.fd += 1; result = self.fd; self.pet_fds[result] = (name, 0)
        elif nr == 3:
            name, pos = self.pet_fds[a]
            src = self.mount_table if name == b'mounts' else (self.diskstats if name == b'diskstats' else self.pet_disk[name])
            data = src[pos:pos+c]
            if data: u.mem_write(b, data)
            self.pet_fds[a] = (name, pos+len(data)); result = len(data)
        elif nr == 329:
            src_n = cstring(u, b)
            dst_n = cstring(u, u.reg_read(UC_ARM_REG_R3))
            assert src_n.endswith(b'.TMP') and dst_n.endswith(b'.DAT')
            self.pet_disk[dst_n] = self.pet_disk.pop(src_n); result = 0
        elif nr == 328:
            self.pet_disk.pop(cstring(u, b), None); result = 0
        elif nr == 4:
            data = bytes(u.mem_read(b,c))
            if a in self.pet_fds:
                name, pos = self.pet_fds[a]
                self.pet_disk[name] = self.pet_disk[name][:pos] + data
                self.pet_fds[a] = (name, pos+c)
            else: self.logs.append(data.decode())
            result = c
        else: raise AssertionError(f'unhandled syscall {nr:#x}')
        u.reg_write(UC_ARM_REG_R0, result & 0xffffffff)

    def call(self, address, *args):
        if isinstance(address, str): address = self.sym(address)
        for reg, value in zip(REGS[:4], list(args)+[0]*4): self.u.reg_write(reg,value)
        self.u.reg_write(UC_ARM_REG_SP, STACK+0xff00)
        self.u.reg_write(UC_ARM_REG_LR, STOP|1)
        self.u.emu_start(address|1, STOP, count=4000000)
        assert self.u.reg_read(UC_ARM_REG_PC) == STOP, f'{address!r} did not return'
        return self.u.reg_read(UC_ARM_REG_R0)

    def event(self, key, new, old, ms, value=0, repeat=0):
        self.now = ms
        self.u.mem_write(EVENT, struct.pack('<6I',key,value,new,old,0,repeat))
        self.call(self.obj+0x883c7c, 0x1234, DISPATCH, EVENT)

    def read_state(self): return State.from_buffer_copy(self.u.mem_read(self.state, ctypes.sizeof(State)))
    def write_state(self, s): self.u.mem_write(self.state, bytes(s))


def test_telemetry(m):
    addr = DATA+0x9000
    s = State(); s.active = 1
    m.u.mem_write(addr, bytes(s))
    assert m.call('astra_telemetry_init', addr) == 63
    wakes_before = m.ui_wakes
    m.call('astra_telemetry_wake', addr, 100)
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\1' and m.ui_wakes == wakes_before + 1
    m.u.mem_write(m.pend, b'\0')
    m.call('astra_telemetry_pace', addr, 115)
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\0'
    m.call('astra_telemetry_pace', addr, 116)
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\1'
    m.u.mem_write(m.pend, b'\0')
    m.call('astra_telemetry_pace', addr, 1000)
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\0'
    s = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
    s.usb = 1; s.opacity = 2 | (1 << 16); m.u.mem_write(addr, bytes(s))
    m.call('astra_telemetry_pace', addr, 1016)
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\0'
    # Custom USB screen paces at ultra-low-power 2 Hz (500ms) when idle!
    s.opacity = 2; m.u.mem_write(addr, bytes(s))
    m.call('astra_telemetry_wake', addr, 1000)
    m.u.mem_write(m.pend, b'\0')
    m.call('astra_telemetry_pace', addr, 1400)
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\0'
    m.call('astra_telemetry_pace', addr, 1500)
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\1'
    m.u.mem_write(m.pend, b'\0')
    s.usb = 0; m.u.mem_write(addr, bytes(s))
    m.recording = 0; m.call('astra_telemetry_poll', addr, 1000)
    m.recording = 1; m.call('astra_telemetry_poll', addr, 1250)
    s = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
    assert s.recording == 1 and s.mode == 1 and s.valid & 32
    m.call('astra_telemetry_poll', addr, 2250)
    s = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
    assert s.rec_seconds == 1 and s.valid & 512
    m.recording = 0; m.call('astra_telemetry_poll', addr, 2500)
    s = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
    assert not s.recording and not (s.valid & 512)
    # Verify zero redraw storm in Menu (pace never sets pend in Menu!) and 1 Hz rec pace in Live.
    s.view = 1; m.u.mem_write(addr, bytes(s))
    m.call('astra_telemetry_wake', addr, 100)
    m.u.mem_write(m.pend, b'\0')
    m.call('astra_telemetry_pace', addr, 120)
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\0'
    s.view = 0; s.recording = 1; m.u.mem_write(addr, bytes(s))
    m.call('astra_telemetry_wake', addr, 100)
    m.u.mem_write(m.pend, b'\0')
    m.call('astra_telemetry_pace', addr, 500)  # outside 160ms wake window, < 1000ms rec tick
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\0'
    m.call('astra_telemetry_pace', addr, 1100)  # >= 1000ms -> 1 Hz rec timer tick!
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\1'
    m.u.mem_write(m.pend, b'\0')
    s.recording = 0; m.u.mem_write(addr, bytes(s))
    # A changed pending-function fingerprint disables writes to the flag.
    fn = m.obj+0x614ca8
    original = bytes(m.u.mem_read(fn, 1)); m.u.mem_write(fn, b'\0')
    assert m.call('astra_telemetry_init', addr) == 59
    m.call('astra_telemetry_wake', addr, 3000)
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\0'
    m.u.mem_write(fn, original)
    # Changed graphics fingerprint must prevent initialization.
    fn = m.obj+0x5e1078
    original = bytes(m.u.mem_read(fn, 1)); m.u.mem_write(fn, b'\0')
    assert m.call('astra_telemetry_init', addr) == 0
    m.u.mem_write(fn, original)
    m.call('astra_telemetry_stop', addr)


def test_mod_adapter(m):
    """Exercise the private provider adapter, dynamic Video/Look mods, and shim auto-bind."""
    api, shim = DATA+0xb000, DATA+0xc000
    funcs = [STOP+0x200+0x10*i for i in range(6)]
    enabled, value, actions = [False, False, False, False], [0], []
    def reg(r): return m.u.reg_read(r)
    def provider_count(*_): m.ret(4)
    def provider_info(*_):
        idx, out = reg(UC_ARM_REG_R0), reg(UC_ARM_REG_R1)
        if idx >= 4: m.ret(0); return
        name = (b'AstraUI', b'OpenGate 6K', b'FilmSims', b'Action')[idx]
        flags = (int(enabled[idx]) if idx in (1, 2) else 2 if idx == 3 else 0)
        m.u.mem_write(out, struct.pack('<32sII', name, flags, int(idx == 1)))
        m.ret(1)
    def provider_sub(*_):
        idx, sub, out = reg(UC_ARM_REG_R0), reg(UC_ARM_REG_R1), reg(UC_ARM_REG_R2)
        if idx != 1 or sub: m.ret(0); return
        m.u.mem_write(out, struct.pack('<32sII', b'Level', value[0], 3)); m.ret(1)
    def provider_toggle(*_):
        idx = reg(UC_ARM_REG_R0)
        assert idx in (1, 2)
        enabled[idx] = not enabled[idx]; m.ret(1)
    def provider_set(*_):
        assert reg(UC_ARM_REG_R0) == 1 and reg(UC_ARM_REG_R1) == 0
        value[0] = reg(UC_ARM_REG_R2); m.ret(1)
    def provider_action(*_): actions.append(reg(UC_ARM_REG_R0)); m.ret(1)
    for addr, fn in zip(funcs, (provider_count, provider_info, provider_sub,
                                provider_toggle, provider_set, provider_action)):
        m.u.hook_add(UC_HOOK_CODE, fn, begin=addr, end=addr+1)
    m.u.mem_write(api, struct.pack('<9I', 0x31504141, 1, 36, *(x|1 for x in funcs)))
    m.call('astra_life', 1)
    # Non-AAP1 shim words stay read-only and log MAPI_UNVERIFIED.
    m.u.mem_write(m.cmd+0x2800, struct.pack('<I', shim))
    m.u.mem_write(shim, struct.pack('<I', 0x4853324d))
    m.u.mem_write(shim+0x100, struct.pack('<II', 0x12345678, 1))
    m.logs.clear(); m.call('astra_registry_probe', m.state)
    assert any('MAPI_RAW0 12345678' in line for line in m.logs)
    assert any('MAPI_RAW1 00000001' in line for line in m.logs)
    assert any('MAPI_UNVERIFIED' in line for line in m.logs)
    assert m.read_state().mod_api == 0
    # Valid AAP1 provider pointer at shim+0x100 auto-binds via astra_registry_probe!
    m.u.mem_write(shim+0x100, struct.pack('<II', api, 1))
    m.logs.clear(); m.call('astra_registry_probe', m.state)
    assert any('MAPI_BOUND' in line for line in m.logs)
    assert m.read_state().mod_api == api
    # Self (AstraUI) is hidden; 3 visible mods in MODS tab (tab 3).
    assert m.call('astra_registry_count', m.state, 3) == 3
    # Dynamic Video mod (OpenGate 6K) appears on Video tab (tab 0, row 13) and toggles directly!
    assert m.call('astra_registry_count', m.state, 0) == 14
    m.call('astra_registry_activate', m.state, 0, 13, 1)
    assert enabled[1]
    # Dynamic Look mod (FilmSims) appears on Film/Look tab (tab 2, row 5) and toggles directly!
    assert m.call('astra_registry_count', m.state, 2) == 6
    m.call('astra_registry_activate', m.state, 2, 5, 1)
    assert enabled[2]
    # MODS tab (tab 3) detail drill-down, toggle, sub-option, and Fn/action bindings.
    m.call('astra_registry_activate', m.state, 3, 0, 1)
    assert m.read_state().mod_detail == 1
    m.call('astra_registry_activate', m.state, 3, 0, 1)
    assert not enabled[1]
    m.call('astra_registry_activate', m.state, 3, 1, 1)
    assert value[0] == 1
    m.call('astra_registry_activate_binding', m.state, 0x80000004)
    assert actions == [3]
    m.call('astra_registry_activate', m.state, 4, 10, 1)  # Fn Slot 1 on Settings tab
    s = m.read_state(); s.fn_slots[0] = 0x80000002; m.write_state(s)
    m.call('astra_registry_activate_binding', m.state, s.fn_slots[0])
    assert enabled[1]
    m.call('astra_life', 0)


def test_sony_settings(m):
    """Exercise live telemetry, 23 Sony settings, async settle refresh, and 3-frame focus ease."""
    addr = DATA + 0x9000
    item_buf = DATA + 0x9980
    s = State(); s.active = 1
    m.u.mem_write(addr, bytes(s))
    assert m.call('astra_telemetry_init', addr) == 63
    m.movie = 1
    m.call('astra_telemetry_poll', addr, 1000)
    s = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
    assert s.shutter_num == 1 and s.shutter_den == 50 and (s.valid & 2)
    assert s.aperture_tenths == 28 and (s.valid & 4)
    assert s.iso == 800 and (s.valid & 1)
    assert s.battery_pct == 84 and (s.valid & 8)
    assert m.call('astra_sony_fps', addr) == 24

    # Live value-swap transition triggers on telemetry change and settles in 160ms.
    m.aperture = 1100  # F11
    m.call('astra_telemetry_poll', addr, 1200)
    s = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
    s.tick_ms = 1240
    m.u.mem_write(addr, bytes(s))
    assert s.aperture_tenths == 110
    assert m.call('astra_anim_ease', addr, 1, 0, 0) > 0  # ASTRA_ANIM_APERTURE active
    s.tick_ms = 1400
    m.u.mem_write(addr, bytes(s))
    assert m.call('astra_anim_ease', addr, 1, 0, 0) == 0  # Settled after 160ms

    # Rapid dial spin adapts duration down to 48ms (instant-feel, zero lag).
    m.aperture = 1300
    m.call('astra_telemetry_poll', addr, 1450)
    m.aperture = 1600
    m.call('astra_telemetry_poll', addr, 1500)  # gap=50ms < 110ms -> rapid 48ms!
    s = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
    s.tick_ms = 1520
    m.u.mem_write(addr, bytes(s))
    assert m.call('astra_anim_ease', addr, 1, 0, 0) > 0
    s.tick_ms = 1555
    m.u.mem_write(addr, bytes(s))
    assert m.call('astra_anim_ease', addr, 1, 0, 0) == 0

    def item_val(tab, row):
        assert m.call('astra_registry_item', addr, tab, row, item_buf) == 1
        val_ptr = m.call('astra_registry_value', addr, item_buf)
        _, backend, key = struct.unpack('<III', m.u.mem_read(item_buf, 12))
        return cstring(m.u, val_ptr).decode(), backend, key

    def enter_menu_tab(tab, ts):
        st = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
        st.view = 1; st.tab = tab; st.tick_ms = ts
        m.u.mem_write(addr, bytes(st))
        m.call('astra_telemetry_poll', addr, ts)

    # A successful write invalidates the cached value until the next poll.
    def activate(tab, row, ts):
        m.call('astra_registry_activate', addr, tab, row, 1)
        m.call('astra_telemetry_poll', addr, ts)

    enter_menu_tab(0, 1600)
    assert item_val(0, 0)[0] == 'XAVC S 4K'
    assert item_val(0, 1)[0] == '24p 100M'
    assert item_val(0, 5)[0] == '26'
    activate(0, 5, 1610)
    assert m.sony_set_calls[-1] == (0x03d, 28)
    assert item_val(0, 5)[0] == '28'

    # Verify MREC filters out disabled/invalid/other-format values (zero placeholders!).
    m.sony_vals[0x007] = 4  # XAVC S HD
    m.sony_vals[0x008] = 25 # 60p 50M
    hd_valid = {25, 38, 21, 40, 15, 28, 29}
    for v in range(42):
        if v not in hd_valid:
            m.sony_vdis.add((0x008, v))
    vals_buf, lock_buf, sel_buf = DATA + 0x9900, DATA + 0x9a00, DATA + 0x9a80
    n_opts = m.call('astra_sony_options', addr, 1, vals_buf, lock_buf, sel_buf)
    assert n_opts == 7, n_opts
    opts = list(struct.unpack_from(f'<{n_opts}I', m.u.mem_read(vals_buf, n_opts * 4)))
    assert set(opts) == hd_valid
    assert bytes(m.u.mem_read(lock_buf, n_opts)) == b'\0' * n_opts
    m.sony_vdis.clear()
    m.sony_vals[0x007] = 5
    m.sony_vals[0x008] = 17

    enter_menu_tab(1, 1650)
    assert item_val(1, 0)[0] == 'RAW'
    assert item_val(1, 1)[0] == 'Compressed'
    assert item_val(1, 2)[0] == '3:2'
    assert item_val(1, 3)[0] == 'AF-C'
    assert item_val(1, 13)[0] == '800'
    m.sony_async_delay[0x011] = None
    m.call('astra_registry_activate', addr, 1, 3, 1)
    assert m.sony_set_calls[-1] == (0x011, 4)
    assert item_val(1, 3)[0] == 'DMF'  # Optimistic immediate update (never flashes LOCKED)
    m.call('astra_telemetry_poll', addr, 1670)
    assert item_val(1, 3)[0] == 'AF-C'
    m.sony_vals[0x011] = 4
    m.call('astra_telemetry_poll', addr, 1769)
    assert item_val(1, 3)[0] == 'AF-C'
    m.call('astra_telemetry_poll', addr, 1770)
    assert item_val(1, 3)[0] == 'DMF'
    m.sony_async_delay.pop(0x011, None)

    # An unlisted current value must not make the first option a no-op.
    m.sony_vals[0x011] = 99
    assert m.call('astra_sony_select', addr, 15, 0) == 1
    assert m.sony_set_calls[-1] == (0x011, 0)
    m.sony_vals[0x011] = 4

    m.logs.clear()
    m.sony_reject.add((0x004, 1))
    before = len(m.sony_set_calls)
    m.call('astra_registry_activate', addr, 1, 0, 1)
    assert m.sony_set_calls[before:] == [(0x004, 1)]
    assert any('SET_FAIL' in line for line in m.logs)
    assert item_val(1, 0)[0] == 'RAW'
    activate(1, 2, 1800)
    assert item_val(1, 2)[0] == '16:9'
    activate(1, 4, 1810)
    assert item_val(1, 4)[0] == 'Zone'
    activate(1, 7, 1820)
    assert item_val(1, 7)[0] == 'Cont Lo'
    activate(1, 11, 1830)
    assert item_val(1, 11)[0] == 'Off'

    enter_menu_tab(2, 1850)
    assert item_val(2, 0)[0] == 'Off'
    activate(2, 0, 1860)
    assert item_val(2, 0)[0] == 'PP1'

    enter_menu_tab(0, 1900)
    m.sony_vdis.add((0x007, 1))
    activate(0, 0, 1910)
    assert m.sony_set_calls[-1] == (0x007, 4)
    activate(0, 0, 1920)
    assert m.sony_set_calls[-1] == (0x007, 0)
    activate(0, 0, 1930)
    assert m.sony_set_calls[-1] == (0x007, 5)
    m.sony_vgray.update({(0x008, 16), (0x008, 23)})
    activate(0, 1, 1940)
    assert m.sony_set_calls[-1] == (0x008, 22)
    assert item_val(0, 1)[0] == '30p 60M'
    m.sony_gray.add(0x011)
    enter_menu_tab(1, 1950)
    assert item_val(1, 3)[2] & 0x1000
    before = len(m.sony_set_calls)
    m.call('astra_registry_activate', addr, 1, 3, 1)
    assert len(m.sony_set_calls) == before

    # 3-frame integer ease-out focus tracker settles cleanly to 0 Hz when idle!
    st = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
    st.view = 1; st.tab = 0; st.row = 0; m.u.mem_write(addr, bytes(st))
    m.call('astra_menu_focus_step', addr)
    assert m.call('astra_menu_focus_animating', addr) == 0
    st.row = 1; m.u.mem_write(addr, bytes(st))
    m.call('astra_menu_focus_step', addr)
    assert m.call('astra_menu_focus_animating', addr) == 1
    for _ in range(10):
        m.call('astra_menu_focus_step', addr)
    assert m.call('astra_menu_focus_animating', addr) == 0

    # Never invoke setValue while recording.
    st = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
    st.view = 0; m.u.mem_write(addr, bytes(st))
    m.recording = 1
    m.call('astra_telemetry_poll', addr, 2100)
    before = len(m.sony_set_calls)
    m.call('astra_registry_activate', addr, 0, 0, 1)
    assert len(m.sony_set_calls) == before
    m.call('astra_telemetry_stop', addr)


def test_menu_and_pet(m):
    m.mount_table = b'/dev/mmca1 /mnt/testcard vfat rw,relatime 0 0\n'
    m.call('astra_life', 1)
    m.call('astra_post_render')
    def key(k, ms):
        m.event(k, 1, 0, ms); m.event(k, 0, 1, ms+1)
        m.call('astra_post_render')
    key(0x15010110, 200)  # Menu
    key(0x150100a0, 220)  # Left opens the rail
    assert m.read_state().rail_focus
    key(0x15010080, 240)
    assert m.read_state().rail_tab == 1 and m.read_state().tab == 0
    key(0x15010090, 260)
    assert m.read_state().tab == 1 and not m.read_state().rail_focus
    # Photo tab is now grouped (5 categories): row 1 is "Focus" -> first item is Focus mode (row 3)
    key(0x15010080, 280)
    assert m.read_state().row == 1
    key(0x15010060, 300)
    assert m.read_state().popup == 1 and m.read_state().popup_tab == 1 and m.read_state().group == 2
    key(0x15010060, 320)
    assert m.read_state().popup == 2 and m.read_state().popup_sel == 2
    key(0x15010070, 340); key(0x15010070, 360); key(0x15010070, 380)
    assert m.read_state().popup_sel == 0  # Hard stop
    for t in (400, 420, 440, 460, 480, 500):
        key(0x15010080, t)
    assert m.read_state().popup_sel == 4
    key(0x15010070, 520)
    key(0x15010060, 560)
    assert m.sony_set_calls[-1] == (0x011, 4)
    assert m.read_state().closing  # Flash rendered once before the close transition
    m.now=626; m.call('astra_post_render')
    assert m.read_state().popup == 1  # Returns to Photo Focus group!
    key(0x15010110, 632); m.now=660; m.call('astra_post_render')
    assert m.read_state().popup == 0
    key(0x15010110, 670)
    assert m.read_state().view == 0
    key(0x15010110, 690)
    assert (m.read_state().tab, m.read_state().row) == (1, 1)
    key(0x15010060, 710)
    key(0x15010110, 730)
    assert m.read_state().view == 1 and m.read_state().closing
    m.now=766; m.call('astra_post_render')
    assert m.read_state().popup == 0
    key(0x15010110, 780)
    # A full shutter action feeds the pet. A half press does not.
    s=m.read_state(); s.pet_enabled=1; m.write_state(s)
    before=s.pet_photos
    m.event(0x15010020, 1, 0, 800); m.event(0x15010020, 0, 1, 801)
    m.call('astra_post_render'); assert m.read_state().pet_photos == before
    m.event(0x15010030, 1, 0, 840); m.event(0x15010030, 0, 1, 841)
    m.call('astra_post_render'); assert m.read_state().pet_photos == before+1
    m.movie=1; m.recording=1; m.now=900; m.call('astra_post_render')
    happy=m.read_state().pet_happiness
    m.recording=0; m.now=950; m.call('astra_post_render')
    assert m.read_state().pet_happiness == min(100, happy+20)
    # Customize pet species/color/hat and verify SD persistence across reboot!
    s=m.read_state(); s.pet_style = 2 | (3 << 4) | (1 << 8); s.pet_dirty = 1; m.write_state(s)
    m.call('astra_pet_save', m.state, 1000, 1)
    assert len(m.pet_disk[b'ASTRA_PET.DAT']) == 32 and b'ASTRA_PET.TMP' not in m.pet_disk
    saved=m.read_state().pet_photos
    m.call('astra_life', 0); m.call('astra_life', 1)
    assert m.read_state().pet_photos == saved and not m.read_state().pet_enabled
    assert m.read_state().pet_style == (2 | (3 << 4) | (1 << 8))
    # A read-only or unrelated mount must never receive a write.
    m.mount_table=b'/dev/mmca1 /mnt/testcard vfat ro,relatime 0 0\n'
    s=m.read_state(); s.pet_dirty=1; m.write_state(s)
    original=dict(m.pet_disk)
    m.call('astra_pet_save', m.state, 1000, 1)
    assert m.pet_disk == original
    m.call('astra_life', 0)
    print('PASS rail, cursor restore, popup stops/commit, shutter and clip rewards, SD persistence and read-only fallback')

def test_stop_meter_about_and_stock_menu(m):
    """Verify @M00B live stop meter + fallback, About pane, and Settings->System->Stock menu escape."""
    m.call('astra_life', 1)
    # 1. Live Stop Meter from @M00B (-4 steps @ 1/3 EV -> -13 tenths = -1.3 EV)
    m.m00b_status, m.m00b_steps, m.m00b_unit = 0, -4, 1
    m.call('astra_telemetry_poll', m.state, 1000)
    s = m.read_state()
    assert (s.valid & 0x100) and s.ev_tenths == -13 and s.ev_meter == 1, (s.valid, s.ev_tenths, s.ev_meter)
    # Invalid @M00B (status==1) must fall back cleanly to getExposureBias (-3 -> -10 tenths = -1.0 EV)
    m.m00b_status = 1
    m.ev_bias = -3
    m.call('astra_telemetry_poll', m.state, 1200)
    s = m.read_state()
    assert (s.valid & 0x100) and s.ev_tenths == -10, (s.valid, s.ev_tenths)
    # 2. Settings -> System (group 3) -> About (row 23, index 6 in group_rows[3])
    s = m.read_state(); s.view = 1; s.tab = 4; s.row = 3; s.popup = 0; m.write_state(s)
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # ENTER System group
    assert m.read_state().popup == 1 and m.read_state().group == 4
    s = m.read_state(); s.popup_sel = 6; m.write_state(s)  # row 23 = About
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # ENTER About
    assert m.read_state().popup == 4
    m.rects.clear(); m.call('astra_draw', m.state, CANVAS, FILL | 1)
    assert 0 < len(m.rects) < 1900, len(m.rects)
    m.call('astra_menu_navigate', m.state, 0x150100a0, 0)  # LEFT closes About back to System group
    m.call('astra_menu_frame', m.state, 1050)
    assert m.read_state().popup == 1 and m.read_state().group == 4
    # 3. Settings -> System -> Stock menu (row 22, index 5 in group_rows[3])
    # First seed saved_r0/r1/saved_event via a normal MENU press so stock_menu forwarding has a native event.
    m.event(0x15010110, 1, 0, 1300)
    m.event(0x15010110, 0, 1, 1350)
    s = m.read_state(); s.view = 1; s.tab = 4; s.row = 3; s.popup = 1; s.group = 4; s.popup_tab = 4; s.popup_sel = 5
    m.write_state(s)
    before_fwd = len(m.forwarded)
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # ENTER Stock menu
    s = m.read_state()
    assert s.view == 0 and s.stock_escape == 1 and m.call('astra_should_skip') == 0
    assert len(m.forwarded) == before_fwd + 2, (before_fwd, len(m.forwarded))
    m.call('astra_life', 0)
    print('PASS stop meter (@M00B + fallback), About pane, and Stock menu escape')

def test_pet_moods_hats_usb_and_cameos(m):
    """Verify random USB spawn, real /proc/diskstats eating, thermal/sleepy/stuffed moods,
    midnight nightcap, hat milestone unlocks, and empty Mods + card-full cameos."""
    m.mount_table = b'/dev/mmcb1 /mnt/testcard exfat rw,relatime 0 0\n'
    m.sd_blocks, m.sd_bavail = 100000, 4000  # 4% free -> stuffed + card-full cameo
    m.cam_hot = 1
    m.battery_pct = 15  # <= 20% -> sleepy
    m.wall_sec = 1700006400 + 2 * 3600 + 1800  # 02:30 -> midnight nightcap
    m.call('astra_life', 1)
    m.call('astra_telemetry_poll', m.state, 1000)
    flags = m.call('astra_pet_live_flags', m.state)
    assert flags & 1, f'expected SLEEPY: {flags:#x}'
    assert flags & 2, f'expected HOT: {flags:#x}'
    assert flags & 4, f'expected STUFFED: {flags:#x}'
    assert flags & 8, f'expected NIGHT: {flags:#x}'
    # Hat unlocks: Crown (5) locked at 0 shots, unlocked at 100 shots
    assert m.call('astra_pet_hat_unlocked', m.state, 0) == 1
    assert m.call('astra_pet_hat_unlocked', m.state, 5) == 0
    s = m.read_state(); s.pet_photos = 100; m.write_state(s)
    assert m.call('astra_pet_hat_unlocked', m.state, 5) == 1
    # Empty Mods tab cameo + card-full sidebar cameo stay under 1900 rects
    s = m.read_state(); s.view = 1; s.tab = 3; s.popup = 0; m.write_state(s)
    m.rects.clear(); m.call('astra_draw', m.state, CANVAS, FILL | 1)
    assert 0 < len(m.rects) < 1900, len(m.rects)
    # Random USB spawn seed changes across separate plug-ins
    m.event(0x15040010, 1, 0, 2000)
    seed1 = m.call('astra_usb_seed', m.state)
    m.event(0x15040010, 0, 1, 2100)
    m.event(0x15040010, 1, 0, 2500)
    seed2 = m.call('astra_usb_seed', m.state)
    assert seed1 != 0 and seed2 != 0 and seed1 != seed2, (seed1, seed2)
    # Real /proc/diskstats transfer detection: idle -> XFER off, sector jump -> XFER on!
    m.diskstats = b' 250 31 mmcb1 10 0 1000 5 2 0 200 1 0 0 0\n'
    m.now = 2600; m.call('astra_post_render')
    assert not (m.call('astra_pet_live_flags', m.state) & 16)
    m.diskstats = b' 250 31 mmcb1 24 0 2400 9 2 0 200 1 0 0 0\n'
    m.now = 2900; m.rects.clear(); m.call('astra_post_render')
    assert (m.call('astra_pet_live_flags', m.state) & 16) and 0 < len(m.rects) < 1900
    # 60-second idle autosave flushes dirty pet state automatically when not recording/USB
    m.event(0x15040010, 0, 1, 3000)  # unplug USB
    s = m.read_state(); s.pet_enabled = 1; s.pet_photos = 77; s.pet_dirty = 1; s.pet_last_save_ms = 3000; m.write_state(s)
    m.pet_disk.pop(b'ASTRA_PET.DAT', None)
    m.call('astra_pet_tick', m.state, 64000)
    assert b'ASTRA_PET.DAT' in m.pet_disk and not m.read_state().pet_dirty
    m.call('astra_life', 0)
    print('PASS random USB spawn, /proc/diskstats eating, 60s autosave, hot/sleepy/stuffed moods, nightcap, unlocks, and cameos')


def test_draw_counts(m):
    addr = DATA+0x9000
    s = State(); s.active = 1
    m.u.mem_write(addr, bytes(s))
    assert m.call('astra_telemetry_init', addr) == 63
    m.call('astra_telemetry_poll', addr, 1000)
    s = State.from_buffer_copy(m.u.mem_read(addr, ctypes.sizeof(State)))
    s.active = 1; s.valid = 0x3ff
    s.waveform = s.red_frame = s.recording = 1
    s.ev_meter = 1; s.ev_tenths = -13; s.grid = 1; s.opacity = 2; s.iso = 4294967295
    s.shutter_num = s.shutter_den = 4294967295
    s.aperture_tenths = 9999; s.battery_pct = 100
    s.sd_seconds = s.rec_seconds = 359999
    for i in range(48): s.wave[i] = 255
    for i in range(8): s.fn_slots[i] = 0xffffffff
    maximum = {}
    def draw(label):
        m.u.mem_write(addr, bytes(s)); m.rects.clear()
        m.call('astra_draw', addr, CANVAS, FILL|1)
        maximum[label] = max(maximum.get(label, 0), len(m.rects))
        assert len(m.rects) < 1900, (label, len(m.rects))
    for mode in (0, 1):
        for grid in range(4):
            s.view = 0; s.mode = mode; s.grid = grid; draw('Live video' if mode else 'Live photo')
    s.view = 1
    for theme in range(4):
        s.opacity = 2 | (theme << 8)
        for tab in range(5):
            s.tab = tab
            for row in (0, 1, 5, 11):
                s.row = row; s.popup=0; s.rail_focus=0; draw(f'Menu tab {tab+1}')
                s.rail_focus=1; s.rail_tab=tab; draw('Rail')
                s.rail_focus=0; s.popup=1; s.group=3; s.popup_tab=4
                s.popup_sel=0; s.popup_first=0; draw('Category group')
                s.popup=2; s.popup_tab=tab; s.popup_row=0; s.popup_count=27
                for i in range(27): s.option_value[i]=i
                for sel in (0, 12, 26):
                    s.popup_sel=sel; s.popup_first=max(0,sel-5); draw('Category options')
                s.popup=3; s.popup_sel=s.popup_first=0; draw('Pet')
                s.popup=4; s.popup_sel=s.popup_first=0; draw('About')
                s.popup=0
    s.view = 2
    for slot in range(8):
        s.fn_slot = slot; draw('Fn')
    s.usb = 1; s.opacity = 2; s.tick_ms = 4500; draw('USB custom')
    assert 0 < maximum['USB custom'] < 1900
    s.opacity = 2 | (1 << 16); draw('USB bypass')
    assert maximum['USB bypass'] == 0
    s.usb = 0; s.opacity = 2; s.active = 0; draw('Inactive')
    assert maximum['Inactive'] == 0
    assert all(v > 0 for k, v in maximum.items() if k not in ('USB bypass', 'Inactive'))
    print('AstraUI max fillRect calls in stress cases', ', '.join(f'{k}={v}' for k,v in maximum.items()))


def test_lifecycle(m):
    m.call('astra_life', 1)
    s = m.read_state()
    assert s.active == 1 and s.ge == GE and s.skip_enabled == 1
    slot = HUB + 8
    assert struct.unpack('<I', m.u.mem_read(slot, 4))[0] == m.sym('astra_post_render') | 1
    assert bytes(m.u.mem_read(m.pend, 1)) == b'\1'
    assert m.call('astra_should_skip') == 1
    # Live View suppresses the stock widget tree too.
    m.call(m.obj+0x805842, DATA, 0x1234)
    assert m.calls[-1] == 'widget_skip'
    m.call('astra_post_render')
    assert m.clears[-1] == bytes(4)
    m.event(0x15010110, 1, 0, 200)
    m.event(0x15010110, 0, 1, 299)
    assert m.read_state().view == 1 and m.call('astra_should_skip') == 1
    m.call(m.obj+0x805842, DATA, 0x1234)
    assert m.calls[-1] == 'widget_skip'
    m.event(0x150100a0, 1, 0, 310)
    m.event(0x150100a0, 0, 1, 311)
    m.event(0x15010080, 1, 0, 312)
    m.event(0x15010080, 0, 1, 313)
    m.event(0x15010060, 1, 0, 314)
    m.event(0x15010060, 0, 1, 315)
    m.rects.clear(); m.call('astra_post_render')
    assert m.read_state().tab == 1 and m.rects
    # Touch left-sidebar tab selection: tab 2 (Look, y=180..239) and bottom-anchored tab 4 (Setup, y=420..479).
    m.event(0x11013001, 1, 0, 330, (40 << 16) | 200)
    m.event(0x11013001, 0, 1, 340, (40 << 16) | 200)
    m.call('astra_post_render')
    assert m.read_state().tab == 2
    assert m.clears[-1] is None  # Opaque Obsidian menu skips clear
    # Switch to Liquid Glass theme -> transparent RGBA clear so live view shows through!
    s = m.read_state(); s.opacity = 2 | (1 << 8); m.write_state(s)
    m.call('astra_post_render')
    assert m.clears[-1] == bytes(4)
    # Touch bottom-anchored Setup item on left sidebar.
    m.event(0x11013001, 1, 0, 345, (40 << 16) | 440)
    m.event(0x11013001, 0, 1, 348, (40 << 16) | 440)
    m.call('astra_post_render')
    assert m.read_state().tab == 4
    m.event(0x15010020, 1, 0, 350)
    assert m.read_state().view == 0 and m.call('astra_should_skip') == 1
    # By default (ASTRA_FN_ASTRA_ON == 0), Fn passes straight through to Sony's native Fn menu!
    before_fn = len(m.forwarded)
    m.event(0x15010120, 1, 0, 380)
    m.event(0x15010120, 0, 1, 390)
    assert m.read_state().view == 0 and len(m.forwarded) == before_fn + 2
    # Enabling Setup -> Keys -> Fn key: Astra (bit 20 of opacity) activates the Astra Fn drawer.
    s = m.read_state(); s.opacity |= (1 << 20); m.write_state(s)
    m.event(0x15010120, 1, 0, 400)
    m.event(0x15010120, 0, 1, 410)
    assert m.read_state().view == 2
    before_sensor = len(m.forwarded)
    m.event(0x150701d0, 0x18, 0, 420)
    m.call('astra_post_render')
    assert m.read_state().fn_slot == 0 and len(m.forwarded) == before_sensor+1
    # USB custom screen renders themed pet + battery while forwarding 100% of input to Sony;
    # pressing MENU drops cleanly to Sony's stock USB screen until unplug.
    m.event(0x15040010, 1, 0, 430)
    assert m.read_state().usb == 1 and m.read_state().view == 0
    assert m.call('astra_should_skip') == 1
    m.rects.clear(); m.call('astra_post_render'); assert 0 < len(m.rects) < 1900
    before_usb_menu = len(m.forwarded)
    m.event(0x15010110, 1, 0, 440); m.event(0x15010110, 0, 1, 450)
    assert len(m.forwarded) == before_usb_menu + 2
    assert m.read_state().view == 0 and m.read_state().stock_escape == 1
    assert m.call('astra_should_skip') == 0
    for _ in range(4): m.call('astra_post_render')
    m.rects.clear(); m.call('astra_post_render'); assert not m.rects
    m.event(0x15040010, 0, 1, 460)
    assert not m.read_state().usb and not m.read_state().stock_escape
    for _ in range(4): m.call('astra_post_render')
    assert m.call('astra_should_skip') == 1
    # Long MENU must deliver the saved native press and release.
    before = len(m.forwarded)
    m.event(0x15010110, 1, 0, 500)
    m.event(0x15010110, 0, 1, 3499)
    assert m.read_state().view == 1
    m.event(0x15010020, 1, 0, 3500)
    m.event(0x15010110, 1, 0, 4000)
    m.event(0x15010110, 0, 1, 7000)
    assert len(m.forwarded) == before+3 and m.read_state().view == 0
    assert m.call('astra_should_skip') == 0  # Stock menu owns the widgets.
    m.rects.clear()
    for _ in range(4): m.call('astra_post_render')
    assert not m.rects and m.read_state().clr_left == 0
    m.event(0x15010110, 1, 0, 7100)
    m.event(0x15010110, 0, 1, 7200)
    assert m.call('astra_should_skip') == 1
    m.event(0x150100f0, 1, 0, 7300)
    assert m.call('astra_should_skip') == 0  # Playback press.
    m.playback = 1
    for _ in range(4): m.call('astra_post_render')
    assert m.call('astra_should_skip') == 0 and m.read_state().playback == 2
    m.playback = 0; m.call('astra_post_render')
    assert m.call('astra_should_skip') == 1
    m.call('astra_life', 0)
    assert not m.read_state().active and m.call('astra_should_skip') == 0
    assert m.upm_disable >= 1 and m.upm_clear >= 1 and m.upm_release == 1
    assert bytes(m.u.mem_read(slot, 4)) == bytes(4)
    m.rects.clear(); m.call('astra_post_render'); assert not m.rects
    m.event(0x15010110, 1, 0, 3600)
    assert m.read_state().view == 0


def test_trampolines(m):
    s = m.read_state(); s.active = s.skip_enabled = 1
    m.write_state(s)
    m.u.mem_write(DISPATCH+32, struct.pack('<I', 0x11223344))
    firmware = FW.read_bytes()
    scratch = DATA+0xa000
    flags = 0xa80f0020
    def setup(event=EVENT):
        vals = [0x11110000+i*0x101 for i in range(len(REGS))]
        vals[0], vals[1], vals[2] = DATA+0x1234, DISPATCH, event
        vals[13], vals[14] = STACK+0xff00, STOP|1
        m.u.reg_write(UC_ARM_REG_CPSR, flags)
        for reg, value in zip(REGS, vals): m.u.reg_write(reg,value)
        return vals
    def replay(off, n, name, event=EVENT):
        m.u.mem_write(scratch, firmware[off:off+n])
        setup(event)
        m.u.emu_start(scratch|1, scratch+n, count=20)
        expected = [m.u.reg_read(reg) for reg in REGS]
        expected_flags = m.u.reg_read(UC_ARM_REG_CPSR) & 0xf80f0000
        expected_stack = bytes(m.u.mem_read(expected[13]+(16 if name == 'input' else 8), 16))
        setup(event); m.capture_at = name; m.snapshot = None
        m.u.emu_start((m.obj+off)|1, STOP, count=200000)
        assert m.snapshot is not None
        actual, cpsr = m.snapshot
        assert actual == expected, (name, actual, expected)
        assert cpsr & 0xf80f0000 == expected_flags, (name, hex(cpsr), hex(expected_flags))
        assert bytes(m.u.mem_read(actual[13]+(16 if name == 'input' else 8), 16)) == expected_stack
    # Nonmatching and invalid input all replay the exact stock prologue.
    m.u.mem_write(EVENT, struct.pack('<6I', 0x150700c0,0,1,0,0,0))
    for event in (EVENT, 0, EVENT+1, 0xdead0000): replay(0x883c7c, 12, 'input', event)
    s = m.read_state(); s.skip_enabled = 0; m.write_state(s)
    replay(0x805842, 14, 'widget')
    s = m.read_state(); s.skip_enabled = 1; s.view = 1; m.write_state(s)
    vals = setup(); m.capture_at = 'skip'; m.snapshot = None
    m.u.emu_start((m.obj+0x805842)|1, STOP, count=200000)
    assert m.snapshot is not None
    actual, cpsr = m.snapshot
    expected = vals.copy(); expected[4] = vals[0]; expected[5] = 0
    expected[13] -= 24; expected[7] = expected[13]
    assert actual == expected and cpsr & 0xf80f0000 == flags & 0xf80f0000
    assert struct.unpack('<4I', m.u.mem_read(actual[13]+8, 16)) == (vals[4],vals[5],vals[7],vals[14])
    # Consumed MENU press restores every caller register and stack pointer.
    m.u.mem_write(EVENT, struct.pack('<6I', 0x15010110,0,1,0,0,0))
    vals = setup(); m.capture_at = None
    m.u.emu_start((m.obj+0x883c7c)|1, STOP, count=200000)
    assert m.u.reg_read(UC_ARM_REG_PC) == STOP
    assert [m.u.reg_read(reg) for reg in REGS] == vals
    assert m.u.reg_read(UC_ARM_REG_CPSR) & 0xf80f0000 == flags & 0xf80f0000


def test_init_abort(m):
    for address in (m.obj+0x614ca8, m.obj+0x805842, m.obj+0x5e1078):
        original = bytes(m.u.mem_read(address, 1))
        m.u.mem_write(address, b'\0')
        m.call('astra_life', 1)
        assert not m.read_state().active
        assert bytes(m.u.mem_read(m.pend, 1)) == b'\0'
        m.call('astra_life', 0)
        m.u.mem_write(address, original)


def test_core_bridge(m):
    """Execute the live MLCR v2 core.bin bridge against the ACTUAL pinned core.bin payload
    (core.bin[0x14:], mapped without the 20-byte MLCR header exactly as mlv2.req does on camera)."""
    core_path = ROOT.parents[1] / 'companion_v097/reference/core_v2_legacy.bin'
    core_bytes = core_path.read_bytes()
    c_magic, c_ver, c_size, c_fnv, c_entry = struct.unpack_from('<5I', core_bytes, 0)
    assert (c_magic, c_ver, c_size, c_fnv, c_entry) == (0x52434c4d, 2, 0x29a8, 0xa61677a2, 1)
    core_payload = core_bytes[0x14:]
    assert len(core_payload) == c_size
    CORE_BASE = 0x20000000
    CTX_BASE = 0x21000000
    MOD_IMG = 0x22000000
    SHIM = DATA + 0xc000
    item_buf = DATA + 0x9980

    m.u.mem_map(CORE_BASE, (len(core_payload) + 4095) & ~4095)
    m.u.mem_write(CORE_BASE, core_payload)
    m.u.mem_map(CTX_BASE, 0x14000)
    m.u.mem_map(MOD_IMG, 0x4000)

    # Stub mod off_entry (at MOD_IMG + 0x100) and cfg_cb (at MOD_IMG + 0x120) as clean `bx lr`.
    # Track calls with Unicorn code hooks!
    off_calls, cb_calls = [], []
    m.u.mem_write(MOD_IMG + 0x100, b'\x70\x47')  # bx lr
    m.u.mem_write(MOD_IMG + 0x120, b'\x70\x47')  # bx lr
    def on_off(mu, *_): off_calls.append(mu.reg_read(UC_ARM_REG_R0))
    def on_cb(mu, *_): cb_calls.append(mu.reg_read(UC_ARM_REG_R0))
    m.u.hook_add(UC_HOOK_CODE, on_off, begin=MOD_IMG + 0x100, end=MOD_IMG + 0x101)
    m.u.hook_add(UC_HOOK_CODE, on_cb, begin=MOD_IMG + 0x120, end=MOD_IMG + 0x121)

    # Populate ShimState ("M2SH") EXACTLY as mlv2.req + core_init do on real camera:
    # +0x04 FNV (0xa61677a2), +0x08 payload_base, +0x0c load_count,
    # +0x10 ctx ("2CTX" v4), +0x14 set_root (+0x2224|1), +0x18 refresh (+0x2680|1), +0x1c open (+0x1c0c|1).
    m.u.mem_write(m.cmd + 0x2800, struct.pack('<I', SHIM))
    m.u.mem_write(SHIM, struct.pack('<8I',
                  0x4853324d, c_fnv, CORE_BASE, 1,
                  CTX_BASE, (CORE_BASE + 0x2224) | 1,
                  (CORE_BASE + 0x2680) | 1, (CORE_BASE + 0x1c0c) | 1))
    m.u.mem_write(SHIM + 0x100, struct.pack('<II', 0, 0))  # Matches real camera log!

    # Populate CoreState header: magic="2CTX", version=4, mod_count=3.
    m.u.mem_write(CTX_BASE, struct.pack('<III', 0x58544332, 4, 3))

    def write_mod(idx, name, enabled, flags, img, data_off, data_sz, on_off, off_off, cfg_cb, subs):
        base = CTX_BASE + 0x528 + idx * 0x644
        m.u.mem_write(base + 0x000, name.ljust(32, b'\0')[:32])
        m.u.mem_write(base + 0x08c, struct.pack('<BBBB', 2, enabled, 0, flags))
        m.u.mem_write(base + 0x094, struct.pack('<III', data_off, data_sz, img))
        m.u.mem_write(base + 0x0a8, struct.pack('<II', on_off, off_off))
        m.u.mem_write(base + 0x1f4, struct.pack('<BB', len(subs), 0))
        m.u.mem_write(base + 0x200, struct.pack('<I', cfg_cb))
        for si, (lbl, val, opts) in enumerate(subs):
            m.u.mem_write(base + 0x1f8 + si, bytes([val]))
            so = base + 0x204 + si * 0x88
            m.u.mem_write(so + 0x00, struct.pack('<BB2x', len(opts), val))
            m.u.mem_write(so + 0x04, lbl.ljust(24, b'\0')[:24])
            for oi, opt in enumerate(opts):
                m.u.mem_write(so + 0x1c + oi * 0x12, opt.ljust(18, b'\0')[:18])

    write_mod(0, b'AstraUI', 1, 0, MOD_BASE, 0x1000, 0x800, 0, 0, 0, [])
    write_mod(1, b'OpenGate 6K', 1, 0x20, MOD_IMG, 0x1000, 0x100, 0x100, 0x100, 0x120,
              [(b'Mode', 0, [b'4K 24p', b'6K OpenGate'])])
    write_mod(2, b'FilmSims', 0, 0x20, 0, 0, 0, 0, 0, 0,
              [(b'Stock', 1, [b'Classic', b'Kodak 2383', b'Velvia'])])

    # astra_life(1) must automatically bind core.bin via ShimState + 0x10..0x1c!
    m.logs.clear()
    m.call('astra_life', 1)
    assert any('CORE_BOUND' in line for line in m.logs), m.logs
    assert any('CORE_MODS 00000003' in line for line in m.logs), m.logs
    assert m.read_state().mod_api != 0

    def item_info(tab, row):
        assert m.call('astra_registry_item', m.state, tab, row, item_buf) == 1
        lbl_ptr, backend, key = struct.unpack('<III', m.u.mem_read(item_buf, 12))
        val_ptr = m.call('astra_registry_value', m.state, item_buf)
        return cstring(m.u, lbl_ptr).decode(), cstring(m.u, val_ptr).decode(), backend

    # MODS tab (tab 3) lists 2 visible mods (AstraUI hidden!), Video & Look auto-inject them!
    assert m.call('astra_registry_count', m.state, 3) == 2
    assert item_info(3, 0)[:2] == ('OpenGate 6K', 'On')
    assert item_info(3, 1)[:2] == ('FilmSims', 'Off')
    assert m.call('astra_registry_count', m.state, 0) == 14
    assert item_info(0, 13)[:2] == ('OpenGate 6K', 'On')
    assert m.call('astra_registry_count', m.state, 2) == 6
    assert item_info(2, 5)[:2] == ('FilmSims', 'Off')

    # Enter OpenGate 6K detail view: sub-option shows REAL human-readable name ("4K 24p")!
    m.call('astra_registry_activate', m.state, 3, 0, 1)
    assert m.read_state().mod_detail == 1
    assert item_info(3, 1)[:2] == ('Mode', '4K 24p')
    # Step sub-option -> runs REAL core.bin write_cfg (+0x19e4) + cfg_cb(2)!
    m.call('astra_registry_activate', m.state, 3, 1, 1)
    assert item_info(3, 1)[:2] == ('Mode', '6K OpenGate')
    assert bytes(m.u.mem_read(MOD_IMG + 0x1000, 1)) == b'\x01'
    assert cb_calls == [2]

    # Toggle OpenGate 6K OFF -> runs REAL core.bin mod_toggle (+0x1adc) + calls off_entry(0)!
    m.call('astra_registry_activate', m.state, 3, 0, 1)
    assert off_calls == [0]
    assert item_info(3, 0)[:2] == ('Power', 'Off')
    assert bytes(m.u.mem_read(CTX_BASE + 0x528 + 1 * 0x644 + 0x8d, 1)) == b'\x00'

    # Full UI navigation test on Tab 3 (Mods): grouped categories -> Color & Look -> FilmSims -> 1-tap Power & Stock!
    s = m.read_state(); s.view = 1; s.tab = 3; s.row = 1; s.mod_detail = 0; m.write_state(s)
    assert m.call('astra_menu_count', m.state) == 2  # 2 non-empty categories: Video & Codec, Color & Look
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # ENTER Color & Look -> category popup
    assert m.read_state().popup == 1 and m.read_state().group == 2 and m.read_state().mod_detail == 0
    assert m.call('astra_popup_items', m.state) == 1  # FilmSims
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # ENTER FilmSims -> Mod Detail
    assert m.read_state().popup == 1 and m.read_state().mod_detail == 1
    assert m.call('astra_popup_items', m.state) == 2  # Power + Stock
    m.call('astra_menu_navigate', m.state, 0x15010080, 0)  # DOWN to Stock
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # ENTER -> opens ASTRA_POP_OPTIONS (3 choices)
    assert m.read_state().popup == 2 and m.read_state().popup_count == 3 and m.read_state().popup_sel == 1
    m.call('astra_menu_navigate', m.state, 0x15010070, 0)  # UP to Classic (0)
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # ENTER -> commits sub-option 0!
    assert bytes(m.u.mem_read(CTX_BASE + 0x528 + 2 * 0x644 + 0x1f8, 1)) == b'\x00'

    # Self-protection: core_toggle must refuse to disable AstraUI (index 0).
    s = m.read_state()
    toggle_fn, = struct.unpack('<I', m.u.mem_read(s.mod_api + 24, 4))
    assert m.call(toggle_fn & ~1, 0) == 0
    assert bytes(m.u.mem_read(CTX_BASE + 0x528 + 0x8d, 1)) == b'\x01'

    m.call('astra_life', 0)

    # Negative check: mismatched core.bin FNV in ShimState must refuse to bind and log CORE_FAIL_STAGE!
    m.u.mem_write(SHIM + 4, struct.pack('<I', 0xdeadbeef))
    m.logs.clear()
    m.call('astra_life', 1)
    assert m.read_state().mod_api == 0
    assert any('CORE_FAIL_STAGE 00000005' in line for line in m.logs), m.logs
    m.call('astra_life', 0)


def test_cinema_pro_features(m):
    """Verify Shutter Angle auto-sync, Anamorphic/Dual Guides/Matte, Clip Alert, Profiles, Quick Keys, Safe Guard."""
    m.mount_table = b'/dev/mmcb1 /mnt/testcard exfat rw,noatime 0 0\n'
    m.movie = 1
    m.sony_vals[0x008] = 17  # 24p 100M
    m.shutter_num, m.shutter_den = 1, 125
    m.call('astra_life', 1)

    # 1. Shutter Angle 180 deg selection & auto-sync stepping slower toward 1/50 via ProcId 0x15b
    m.call('astra_registry_options', m.state, 0, 12, DATA + 0xa000)
    s = m.read_state(); s.popup_count = 5; m.write_state(s)
    assert m.call('astra_registry_select', m.state, 0, 12, 1) == 1
    assert ((m.read_state().red_frame >> 12) & 7) == 1
    m.now += 200
    m.sony_set_calls.clear()
    m.call('astra_post_render')
    assert (0x15b, 0) in m.sony_set_calls, f'Expected shutter step slower toward 1/50, got {m.sony_set_calls}'

    # Lock check at 1/50 @ 24p
    m.shutter_num, m.shutter_den = 1, 50
    m.now += 200
    m.call('astra_post_render')
    m.call('astra_shutter_angle_info', m.state, DATA + 0xa000, DATA + 0xa004)
    deg_x10, locked = struct.unpack('<Ii', bytes(m.u.mem_read(DATA + 0xa000, 8)))
    assert 1700 <= deg_x10 <= 1850 and locked == 1, (deg_x10, locked)

    # 2. Dual Aspect Guide (2.39+9:16), Matte 95%, Anamorphic 1.5x, Clip Alert Border
    s = m.read_state()
    s.grid = (7 << 8) | (3 << 12) | (2 << 16)
    s.waveform = 1 | (2 << 12)
    s.valid |= 128  # ASTRA_VALID_WAVE
    for i in range(48): s.wave[i] = 40
    s.wave[0] = 240; s.wave[47] = 240
    m.write_state(s)
    m.rects.clear(); m.rect_colors.clear()
    m.call('astra_draw', m.state, CANVAS, m.obj + 0x812344)
    assert 100 < len(m.rects) < 1900, f'Unexpected rect count {len(m.rects)}'
    colors = set(m.rect_colors)
    assert (232, 58, 54, 255) in colors, 'Missing red highlight-clip border'
    assert (56, 189, 248, 255) in colors, 'Missing cyan shadow-crush border'
    assert (245, 158, 11, 210) in colors, 'Missing amber dual-aspect guide line'
    assert (6, 8, 11, 242) in colors, 'Missing 95% matte mask fill'

    # 3. Profile Save / Reset / Reload round-trip (ASTRA_P1.DAT)
    assert m.call('astra_cfg_save', m.state, 1) == 1
    assert b'ASTRA_P1.DAT' in m.pet_disk
    saved_grid, saved_wave, saved_rf = s.grid, s.waveform, s.red_frame
    m.call('astra_registry_init', m.state)
    assert m.read_state().grid == 0
    assert m.call('astra_cfg_load', m.state, 1) == 1
    s2 = m.read_state()
    assert s2.grid == saved_grid and s2.waveform == saved_wave and s2.red_frame == saved_rf

    # 4. Quick Key activation (Shutter Angle cycle via ASTRA_QUICK_BIND | 5)
    m.call('astra_registry_activate_binding', m.state, 0x40000005)
    assert ((m.read_state().red_frame >> 12) & 7) == 2

    # 5. Safe-Mode Conflict Guard: OpenGate + 6K / RawFilm / FilmSims+Arri / PreCap+Bracket
    api = DATA + 0xb400
    funcs = [STOP + 0x400 + 0x10 * i for i in range(6)]
    mods = [
        (b'OpenGate7M3', 1), (b'Sixk2430', 0), (b'RawFilm', 0),
        (b'FilmSims3D', 1), (b'ArriCurves', 0), (b'PreCapture', 1), (b'BracketLab', 0),
    ]
    toggles = []
    def p_cnt(*_): m.ret(len(mods))
    def p_inf(*_):
        idx, out = m.u.reg_read(UC_ARM_REG_R0), m.u.reg_read(UC_ARM_REG_R1)
        if idx >= len(mods): m.ret(0); return
        m.u.mem_write(out, struct.pack('<32sII', mods[idx][0], mods[idx][1], 0)); m.ret(1)
    def p_sub(*_): m.ret(0)
    def p_tog(*_): toggles.append(m.u.reg_read(UC_ARM_REG_R0)); m.ret(1)
    def p_set(*_): m.ret(0)
    def p_act(*_): m.ret(0)
    for addr, fn in zip(funcs, (p_cnt, p_inf, p_sub, p_tog, p_set, p_act)):
        m.u.hook_add(UC_HOOK_CODE, fn, begin=addr, end=addr + 1)
    m.u.mem_write(api, struct.pack('<9I', 0x31504141, 1, 36, *(x | 1 for x in funcs)))
    assert m.call('astra_registry_bind', m.state, api) == 1
    for idx in (1, 2, 4, 6):
        assert m.call('astra_conflict_check', m.state, idx, DATA + 0xa000) == 1
    m.call('astra_registry_activate_binding', m.state, 0x80000002)  # try enabling Sixk2430
    assert toggles == [], f'Safe Guard failed to block Sixk2430: {toggles}'
    assert m.call('astra_active_warning', m.state, DATA + 0xa000) == 1

    # 6. Film Preset Pack Submenu: Look -> Film Sims 3D -> Pack Submenu -> Choose Pack -> Live Picker
    mods2 = [
        (b'Film Sims 3D', 0),
        (b'Recipe Lab', 0),
    ]
    act_log = []
    def p2_cnt(*_): m.ret(len(mods2))
    def p2_inf(*_):
        idx, out = m.u.reg_read(UC_ARM_REG_R0), m.u.reg_read(UC_ARM_REG_R1)
        if idx >= len(mods2): m.ret(0); return
        m.u.mem_write(out, struct.pack('<32sII', mods2[idx][0], mods2[idx][1] | 2, 0)); m.ret(1)
    def p2_act(*_):
        idx = m.u.reg_read(UC_ARM_REG_R0)
        act_log.append(idx)
        mods2[idx] = (mods2[idx][0], 0 if mods2[idx][1] else 1)
        m.ret(1)
    api2 = DATA + 0xb500
    funcs2 = [STOP + 0x480 + 0x10 * i for i in range(6)]
    for addr, fn in zip(funcs2, (p2_cnt, p2_inf, p_sub, p_tog, p_set, p2_act)):
        m.u.hook_add(UC_HOOK_CODE, fn, begin=addr, end=addr + 1)
    m.u.mem_write(api2, struct.pack('<9I', 0x31504141, 1, 36, *(x | 1 for x in funcs2)))
    assert m.call('astra_registry_bind', m.state, api2) == 1

    # Open Look tab (tab=2), select Film Sims 3D (row=5) -> enters ASTRA_POP_PACK (popup=5)
    m.u.mem_write(m.state + 0, struct.pack('<III', 1, 2, 5))
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # ENTER -> Pack Submenu
    sp = m.read_state()
    assert sp.popup == 5 and sp.popup_row == 2 and sp.popup_count == 8, (sp.popup, sp.popup_row, sp.popup_count)
    # Render Pack Submenu and verify fillRect budget <= 1900
    m.rects.clear()
    m.call('astra_post_render')
    assert 50 < len(m.rects) <= 1900, f'Pack submenu rect count out of range: {len(m.rects)}'
    # Move down to Pack 1 ("Cinema & ARRI") and select it -> sets fs3d_want_pack=2 and activates Film Sims 3D
    m.call('astra_menu_navigate', m.state, 0x15010080, 0)  # DOWN -> sel=1
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # ENTER -> enable pack 1 + exit menu
    assert act_log == [0], f'Expected Film Sims 3D action call, got {act_log}'
    assert m.read_state().view == 0 and m.read_state().popup == 0
    hub = struct.unpack('<I', m.u.mem_read(GE + 0x22c, 4))[0] - 0x41
    assert m.u.mem_read(hub + 0x200 + 130, 1)[0] == 2, 'Expected fs3d_want_pack == 2 (Cinema & ARRI)'
    # Re-open Film Sims 3D now that it's ON -> should include "Turn Off" as last row (count == 9)
    m.u.mem_write(m.state + 0, struct.pack('<III', 1, 2, 5))
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)
    sp2 = m.read_state()
    assert sp2.popup == 5 and sp2.popup_count == 9, (sp2.popup, sp2.popup_count)
    # Select Turn Off (index 8) -> disables mod cleanly
    assert m.call('astra_pack_select', m.state, 8) == 1
    assert act_log == [0, 0] and mods2[0][1] == 0

    m.call('astra_life', 0)
    assert b'ASTRA_CFG.DAT' in m.pet_disk
    print('PASS AstraUI Cinema Pro + Film Pack Submenu suite')


def test_tester_feedback_v2(m):
    """Verify all 7 tester feedback improvements:
    1. Stock Custom Keys & Stock Fn pass-through by default + optional Astra Fn toggle
    2. 2-level AA text emits translucent fringe rects within <1900 budget
    3. 1-tap direct toggles (binary settings, 0-sub-option mods, Power row in Mod Detail)
    4. Grouped Mods tab (4 categories, skip empty, Back returns to category)
    5. Touch-drag vertical scrolling (scrolls without activating; clean tap activates; live/playback passes through)
    6. Grouped Photo tab (5 categories covering all 17 settings)
    7. Multi-Selector joystick 8-way + hold-repeat + center push navigation."""
    m.call('astra_life', 1)

    # 1. Custom keys C1/C2/C3/AEL & Fn pass straight through to Sony by default
    before_fwd = len(m.forwarded)
    for k in (0x15010160, 0x15010170, 0x15010180, 0x15010220, 0x15010120):
        m.event(k, 1, 0, 100); m.event(k, 0, 1, 105)
    assert len(m.forwarded) == before_fwd + 10 and m.read_state().view == 0

    # Open Menu via short MENU press
    m.event(0x15010110, 1, 0, 150); m.event(0x15010110, 0, 1, 160)
    m.call('astra_post_render')
    assert m.read_state().view == 1

    # 2. Verify 2-level AA text emits translucent fringe rects (0 < a < 255) & stays < 1900
    m.rects.clear(); m.rect_colors.clear()
    m.call('astra_draw', m.state, CANVAS, FILL | 1)
    assert 0 < len(m.rects) < 1900
    assert any(0 < a < 255 for (_, _, _, a) in m.rect_colors), 'Expected AA fringe rects'

    # 7. Multi-Selector Joystick: 0x150104f0 bitmask (bit1=DOWN, bit0=UP, bit2=LEFT, bit3=RIGHT) + repeat + 0x15010460 push
    assert m.read_state().tab == 0 and m.read_state().row == 0
    m.event(0x150104f0, 0x02, 0x00, 200)          # Joy DOWN -> row 1
    m.event(0x150104f0, 0x02, 0x02, 240, repeat=1) # Joy DOWN hold-repeat -> row 2
    m.event(0x150104f0, 0x00, 0x02, 260)          # Joy release
    m.call('astra_post_render')
    assert m.read_state().row == 2, f'Joystick down failed: {m.read_state().row}'
    m.event(0x150104f0, 0x01, 0x00, 280)          # Joy UP -> row 1
    m.event(0x150104f0, 0x00, 0x01, 290)
    m.call('astra_post_render')
    assert m.read_state().row == 1
    # Joy LEFT -> rail focus; Joy DOWN -> Photo (tab 1); Joy PUSH (0x15010460) -> enter Photo
    m.event(0x150104f0, 0x04, 0x00, 300); m.event(0x150104f0, 0x00, 0x04, 305)
    m.event(0x150104f0, 0x02, 0x00, 310); m.event(0x150104f0, 0x00, 0x02, 315)
    m.event(0x15010460, 1, 0, 320);       m.event(0x15010460, 0, 1, 325)
    m.call('astra_post_render')
    assert m.read_state().tab == 1 and not m.read_state().rail_focus

    # 6. Grouped Photo tab: 5 categories covering all 17 Photo items
    assert m.call('astra_menu_count', m.state) == 5
    photo_total = 0
    for g in range(5):
        s = m.read_state(); s.tab = 1; s.row = g; s.popup = 0; m.write_state(s)
        m.call('astra_menu_navigate', m.state, 0x15010060, 0)
        assert m.read_state().popup == 1 and m.read_state().popup_tab == 1
        photo_total += m.call('astra_popup_items', m.state)
        m.call('astra_menu_back', m.state); m.call('astra_menu_frame', m.state, 500)
    assert photo_total == 17, f'Expected 17 grouped Photo items, got {photo_total}'

    # 3. 1-tap direct toggles: Setup -> Keys -> Fn key (row 0 = settings 41) toggles Stock <-> Astra without nested popup!
    s = m.read_state(); s.tab = 4; s.row = 2; s.popup = 0; m.write_state(s)  # Setup -> Keys
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)
    assert m.read_state().popup == 1 and m.read_state().group == 3 and m.read_state().popup_sel == 0
    assert not ((m.read_state().opacity >> 20) & 1)
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # 1-tap toggle Fn key -> Astra!
    assert m.read_state().popup == 1 and ((m.read_state().opacity >> 20) & 1) == 1  # Stays in Keys group!
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # 1-tap back to Stock!
    assert ((m.read_state().opacity >> 20) & 1) == 0

    # 3 & 4. Grouped Mods + 0-sub-option 1-tap mod toggle + Power 1-tap toggle in Mod Detail
    mods = [
        [b'OpenGate7M3', 0, 1],   # cat 0: Video & Codec (has 1 sub-option -> opens Mod Detail)
        [b'FilmSims3D', 0, 0],    # cat 1: Color & Look
        [b'VideoEyeAF', 0, 0],    # cat 2: Focus & IBIS (0 sub-options -> 1-tap direct toggle!)
        [b'NoTvNag', 0, 0],       # cat 3: Photo & Tools (0 sub-options -> 1-tap direct toggle!)
    ]
    def g_cnt(*_): m.ret(len(mods))
    def g_inf(*_):
        idx, out = m.u.reg_read(UC_ARM_REG_R0), m.u.reg_read(UC_ARM_REG_R1)
        if idx >= len(mods): m.ret(0); return
        m.u.mem_write(out, struct.pack('<32sII', mods[idx][0], mods[idx][1], mods[idx][2])); m.ret(1)
    def g_sub(*_):
        idx, sub, out = m.u.reg_read(UC_ARM_REG_R0), m.u.reg_read(UC_ARM_REG_R1), m.u.reg_read(UC_ARM_REG_R2)
        if idx != 0 or sub != 0: m.ret(0); return
        m.u.mem_write(out, struct.pack('<32sII', b'Desqueeze', 0, 3)); m.ret(1)
    def g_tog(*_):
        idx = m.u.reg_read(UC_ARM_REG_R0)
        mods[idx][1] ^= 1
        m.ret(1)
    def g_set(*_): m.ret(1)
    def g_act(*_): m.ret(1)
    api = DATA + 0xb700
    funcs = [STOP + 0x520 + 0x10 * i for i in range(6)]
    for addr, fn in zip(funcs, (g_cnt, g_inf, g_sub, g_tog, g_set, g_act)):
        m.u.hook_add(UC_HOOK_CODE, fn, begin=addr, end=addr + 1)
    m.u.mem_write(api, struct.pack('<9I', 0x31504141, 1, 36, *(x | 1 for x in funcs)))
    assert m.call('astra_registry_bind', m.state, api) == 1

    s = m.read_state(); s.tab = 3; s.row = 3; s.popup = 0; s.group = 0; s.mod_detail = 0; m.write_state(s)
    assert m.call('astra_menu_count', m.state) == 4  # All 4 mod categories present
    # Open Photo & Tools (row 3) -> 1-tap toggle NoTvNag (0 sub-options) directly ON without opening Mod Detail!
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)
    assert m.read_state().popup == 1 and m.read_state().group == 4 and m.read_state().mod_detail == 0
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)
    assert mods[3][1] == 1 and m.read_state().mod_detail == 0 and m.read_state().popup == 1
    # Back to Mods list, open Video & Codec (row 0) -> OpenGate7M3 -> Mod Detail -> 1-tap Power toggle!
    m.call('astra_menu_back', m.state); m.call('astra_menu_frame', m.state, 600)
    s = m.read_state(); s.row = 0; m.write_state(s)
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # Enter Video & Codec
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # Enter OpenGate7M3 Mod Detail
    assert m.read_state().popup == 1 and m.read_state().mod_detail == 1 and m.read_state().group == 1
    m.call('astra_menu_navigate', m.state, 0x15010060, 0)  # 1-tap Power -> ON (no [Off/On] popup!)
    assert mods[0][1] == 1 and m.read_state().popup == 1 and m.read_state().mod_detail == 1
    # Back from Mod Detail returns to Video & Codec category (not all the way out)
    m.call('astra_menu_back', m.state); m.call('astra_menu_frame', m.state, 700)
    assert m.read_state().popup == 1 and m.read_state().mod_detail == 0 and m.read_state().group == 1

    # 5. Touch-drag vertical scrolling on Video tab (scrolls rows without accidentally activating!)
    s = m.read_state(); s.view = 1; s.tab = 0; s.row = 0; s.popup = 0; s.group = 0; s.mod_detail = 0; m.write_state(s)
    m.event(0x11013001, 0x00000001, 0x00000000, 800, (300 << 16) | 340)  # DOWN
    m.event(0x11013001, 0x80000001, 0x00000001, 820, (300 << 16) | 290)  # MOVE -50px -> +1 row
    m.event(0x11013001, 0x80000001, 0x80000001, 840, (300 << 16) | 240)  # MOVE -50px -> +2 rows
    m.event(0x11013001, 0x00000000, 0x80000001, 860, (300 << 16) | 240)  # UP
    m.call('astra_post_render')
    assert m.read_state().row >= 2 and m.read_state().popup == 0, (m.read_state().row, m.read_state().popup)
    # Clean tap (no drag) activates row 0 ("File format" -> opens options popup)
    m.event(0x11013001, 0x00000001, 0x00000000, 900, (300 << 16) | 80)   # DOWN on row 0
    m.event(0x11013001, 0x00000000, 0x00000001, 910, (300 << 16) | 82)   # UP (+2px < 18px threshold)
    m.call('astra_post_render')
    assert m.read_state().popup == 2 and m.read_state().row == 0

    # Live / Playback touch events pass 100% through to Sony untouched!
    s = m.read_state(); s.view = 0; s.popup = 0; m.write_state(s)
    before_touch = len(m.forwarded)
    m.event(0x11013001, 0x00000001, 0x00000000, 950, (320 << 16) | 240)
    m.event(0x11013001, 0x80000001, 0x00000001, 960, (240 << 16) | 240)
    m.event(0x11013001, 0x00000000, 0x80000001, 970, (240 << 16) | 240)
    assert len(m.forwarded) == before_touch + 3

    m.call('astra_life', 0)
    print('PASS tester feedback v2 (stock Fn/keys, 2-level AA, 1-tap toggles, grouped Photo/Mods, touch-drag scroll, joystick)')

if __name__ == '__main__':
    for delta in (0, 0x01000000, 0x0606d000 - REF_BASE):
        test_loader_jumps(delta)
    for obj_delta, view_delta in ((0, 0), (0x01000000, -0x01000000), (0x0606d000 - REF_BASE, 0x300000)):
        test_telemetry(Machine(obj_delta, view_delta))
        test_sony_settings(Machine(obj_delta, view_delta))
        test_lifecycle(Machine(obj_delta, view_delta))
        test_trampolines(Machine(obj_delta, view_delta))
        test_init_abort(Machine(obj_delta, view_delta))
        failed = Machine(obj_delta, view_delta)
        failed.fail_flush = True
        failed.call('astra_life', 1)
        assert not failed.read_state().active
        print(f'PASS AstraUI loader, lifecycle, input, widget skip, USB, telemetry, pacing obj={obj_delta:#x} view={view_delta:#x}')
    test_draw_counts(Machine())
    test_menu_and_pet(Machine())
    test_stop_meter_about_and_stock_menu(Machine())
    test_pet_moods_hats_usb_and_cameos(Machine())
    test_cinema_pro_features(Machine())
    test_tester_feedback_v2(Machine())
    test_mod_adapter(Machine())
    test_core_bridge(Machine())
    print('PASS private mod adapter, live MLCR v2 core.bin bridge, sub-option cfg_cb, toggle, and self-protection')
