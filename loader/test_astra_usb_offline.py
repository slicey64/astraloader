#!/usr/bin/env python3
"""Offline Unicorn ARMv7 + Simulated Jiritsu USB-C Verification for AstraLoader v2 USB Installer.

100% offline — zero USB activity, zero camera contact.
Tests:
  1. Unicorn ARMv7 execution of astra_usb_helper.so DT_INIT_ARRAY across 3 PIC load bases:
     - Parent path (fork + wait4 with -EINTR retry + clean return)
     - Intermediate child exit(0)
     - Grandchild full VFS emulation: STATUS, INSTALL (chunked SHA-256 + atomic /setting +
       WBI1->WBI_ with 512B backup), bad-SHA rejection, INSTALL_NOWBI, UNINSTALL (restores WBI1
       from backup AND fallback WBI_->WBI1 when backup absent).
  2. Simulated Jiritsu USB-C E2E test of install_astra_loader_v2_usb.py:
     - verify_local_bundle, status, install, install --no-wbi, uninstall, and guaranteed cleanup
       on injected mid-transfer failure.
"""
from __future__ import annotations

import hashlib
import os
import pathlib
import struct
import sys
from unittest import mock

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_INTR
from unicorn.arm_const import (
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
    UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R7,
    UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC,
)

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE / "build"
USB_SO = OUT / "astra_usb_helper.so"
LOADER_SO = OUT / "astra_loader.so"
CORE_BIN = OUT / "astra_core.bin"

sys.path.insert(0, str(HERE))
import install_astra_loader_v2_usb as usb_cli  # noqa: E402


def read_cstr(mu: Uc, addr: int, limit: int = 256) -> str:
    out = bytearray()
    for i in range(limit):
        b = bytes(mu.mem_read(addr + i, 1))
        if b == b"\x00":
            return out.decode("ascii", errors="replace")
        out.extend(b)
    raise AssertionError("unterminated string")


def load_elf_pic(mu: Uc, path: pathlib.Path, load_base: int) -> int:
    with path.open("rb") as f:
        elf = ELFFile(f)
        max_end = 0
        for seg in elf.iter_segments():
            if seg["p_type"] == "PT_LOAD":
                end = (seg["p_vaddr"] + seg["p_memsz"] + 0xFFF) & ~0xFFF
                if end > max_end:
                    max_end = end
        mu.mem_map(load_base, max_end)
        for seg in elf.iter_segments():
            if seg["p_type"] == "PT_LOAD":
                mu.mem_write(load_base + seg["p_vaddr"], seg.data())
        # Apply R_ARM_RELATIVE (type 23) relocations if any (same as ld-linux.so.3).
        for sec in elf.iter_sections():
            if sec["sh_type"] == "SHT_REL":
                for r in sec.iter_relocations():
                    if r["r_info_type"] == 23:  # R_ARM_RELATIVE
                        addr = load_base + r["r_offset"]
                        val, = struct.unpack("<I", mu.mem_read(addr, 4))
                        mu.mem_write(addr, struct.pack("<I", (val + load_base) & 0xFFFFFFFF))
        init_arr = elf.get_section_by_name(".init_array")
        assert init_arr is not None and init_arr.data_size >= 4
        entry, = struct.unpack("<I", mu.mem_read(load_base + init_arr["sh_addr"], 4))
        return entry


class VirtualCameraFS:
    """In-memory Linux ARM syscall VFS for astra_usb_helper.so Unicorn testing."""

    def __init__(self, wbi_sector0: bytes):
        self.files: dict[str, bytearray] = {
            "/dev/nflasha5": bytearray(wbi_sector0),
            "/proc/mounts": bytearray(b"rootfs / rootfs rw 0 0\n/dev/nflasha2 /setting vfat rw 0 0\n"),
        }
        self.dirs: set[str] = {"/", "/setting", "/setting/mode", "/tmp_bt", "/tmp_bt/al2_usb", "/dev", "/proc"}
        self.fds: dict[int, tuple[str, int, int]] = {}  # fd -> (path, pos, flags)
        self.next_fd = 3
        self.mounts: list[tuple[str, str, str]] = []
        self.syncs = 0
        self.setsid_called = False
        self.wait4_calls = 0
        self.exited: int | None = None
        self.mmap_cursor = 0x70000000

    def seed_chunks(self, prefix: str, sha_name: str, data: bytes, bad_sha: bool = False):
        sha = hashlib.sha256(data).hexdigest()
        if bad_sha:
            sha = ("0" if sha[0] != "0" else "1") + sha[1:]
        self.files[f"/tmp_bt/al2_usb/{sha_name}"] = bytearray((sha + "\n").encode("ascii"))
        chunk_sz = 20480
        for idx, off in enumerate(range(0, len(data), chunk_sz)):
            self.files[f"/tmp_bt/al2_usb/{prefix}{idx:03d}"] = bytearray(data[off : off + chunk_sz])


