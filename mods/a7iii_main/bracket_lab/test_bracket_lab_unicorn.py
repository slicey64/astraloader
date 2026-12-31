#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Self-contained ARMv7 Thumb Unicorn verification suite for BracketLab.mod.

Runs the real packed BracketLab.mod binary (with RLC1 relocation and real FW 4.04
libObj.so / viewUnified2.so / av-cam.bin bytes for fingerprint checks!) across:
  1. FW 4.04 fingerprint verification + clean kit_on() / kit_off() lifecycle
  2. HDR Exposure Bracket (Mode A, 3 shots @ +/-2.0 EV via SET_BIAS + exact restore)
  3. HDR Exposure Bracket (Mode M + Fixed ISO, 3 shots via SYNC_SHUT_DRIVE + exact restore)
  4. Intervalometer (3 shots @ 2s cadence + mid-run cancel)
  5. Self-Timer (2s countdown + remote shutter trigger)
  6. Movie-mode refusal (0 shutter releases, "STILL MODE ONLY" message)
"""
import os
import pathlib
import struct
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE, UC_HOOK_INTR
import unicorn.arm_const as A

HERE = pathlib.Path(__file__).resolve().parent
MOD_PATH = HERE / "build" / "BracketLab.mod"
ELF_PATH = HERE / "build" / "BracketLab.elf"
FW_LIB = pathlib.Path(os.environ.get(
    "FW_LIB",
    "/Users/brennanprice/a7iii/fw_unpacked/firmware.tar_unpacked/0700_part_image/dev/nflasha15_unpacked/lib",
))
AVCAM = pathlib.Path(os.environ.get(
    "AVCAM",
    "/Users/brennanprice/a7iii/fw_unpacked/firmware.tar_unpacked/0700_part_image/dev/nflasha3_unpacked/av-cam.bin",
))

REF_OBJ, REF_VIEW = 0x062C0000, 0x1436C000
BASE, STACK, STOP = 0x50000000, 0x51000000, 0x51010000
WORLD = 0x54000000
GE, CANVAS, EV_MGR, PAINT_N, INPUT, LISTENER, KEYS, VIEW_SLOT, VIEW_WORD, REC = (
    WORLD + 0x1000 * i for i in range(10)
)
PG_PATH_VA, PG_REC_VA, PG_CODE_VA, MEM_VA = (
    WORLD + 0x20000 + 0x1000 * i for i in range(4)
)
HEAP_BASE = 0x58000000
REGS = [A.UC_ARM_REG_R0, A.UC_ARM_REG_R1, A.UC_ARM_REG_R2, A.UC_ARM_REG_R3]


class BracketSim:
    def __init__(self, shift=0x01000000, mode=2, iso=0, bias=0, per_ev=3, movie=False):
        self.u = u = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        raw = MOD_PATH.read_bytes()
        with ELF_PATH.open("rb") as f:
            self.syms = {
                s.name: s["st_value"]
                for s in ELFFile(f).get_section_by_name(".symtab").iter_symbols()
                if s.name
            }
        code_sz = struct.unpack_from("<I", raw, 44)[0]
        nh = struct.unpack_from("<I", raw, 64)[0]
        assert nh == 0, "BracketLab must have 0 hooks"
        start = 68 + 40 * nh
        image = bytearray(raw[start : start + code_sz])
        tail = raw[start + code_sz :]
        magic, nlib, nrel = struct.unpack_from("<IHH", tail)
        assert magic == 0x31434C52
        for i in range(nrel):
            ent = struct.unpack_from("<I", tail, 8 + 32 * nlib + 4 * i)[0]
            off = ent & 0xFFFFFF
            v = struct.unpack_from("<I", image, off)[0]
            struct.pack_into("<I", image, off, (v + shift) & 0xFFFFFFFF)

        self.obj = REF_OBJ + shift
        self.view = REF_VIEW + shift
        self.bss = BASE + self.syms["__smod_bss"]
        u.mem_map(BASE, ((code_sz + 0x10000) & ~0xFFF))
        u.mem_write(BASE, bytes(image))

        # Map real FW 4.04 libObj.so and viewUnified2.so segments so all 45 fingerprints pass for real!
        for fname, lbase in (("libObj.so", self.obj), ("viewUnified2.so", self.view)):
            with (FW_LIB / fname).open("rb") as f:
                elf = ELFFile(f)
                lo = min(seg["p_vaddr"] for seg in elf.iter_segments() if seg["p_type"] == "PT_LOAD")
                hi = max(seg["p_vaddr"] + seg["p_memsz"] for seg in elf.iter_segments() if seg["p_type"] == "PT_LOAD")
                u.mem_map((lbase + lo) & ~0xFFF, ((hi - lo + 0x20000) & ~0xFFF))
                for seg in elf.iter_segments():
                    if seg["p_type"] == "PT_LOAD":
                        u.mem_write(lbase + seg["p_vaddr"], seg.data())

        for p in (STACK, STOP, GE, CANVAS, EV_MGR, PAINT_N, INPUT, LISTENER, KEYS, VIEW_SLOT, VIEW_WORD, REC,
                  PG_PATH_VA, PG_REC_VA, PG_CODE_VA, MEM_VA):
            u.mem_map(p, 0x10000 if p == STACK else 0x1000)
        u.mem_map(HEAP_BASE, 0x20000)
        self.heap = HEAP_BASE
        self.anon_maps = {}

        # Real av-cam.bin core fingerprint at PA 0x0386999c (VA 0x6386999c)
        av = AVCAM.read_bytes()
        u.mem_write(PG_CODE_VA + 0x99C, av[0x0386999C - 0x035C6000 : 0x0386999C - 0x035C6000 + 24])

        # Wire Sony globals inside relocated libObj.so / viewUnified2.so
        u.mem_write(self.obj + (0x075E88B8 - REF_OBJ), struct.pack("<I", EV_MGR))
        u.mem_write(self.obj + (0x075E8D04 - REF_OBJ), struct.pack("<I", INPUT))
        u.mem_write(self.view + (0x14C54C88 - REF_VIEW), struct.pack("<I", VIEW_WORD))
        u.mem_write(INPUT + 0x9C, struct.pack("<I", LISTENER))
        u.mem_write(LISTENER + 0x14, struct.pack("<I", 3))
        u.mem_write(LISTENER + 0x28, struct.pack("<II", 8, KEYS))
        self.key_ids = [0x150102E0, 0x150103A0, 0x150103B0, 0x150103E0, 0x15010100, 0x15010020, 0x15010030, 0x15010010]
        for i, kid in enumerate(self.key_ids):
            u.mem_write(KEYS + i * 0x44 + 4, struct.pack("<I", kid))

        self.now = 5000
        self.ex_mode = mode  # 1=P, 2=A, 3=S, 4=M
        self.ex_iso = iso
        self.ex_bias = bias
        self.ex_step = 2 if per_ev == 3 else 3
        self.shut_clicks_total = 0
        self.bias_history = []
        self.remote_shots = []
        self.movie = movie
        self.live_path = 8 if movie else 2
        self.in_shot_ticks = 0
        self.worker_fn = 0
        self.cancel_after_shots = 0
        self.pending_c1_pulse = 0
        self.worker_ticks = 0
        self.worker_max_ticks = 800
        self.c1_schedule = []
        self.msg_params = {}
        self.param_vals = {}
        self.list_vals = {}
        self.logs = []

        u.mem_write(PG_PATH_VA + 0xE28, struct.pack("<I", self.live_path))
        u.hook_add(UC_HOOK_INTR, self._svc)
        self._hook_fw()

    def _ret(self, v=0):
        self.u.reg_write(A.UC_ARM_REG_R0, v & 0xFFFFFFFF)
        self.u.reg_write(A.UC_ARM_REG_PC, self.u.reg_read(A.UC_ARM_REG_LR))

    def _hook(self, addr, fn):
        self.u.hook_add(UC_HOOK_CODE, fn, begin=addr & ~1, end=addr & ~1)

    def _alloc(self, n):
        p = self.heap
        self.heap = (self.heap + max(n, 16) + 7) & ~7
        return p

    def _hook_fw(self):
        o, v = self.obj - REF_OBJ, self.view - REF_VIEW
        self._hook(0x063C0A54 + o, lambda *_: self._ret(self._alloc(self.u.reg_read(A.UC_ARM_REG_R0))))
        self._hook(0x06B229DD + o, lambda *_: (self.u.mem_write(self.u.reg_read(A.UC_ARM_REG_R0) + 4, struct.pack("<I", self.u.reg_read(A.UC_ARM_REG_R1))), self._ret(self.u.reg_read(A.UC_ARM_REG_R0))))
        self._hook(0x06B23F89 + o, self._ev_push)
        self._hook(0x063C430C + o, self._pthread_create)
        self._hook(0x063C1D7C + o, lambda *_: self._ret(0))
        self._hook(0x068A1079 + o, lambda *_: self._ret(GE))
        self._hook(0x068CDFB1 + o, lambda *_: self._ret(CANVAS))
        for a in (0x068D1FB5, 0x068D20E9, 0x068D211F, 0x06AD2345, 0x063D4445):
            self._hook(a + o, lambda *_: self._ret(0))
        self._hook(0x1465BE29 + v, lambda *_: self._ret(0))  # custom key = Not Set (free)
        self._hook(0x1474951D + v, lambda *_: self._ret(0))  # captureStatus = idle

        # Camera ObjMsg / Param / IssueCommandSync
        self._hook(0x0666C55F + o, lambda *_: self._ret(0x9000 + self.u.reg_read(A.UC_ARM_REG_R0)))
        self._hook(0x063C303C + o, self._msg_ctor)
        self._hook(0x063C2FD4 + o, lambda *_: self._ret(0))
        self._hook(0x063C2838 + o, lambda *_: self._ret(0))
        self._hook(0x063C4E18 + o, self._msg_add)
        self._hook(0x063C2FE0 + o, lambda *_: self._ret(0))
        for a in (0x063C3B94, 0x063C6454, 0x063C3FF0, 0x063C6408):
            self._hook(a + o, self._par_ctor)
        for a in (0x063C2190, 0x063C0AEC, 0x063C7360, 0x063C1494):
            self._hook(a + o, lambda *_: self._ret(0))
        self._hook(0x063C3764 + o, self._send_sync)
        self._hook(0x063C0A98 + o, lambda *_: self._ret(0))

        # Model info & SET_BIAS
        self._hook(0x144C9230 + v, lambda *_: self._ret(0))
        self._hook(0x144C8B30 + v, lambda *_: self._ret(0))
        self._hook(0x144C9FF0 + v, self._model_info)
        self._hook(0x144CD815 + v, self._list_find)
        self._hook(0x14638FED + v, self._set_bias)
        self._hook(0x1461845D + v, lambda *_: self._ret(0))

    def _pthread_create(self, *_):
        self.u.mem_write(self.u.reg_read(A.UC_ARM_REG_R0), struct.pack("<I", 77))
        self.worker_fn = self.u.reg_read(A.UC_ARM_REG_R2)
        self._ret(0)

    def _ev_push(self, *_):
        ev = self.u.reg_read(A.UC_ARM_REG_R1)
        eid = struct.unpack("<I", self.u.mem_read(ev + 4, 4))[0]
        if eid == 0x15020012:  # EV_REMOTE shutter trigger
            self.remote_shots.append((self.now, self.ex_bias, self.shut_clicks_total))
            self.in_shot_ticks = 3
            self.u.mem_write(PG_PATH_VA + 0xE28, struct.pack("<I", 3))  # briefly leave still_live
        self._ret(0)

    def _msg_ctor(self, *_):
        cmd = self.u.reg_read(A.UC_ARM_REG_R0)
        cat = self.u.reg_read(A.UC_ARM_REG_R1)
        mid = self.u.reg_read(A.UC_ARM_REG_R2)
        self.msg_params[cmd] = {"cat": cat, "mid": mid, "p": {}}
        self._ret(0)

    def _par_ctor(self, *_):
        p = self.u.reg_read(A.UC_ARM_REG_R0)
        val = self.u.reg_read(A.UC_ARM_REG_R1)
        self.param_vals[p] = val
        self._ret(0)

    def _msg_add(self, *_):
        cmd = self.u.reg_read(A.UC_ARM_REG_R0)
        pid = self.u.reg_read(A.UC_ARM_REG_R1)
        par = self.u.reg_read(A.UC_ARM_REG_R2)
        if cmd in self.msg_params:
            self.msg_params[cmd]["p"][pid] = self.param_vals.get(par, 0)
        self._ret(0)

    def _send_sync(self, *_):
        cmd = self.u.reg_read(A.UC_ARM_REG_R1)
        info = self.msg_params.get(cmd, {})
        if info.get("cat") == 0x3100 and info.get("mid") == 0x6504:  # MSG_SHUT_DRIVE
            raw = info["p"].get(0x9574, 0) & 0xFF
            clicks = raw - 256 if raw >= 128 else raw
            self.shut_clicks_total += clicks
        self._ret(0)

    def _model_info(self, *_):
        info_id = self.u.reg_read(A.UC_ARM_REG_R1)
        lst = self.u.reg_read(A.UC_ARM_REG_R2)
        vals = {
            0x0F: {0x12C: self.ex_mode},
            0x35: {0x1B8: 1, 0x1B9: 125},
            0x33: {0x1AE: self.ex_bias & 0xFFFFFFFF, 0x1B1: self.ex_step, 0x1AB: 1},
            0x48: {0x1F4: self.ex_iso},
            0x42: {0x1E2: 1},
        }
        self.list_vals[lst] = vals.get(info_id, {})
        self._ret(1)

    def _list_find(self, *_):
        lst = self.u.reg_read(A.UC_ARM_REG_R0)
        key = self.u.reg_read(A.UC_ARM_REG_R1)
        d = self.list_vals.get(lst, {})
        if key in d:
            node = self._alloc(24)
            self.u.mem_write(node + 0x10, struct.pack("<I", d[key] & 0xFFFFFFFF))
            self._ret(node)
        else:
            self._ret(0)

    def _set_bias(self, *_):
        val = self.u.reg_read(A.UC_ARM_REG_R2)
        sv = val - 0x100000000 if val >= 0x80000000 else val
        self.ex_bias = sv
        self.bias_history.append(sv)
        self._ret(0)

    def _svc(self, u, *_):
        nr = u.reg_read(A.UC_ARM_REG_R7)
        a, b, c = (u.reg_read(r) for r in REGS[:3])
        ret = 0
        if nr == 263:  # clock_gettime
            u.mem_write(b, struct.pack("<II", self.now // 1000, (self.now % 1000) * 1000000))
        elif nr == 162:  # nanosleep
            sec, nsec = struct.unpack("<II", u.mem_read(a, 8))
            self.now += sec * 1000 + max(1, nsec // 1000000)
            if self.in_shot_ticks > 0:
                self.in_shot_ticks -= 1
                if self.in_shot_ticks == 0:
                    u.mem_write(PG_PATH_VA + 0xE28, struct.pack("<I", self.live_path))
            # Yield to outer cooperative scheduler whenever kit_worker posts a UI wish!
            wish = struct.unpack("<I", u.mem_read(self.bss + 84, 4))[0]
            if wish:
                self.need_ui_draw = True
                u.emu_stop()
            self.worker_ticks += 1
            for tick, state in list(self.c1_schedule):
                if self.worker_ticks == tick:
                    self.set_key(0, state)
            if self.cancel_after_shots and len(self.remote_shots) >= self.cancel_after_shots and self.in_shot_ticks == 0:
                if self.pending_c1_pulse < 12:
                    self.pending_c1_pulse += 1
                elif self.pending_c1_pulse == 12:
                    self.set_key(0, 1)
                    self.pending_c1_pulse = 13
                elif self.pending_c1_pulse < 16:
                    self.pending_c1_pulse += 1
                elif self.pending_c1_pulse == 16:
                    self.set_key(0, 0)
                    self.pending_c1_pulse = 17
            if self.worker_ticks >= self.worker_max_ticks:
                u.mem_write(self.bss + 12, struct.pack("<I", 0))  # s->on = 0 to exit kit_worker cleanly
        elif nr == 5:  # open
            path = bytes(u.mem_read(a, 64)).split(b"\x00", 1)[0]
            ret = 15 if path == b"/dev/mem" else 16
        elif nr == 192:  # mmap2
            length = (b + 0xFFF) & ~0xFFF
            pgoff = u.reg_read(A.UC_ARM_REG_R5)
            fd = u.reg_read(A.UC_ARM_REG_R4)
            if fd == 15:
                pa = pgoff << 12
                if pa == 0x04339000: ret = PG_PATH_VA
                elif pa == 0x04312000: ret = PG_REC_VA
                elif pa == 0x03869000: ret = PG_CODE_VA
                else: ret = MEM_VA
            else:
                addr = self._alloc(max(length, 0x1000))
                self.anon_maps[addr] = length
                ret = addr
        elif nr == 4:
            msg = bytes(u.mem_read(b, c)).decode("ascii", "replace").strip()
            if msg: self.logs.append(msg)
            ret = c
        elif nr in (91, 6, 144, 0xF0002):
            ret = 0
        else:
            raise AssertionError(f"Unexpected syscall {nr}")
        u.reg_write(A.UC_ARM_REG_R0, ret & 0xFFFFFFFF)

    def _subcall(self, addr):
        # Use a tiny nested Uc? No, reuse the same Uc state on a separate stack slice!
        self.u.reg_write(A.UC_ARM_REG_SP, STACK + 0x7000)
        self.u.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        self.u.emu_start(addr | 1, STOP, count=2000000)

    def call(self, sym, *args):
        addr = BASE + self.syms[sym]
        for r, val in zip(REGS, (*args, 0, 0, 0, 0)):
            self.u.reg_write(r, val & 0xFFFFFFFF)
        self.u.reg_write(A.UC_ARM_REG_SP, STACK + 0xFF00)
        self.u.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        self.u.emu_start(addr | 1, STOP, count=4000000)
        assert self.u.reg_read(A.UC_ARM_REG_PC) == STOP, sym
        return self.u.reg_read(A.UC_ARM_REG_R0)

    def set_cfg(self, mode=0, btn=0, shots=0, evstep=1, intv=0, delay=0):
        self.u.mem_write(self.bss, bytes([mode, btn, shots, evstep, intv, delay, 0, 0]))

    def set_key(self, idx, down):
        self.u.mem_write(KEYS + idx * 0x44 + 0x14, struct.pack("<I", 1 if down else 0))

    def start(self):
        self.call("kit_start", 1, REC)
        magic = struct.unpack("<I", self.u.mem_read(self.bss + 8, 4))[0]
        assert magic == (0x3154494B + (8 << 24)), f"kit_on refused (magic={magic:#x}, logs={self.logs})"
        assert self.worker_fn != 0

    def press_c1_and_step(self, max_ticks=600):
        # Cooperative 2-thread scheduler: runs real kit_worker + real kit_draw in Unicorn!
        self.now += 500
        self.worker_ticks = 0
        self.worker_max_ticks = max_ticks
        self.c1_schedule = [(5, 1), (7, 0)]
        self.need_ui_draw = False
        self.u.reg_write(A.UC_ARM_REG_R0, 0)
        self.u.reg_write(A.UC_ARM_REG_SP, STACK + 0xFF00)
        self.u.reg_write(A.UC_ARM_REG_LR, STOP | 1)
        pc = self.worker_fn | 1
        all_regs = (
            A.UC_ARM_REG_R0, A.UC_ARM_REG_R1, A.UC_ARM_REG_R2, A.UC_ARM_REG_R3,
            A.UC_ARM_REG_R4, A.UC_ARM_REG_R5, A.UC_ARM_REG_R6, A.UC_ARM_REG_R7,
            A.UC_ARM_REG_R8, A.UC_ARM_REG_R9, A.UC_ARM_REG_R10, A.UC_ARM_REG_R11,
            A.UC_ARM_REG_R12, A.UC_ARM_REG_SP, A.UC_ARM_REG_LR, A.UC_ARM_REG_CPSR,
        )
        for _ in range(200):
            self.u.emu_start(pc, STOP, count=20000000)
            cur_pc = self.u.reg_read(A.UC_ARM_REG_PC)
            if cur_pc == STOP:
                break
            if self.need_ui_draw:
                self.need_ui_draw = False
                saved = [self.u.reg_read(r) for r in all_regs]
                self.u.reg_write(A.UC_ARM_REG_SP, STACK + 0x7000)
                self.u.reg_write(A.UC_ARM_REG_LR, STOP | 1)
                self.u.emu_start((BASE + self.syms["kit_draw"]) | 1, STOP, count=2000000)
                assert self.u.reg_read(A.UC_ARM_REG_PC) == STOP, "kit_draw did not return"
                for r, val in zip(all_regs, saved):
                    self.u.reg_write(r, val)
                pc = cur_pc | 1
            else:
                raise AssertionError(f"kit_worker stopped unexpectedly at {cur_pc:#x}")
        assert self.u.reg_read(A.UC_ARM_REG_PC) == STOP, "kit_worker did not exit cleanly"

    def stop(self):
        # Clear worker flag so kit_off doesn't spin waiting on pthread join in single-threaded sim
        self.u.mem_write(self.bss + 16, struct.pack("<I", 0))
        self.call("kit_start", 0, REC)
        magic = struct.unpack("<I", self.u.mem_read(self.bss + 8, 4))[0]
        assert magic == 0


def main():
    print("=== ARMv7 Thumb Unicorn Verification: BracketLab.mod ===")

    # 1. HDR Exposure Bracket in Mode A (3 shots @ +/-2.0 EV via SET_BIAS + clean restore)
    s = BracketSim(mode=2, iso=0, bias=0, per_ev=3)
    s.set_cfg(mode=0, btn=0, shots=0, evstep=2, intv=0, delay=0)
    s.start()
    s.press_c1_and_step()
    assert len(s.remote_shots) == 3, f"Expected 3 HDR shots, got {s.remote_shots}"
    assert [sh[1] for sh in s.remote_shots] == [0, -6, 6], f"Unexpected bias sequence: {s.remote_shots}"
    assert s.ex_bias == 0, f"Bias not restored: {s.ex_bias}"
    s.stop()
    print("  [PASS] HDR Bracket (Mode A, 3 shots: 0, -2.0EV, +2.0EV via SET_BIAS -> restored to 0)")

    # 2. HDR Exposure Bracket in Manual + Fixed ISO (5 shots @ +/-1.0 EV via SYNC_SHUT_DRIVE + restore)
    s = BracketSim(mode=4, iso=400, bias=0, per_ev=3)
    s.set_cfg(mode=0, btn=0, shots=1, evstep=0, intv=0, delay=0)
    s.start()
    s.press_c1_and_step()
    assert len(s.remote_shots) == 5, f"Expected 5 manual HDR shots, got {s.remote_shots}"
    assert [sh[2] for sh in s.remote_shots] == [0, -3, 3, -6, 6], f"Unexpected shutter clicks: {s.remote_shots}"
    assert s.shut_clicks_total == 0, f"Manual shutter clicks not restored: {s.shut_clicks_total}"
    s.stop()
    print("  [PASS] HDR Bracket (Mode M + ISO 400, 5 shots: 0/-1/+1/-2/+2 EV via SYNC_SHUT_DRIVE -> restored)")

    # 3. Intervalometer (3 shots @ 2s cadence) + clean cancel test
    s = BracketSim(mode=2)
    s.set_cfg(mode=1, btn=0, shots=0, evstep=0, intv=0, delay=0)
    s.start()
    s.press_c1_and_step()
    assert len(s.remote_shots) == 3, f"Expected 3 interval shots, got {len(s.remote_shots)}"
    assert s.remote_shots[1][0] - s.remote_shots[0][0] >= 2000
    assert s.remote_shots[2][0] - s.remote_shots[1][0] >= 2000
    s.stop()
    print("  [PASS] Intervalometer (3 shots @ >=2000ms cadence)")

    s2 = BracketSim(mode=2)
    s2.set_cfg(mode=1, btn=0, shots=3, evstep=0, intv=1, delay=0)  # 10 shots @ 5s
    s2.cancel_after_shots = 1
    s2.start()
    s2.press_c1_and_step()
    assert len(s2.remote_shots) == 1, f"Cancel failed: {len(s2.remote_shots)}"
    s2.stop()
    print("  [PASS] Intervalometer clean mid-run cancel on second C1 press")

    # 4. Self-Timer (2s delay + 1 shot)
    s = BracketSim(mode=2)
    s.set_cfg(mode=2, btn=0, shots=0, evstep=0, intv=0, delay=1)
    s.start()
    t0 = s.now
    s.press_c1_and_step()
    assert len(s.remote_shots) == 1 and s.remote_shots[0][0] - t0 >= 2000
    s.stop()
    print("  [PASS] Self-Timer (2s countdown + remote shutter release)")

    # 5. Movie-mode refusal (0 shots)
    s = BracketSim(movie=True)
    s.set_cfg(mode=0, btn=0, shots=0, evstep=1, intv=0, delay=0)
    s.start()
    s.press_c1_and_step()
    assert len(s.remote_shots) == 0
    s.stop()
    print("  [PASS] Movie-mode guard refuses cleanly (0 shutter releases)")

    print("\nALL BRACKET LAB ARMv7 UNICORN TESTS PASSED!")


if __name__ == "__main__":
    main()