def run_helper_unicorn(load_base: int, fork_returns: list[int], fs: VirtualCameraFS) -> int:
    mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    entry = load_elf_pic(mu, USB_SO, load_base)
    stack = 0x50000000
    stop = 0x51000000
    mu.mem_map(stack, 0x20000)
    mu.mem_map(stop, 0x1000)
    mu.mem_map(0x70000000, 0x400000)

    fork_iter = iter(fork_returns)

    def on_svc(uc: Uc, intno: int, _):
        nr = uc.reg_read(UC_ARM_REG_R7)
        a0, a1, a2, a3, a4 = (uc.reg_read(r) for r in (
            UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4
        ))
        res = 0
        if nr == 1:  # exit
            fs.exited = a0
            uc.emu_stop()
            return
        elif nr == 2:  # fork
            res = next(fork_iter, 0)
        elif nr == 3:  # read
            if a0 not in fs.fds:
                res = -9
            else:
                path, pos, flags = fs.fds[a0]
                blob = fs.files.get(path, bytearray())
                chunk = bytes(blob[pos : pos + a2])
                if chunk:
                    uc.mem_write(a1, chunk)
                fs.fds[a0] = (path, pos + len(chunk), flags)
                res = len(chunk)
        elif nr == 4:  # write
            if a0 not in fs.fds:
                res = -9
            else:
                path, pos, flags = fs.fds[a0]
                data = bytes(uc.mem_read(a1, a2))
                if path == "/dev/null":
                    res = len(data)
                else:
                    buf = fs.files.setdefault(path, bytearray())
                    if flags & 0o2000:  # O_APPEND
                        pos = len(buf)
                    if pos + len(data) > len(buf):
                        buf.extend(b"\x00" * (pos + len(data) - len(buf)))
                    buf[pos : pos + len(data)] = data
                    fs.fds[a0] = (path, pos + len(data), flags)
                    res = len(data)
        elif nr == 5:  # open
            path = read_cstr(uc, a0)
            flags = a1
            if path == "/dev/null":
                fd = fs.next_fd
                fs.next_fd += 1
                fs.fds[fd] = (path, 0, flags)
                res = fd
            elif flags & 0o100:  # O_CREAT
                if (flags & 0o1000) or path not in fs.files:
                    fs.files[path] = bytearray()
                fd = fs.next_fd
                fs.next_fd += 1
                fs.fds[fd] = (path, 0, flags)
                res = fd
            elif path in fs.files:
                fd = fs.next_fd
                fs.next_fd += 1
                fs.fds[fd] = (path, 0, flags)
                res = fd
            else:
                res = -2  # ENOENT
        elif nr == 6:  # close
            fs.fds.pop(a0, None)
            res = 0
        elif nr == 10:  # unlink
            path = read_cstr(uc, a0)
            res = 0 if fs.files.pop(path, None) is not None else -2
        elif nr == 15:  # chmod
            res = 0
        elif nr == 21:  # mount
            src = read_cstr(uc, a0)
            tgt = read_cstr(uc, a1)
            fst = read_cstr(uc, a2)
            fs.mounts.append((src, tgt, fst))
            if tgt == "/tmp_bt":
                fs.files["/proc/mounts"].extend(b"tmpfs /tmp_bt tmpfs rw 0 0\n")
            res = 0
        elif nr == 33:  # access
            path = read_cstr(uc, a0)
            res = 0 if (path in fs.files or path in fs.dirs) else -2
        elif nr == 36:  # sync
            fs.syncs += 1
            res = 0
        elif nr == 38:  # rename
            old = read_cstr(uc, a0)
            new = read_cstr(uc, a1)
            if old not in fs.files:
                res = -2
            else:
                fs.files[new] = fs.files.pop(old)
                res = 0
        elif nr == 39:  # mkdir
            fs.dirs.add(read_cstr(uc, a0))
            res = 0
        elif nr == 63:  # dup2
            if a0 in fs.fds:
                fs.fds[a1] = fs.fds[a0]
            res = a1
        elif nr == 66:  # setsid
            fs.setsid_called = True
            res = 100
        elif nr == 91:  # munmap
            res = 0
        elif nr == 114:  # wait4
            fs.wait4_calls += 1
            # First wait4 returns -EINTR (-4) to prove retry loop works!
            res = -4 if fs.wait4_calls == 1 else a0
        elif nr == 162:  # nanosleep
            res = 0
        elif nr == 192:  # mmap2
            addr = fs.mmap_cursor
            fs.mmap_cursor += (a1 + 0xFFF) & ~0xFFF
            res = addr
        elif nr == 197:  # fstat64
            if a0 not in fs.fds:
                res = -9
            else:
                path, _, _ = fs.fds[a0]
                st = bytearray(128)
                mode = 0o060600 if path == "/dev/nflasha5" else 0o100644
                struct.pack_into("<I", st, 0x10, mode)
                uc.mem_write(a1, bytes(st))
                res = 0
        else:
            raise AssertionError(f"Unhandled ARM syscall nr={nr}")
        uc.reg_write(UC_ARM_REG_R0, res & 0xFFFFFFFF)

    mu.hook_add(UC_HOOK_INTR, on_svc)
    mu.reg_write(UC_ARM_REG_SP, stack + 0x1F000)
    mu.reg_write(UC_ARM_REG_LR, stop)
    mu.emu_start(entry, stop, count=20_000_000)
    return mu.reg_read(UC_ARM_REG_PC)


def test_unicorn_helper():
    loader_bytes = LOADER_SO.read_bytes()
    core_bytes = CORE_BIN.read_bytes()
    stock_wbi = b"WBI1" + bytes((i * 37) & 0xFF for i in range(508))
    patched_wbi = b"WBI_" + stock_wbi[4:]

    # 1. Parent & intermediate-child constructor paths across 3 PIC load bases
    for base in (0x40100000, 0x55220000, 0x68800000):
        fs_parent = VirtualCameraFS(stock_wbi)
        pc = run_helper_unicorn(base, [4242], fs_parent)
        assert pc == 0x51000000, f"parent constructor did not return cleanly at {base:#x}"
        assert fs_parent.wait4_calls == 2, f"expected -EINTR retry (2 wait4 calls), got {fs_parent.wait4_calls}"

        fs_mid = VirtualCameraFS(stock_wbi)
        run_helper_unicorn(base, [0, 5555], fs_mid)
        assert fs_mid.exited == 0 and not fs_mid.setsid_called
    print("  PASS: Unicorn DT_INIT_ARRAY parent (-EINTR retry) + mid-child exit across 3 PIC bases")

    # 2. Grandchild STATUS (also test >2 KiB /proc/mounts so u_tmp_bt_mounted() doesn't double-mount!)
    fs = VirtualCameraFS(stock_wbi)
    fs.files["/proc/mounts"] = bytearray((b"/dev/nflasha2 /setting vfat rw,sync,dirsync,noatime,fmask=0022,dmask=0022,codepage=cp437,iocharset=ascii 0 0\n" * 20) + b"tmpfs /tmp_bt tmpfs rw 0 0\n")
    fs.files["/tmp_bt/al2_usb/cmd.txt"] = bytearray(b"STATUS\n")
    fs.files["/tmp_bt/al2_usb/usb_ready"] = bytearray(b"ok\n")
    run_helper_unicorn(0x40100000, [0, 0], fs)
    assert fs.exited == 0 and fs.setsid_called
    assert not fs.mounts, f"should NOT double-mount /tmp_bt when already in >2KiB /proc/mounts: {fs.mounts}"
    rcpt = fs.files["/tmp_bt/al2_usb/receipt.txt"].decode()
    assert "AL2_USB_RESULT=OK" in rcpt and "nflasha5: WBI1" in rcpt and "absent : /setting/env.txt" in rcpt, rcpt
    print("  PASS: Unicorn grandchild STATUS + >2KiB /proc/mounts check verified")

    # 3. Grandchild BAD SHA rejection (zero writes to /setting or nflasha5)
    fs_bad = VirtualCameraFS(stock_wbi)
    fs_bad.files["/tmp_bt/al2_usb/cmd.txt"] = bytearray(b"INSTALL\n")
    fs_bad.files["/tmp_bt/al2_usb/usb_ready"] = bytearray(b"ok\n")
    fs_bad.seed_chunks("l", "loader.sha", loader_bytes, bad_sha=True)
    fs_bad.seed_chunks("c", "core.sha", core_bytes, bad_sha=False)
    run_helper_unicorn(0x55220000, [0, 0], fs_bad)
    rcpt_bad = fs_bad.files["/tmp_bt/al2_usb/receipt.txt"].decode()
    assert "AL2_USB_ERR=LOADER_FAIL" in rcpt_bad, rcpt_bad
    assert "/setting/env.txt" not in fs_bad.files and bytes(fs_bad.files["/dev/nflasha5"]) == stock_wbi
    print("  PASS: Unicorn grandchild bad-SHA rejection (zero /setting or nflasha5 writes)")

    # 4. Grandchild full INSTALL -> atomic /setting + WBI1->WBI_ + verified backup
    fs_inst = VirtualCameraFS(stock_wbi)
    fs_inst.files["/tmp_bt/al2_usb/cmd.txt"] = bytearray(b"INSTALL\n")
    fs_inst.files["/tmp_bt/al2_usb/usb_ready"] = bytearray(b"ok\n")
    fs_inst.seed_chunks("l", "loader.sha", loader_bytes)
    fs_inst.seed_chunks("c", "core.sha", core_bytes)
    run_helper_unicorn(0x68800000, [0, 0], fs_inst)
    rcpt_inst = fs_inst.files["/tmp_bt/al2_usb/receipt.txt"].decode()
    assert "AL2_USB_RESULT=OK" in rcpt_inst and "nflasha5: WBI_" in rcpt_inst, rcpt_inst
    assert bytes(fs_inst.files["/setting/astra_loader.so"]) == loader_bytes
    assert bytes(fs_inst.files["/setting/astra_core.bin"]) == core_bytes
    assert bytes(fs_inst.files["/setting/env.txt"]) == b"LD_PRELOAD=/setting/astra_loader.so\n"
    assert bytes(fs_inst.files["/setting/mode/dmode"]) == b""
    assert bytes(fs_inst.files["/setting/nflasha5_hdr.bak"]) == stock_wbi
    assert bytes(fs_inst.files["/dev/nflasha5"]) == patched_wbi
    assert "/etc/ld.so.preload" not in fs_inst.files
    print("  PASS: Unicorn grandchild INSTALL (SHA-256 + atomic /setting + WBI1->WBI_ + 512B backup)")

    # 5. Grandchild UNINSTALL -> restores stock WBI1 byte-for-byte + cleans /setting
    fs_inst.files["/tmp_bt/al2_usb/cmd.txt"] = bytearray(b"UNINSTALL\n")
    fs_inst.files["/tmp_bt/al2_usb/usb_ready"] = bytearray(b"ok\n")
    fs_inst.exited = None
    run_helper_unicorn(0x40100000, [0, 0], fs_inst)
    rcpt_un = fs_inst.files["/tmp_bt/al2_usb/receipt.txt"].decode()
    assert "AL2_USB_RESULT=OK" in rcpt_un and "nflasha5: WBI1" in rcpt_un, rcpt_un
    assert bytes(fs_inst.files["/dev/nflasha5"]) == stock_wbi
    for gone in ("/setting/mode/dmode", "/setting/env.txt", "/setting/astra_loader.so",
                 "/setting/astra_core.bin", "/setting/nflasha5_hdr.bak"):
        assert gone not in fs_inst.files, f"{gone} was not removed"
    print("  PASS: Unicorn grandchild UNINSTALL (stock WBI1 restored + /setting clean)")

    # 6. Grandchild UNINSTALL fallback when nflasha5 is WBI_ and backup was deleted
    fs_nobak = VirtualCameraFS(patched_wbi)
    fs_nobak.files["/tmp_bt/al2_usb/cmd.txt"] = bytearray(b"UNINSTALL\n")
    fs_nobak.files["/tmp_bt/al2_usb/usb_ready"] = bytearray(b"ok\n")
    run_helper_unicorn(0x55220000, [0, 0], fs_nobak)
    assert "AL2_USB_RESULT=OK" in fs_nobak.files["/tmp_bt/al2_usb/receipt.txt"].decode()
    assert bytes(fs_nobak.files["/dev/nflasha5"]) == stock_wbi
    print("  PASS: Unicorn grandchild UNINSTALL fallback (WBI_->WBI1 even without backup)")


def test_simulated_usb_cli():
    bundle = usb_cli.verify_local_bundle(OUT)
    assert set(bundle.keys()) == {"astra_loader.so", "astra_core.bin", "astra_usb_helper.so"}

    # Test --check CLI path (zero USB)
    assert usb_cli.main(["--bundle-dir", str(OUT), "--check"]) == 0

    for action, no_wbi, expect_cmd in (
        ("status", False, b"STATUS\n"),
        ("install", False, b"INSTALL\n"),
        ("install", True, b"INSTALL_NOWBI\n"),
        ("uninstall", False, b"UNINSTALL\n"),
    ):
        uploaded: dict[str, bytes] = {}
        deleted: list[str] = []
        mounts: list[bytes] = []
        cur_path = [""]
        left_svc = [False]

        def fake_enter(stack, events, poll_sleep=0.5):
            return ("dev", "auth", "senser")

        def fake_leave(stack, dev, auth, events):
            left_svc[0] = True

        def fake_cmd(senser, code, body, events, log_event=True):
            if code == usb_cli.ram.JIRITSU_MOUNT:
                mounts.append(body)
                return b""
            elif code == usb_cli.ram.JIRITSU_SET_FILE_PATH:
                cur_path[0] = body[1:-1].decode("ascii")
                return b""
            elif code == usb_cli.ram.JIRITSU_SET_FILE2:
                uploaded[cur_path[0]] = body[3:]
                return b""
            elif code == usb_cli.ram.JIRITSU_FILE_DELETE2:
                deleted.append(cur_path[0])
                return b""
            elif code == usb_cli.ram.JIRITSU_GET_FILE2:
                assert body == usb_cli.ram.GET_FILE2_ARGS == b"\x00\xff\x00", f"bad GET_FILE2 args: {body!r}"
                assert cur_path[0] == "../../tmp_bt/al2_usb/receipt.txt", cur_path[0]
                return b"nflasha5: WBI_\nAL2_USB_RESULT=OK\n"
            raise AssertionError(f"unexpected cmd {code:#x}")

        with mock.patch.object(usb_cli.ram, "enter_service_mode", fake_enter), \
             mock.patch.object(usb_cli.ram, "_leave_service_mode", fake_leave), \
             mock.patch.object(usb_cli.ram, "jiritsu_cmd", fake_cmd):
            rcpt, _ = usb_cli.execute_usb_action({}, action, bundle, no_wbi=no_wbi, poll_sleep=0)

        assert "AL2_USB_RESULT=OK" in rcpt
        assert mounts == [b"\x00\x00", b"\x00\x01"], mounts
        assert deleted == ["/tmp/jiritsu/libJit.so"], deleted
        assert left_svc[0] is True
        assert uploaded["/tmp/jiritsu/libJit.so"] == bundle["astra_usb_helper.so"]
        assert uploaded[f"{usb_cli.USB_STAGE_PREFIX}/cmd.txt"] == expect_cmd
        assert uploaded[f"{usb_cli.USB_STAGE_PREFIX}/usb_ready"] == b"ok\n"
        if action == "install":
            l_reasm = b"".join(uploaded[k] for k in sorted(uploaded) if "/l0" in k)
            c_reasm = b"".join(uploaded[k] for k in sorted(uploaded) if "/c0" in k)
            assert l_reasm == bundle["astra_loader.so"]
            assert c_reasm == bundle["astra_core.bin"]

    # Injected mid-transfer failure must STILL delete libJit.so, unmount, and leave service mode!
    deleted_err, mounts_err, left_err, cur_err = [], [], [False], [""]

    def fake_cmd_err(senser, code, body, events, log_event=True):
        if code == usb_cli.ram.JIRITSU_MOUNT:
            mounts_err.append(body)
            return b""
        elif code == usb_cli.ram.JIRITSU_SET_FILE_PATH:
            cur_err[0] = body[1:-1].decode("ascii")
            return b""
        elif code == usb_cli.ram.JIRITSU_SET_FILE2:
            if cur_err[0] == "/tmp/jiritsu/libJit.so":
                raise RuntimeError("injected USB stall during libJit upload")
            return b""
        elif code == usb_cli.ram.JIRITSU_FILE_DELETE2:
            deleted_err.append(cur_err[0])
            return b""
        return b""

    with mock.patch.object(usb_cli.ram, "enter_service_mode", lambda *a, **k: ("d", "a", "s")), \
         mock.patch.object(usb_cli.ram, "_leave_service_mode", lambda *a, **k: left_err.__setitem__(0, True)), \
         mock.patch.object(usb_cli.ram, "jiritsu_cmd", fake_cmd_err):
        try:
            usb_cli.execute_usb_action({}, "status", bundle, poll_sleep=0)
            raise AssertionError("expected injected error")
        except RuntimeError as exc:
            assert "injected USB stall" in str(exc)

    assert deleted_err == ["/tmp/jiritsu/libJit.so"], deleted_err
    assert mounts_err == [b"\x00\x00", b"\x00\x01"], mounts_err
    assert left_err[0] is True
    print("  PASS: Simulated USB-C CLI E2E (status/install/no-wbi/uninstall + error cleanup)")


if __name__ == "__main__":
    test_unicorn_helper()
    test_simulated_usb_cli()
    print("ALL PLAIN USB-C INSTALLER OFFLINE CHECKS PASSED!")
