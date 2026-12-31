#!/usr/bin/env python3
"""Offline check of the pinned loader's hook contract and test module records."""
import argparse
import hashlib
from pathlib import Path
import struct

from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parents[3]
CORE_SHA = '3795031f320e1ac1e6e52dcfb5fe68f42925108f3a6582763557be8708ed6e43'
BASE, END, TARGET = 0x062c0000, 0x075ef000, 0x06b43c7c
ORIG = bytes.fromhex('b0b584b00d4604af1446096a')
PATCH = bytes.fromhex('dff804f000bf00bf')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def inspect_mod(path, first_target=TARGET):
    raw = path.read_bytes()
    magic, version, flags = struct.unpack_from('<III', raw)
    size, = struct.unpack_from('<I', raw, 44)
    nh, = struct.unpack_from('<I', raw, 64)
    require((magic, version) == (0x444f4d53, 2) and flags & 4 and nh > 0,
            f'{path.name}: expected relocatable SMOD v2 with hooks')
    target, length, fix, orig, patch = struct.unpack_from('<IBB2x16s16s', raw, 68)
    require((target, length, fix) == (first_target, 12, 8) and orig[:12] == ORIG
            and patch[:8] == PATCH, f'{path.name}: unexpected hook record')
    trailer = 68 + nh * 40 + size
    tag, nlib, nrel = struct.unpack_from('<4sHH', raw, trailer)
    require(tag == b'RLC1' and nlib >= 1 and nrel >= 1, f'{path.name}: missing RLC1')
    lo, hi, name = struct.unpack_from('<II24s', raw, trailer + 8)
    require((lo, hi, name.split(b'\0')[0]) == (BASE, END, b'libObj.so'),
            f'{path.name}: unexpected libObj range')
    handler, = struct.unpack_from('<I', patch, fix)
    require(handler & 1 and handler < size, f'{path.name}: invalid handler offset')
    for base in (BASE, 0x0606d000):
        require(target + (base - BASE) == base + 0x883c7c, 'bad rebase')
    print(f'PASS {path.name}: nh={nh}, target={target:#010x}, size={length}, fix={fix}, RLC1')
    return raw[68:76], orig[:12], patch[:8]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--reference', type=Path, help='Optional known working ModsUI.mod')
    args = ap.parse_args()
    pack = ROOT / 'mods-testing'
    core = (pack / 'components/core.bin').read_bytes()
    require(hashlib.sha256(core).hexdigest() == CORE_SHA, 'unrecognized core.bin')
    thumb = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    ins = {i.address: (i.mnemonic, i.op_str) for i in thumb.disasm(core[0x1472:0x1488], 0x1472)}
    require(ins.get(0x1482) == ('add', 'r2, lr') and
            ins.get(0x1484) == ('str.w', 'r2, [ip, #0xb4]'), 'unexpected core rebase code')
    require(core[0x110c:0x1110] == b'RLC1', 'unexpected RLC1 parser literal')
    with (pack / 'libJit.so').open('rb') as f:
        elf = ELFFile(f)
        require(elf['e_machine'] == 'EM_ARM', 'unexpected libJit architecture')
        sec = elf.get_section_by_name('.text')
        arm = list(Cs(CS_ARCH_ARM, CS_MODE_ARM).disasm(sec.data()[:36], sec['sh_addr']))
        require(any(i.mnemonic == 'svc' for i in arm), 'unexpected libJit entry code')
    print('PASS pinned core RLC1 parser and target-bias add/store; libJit ARM entry verified')
    paths = [pack / 'components' / name for name in ('KeyLogTest.mod', 'UiGateTest.mod')]
    if args.reference:
        paths.append(args.reference)
    records = [inspect_mod(p) for p in paths]
    require(all(r == records[0] for r in records), 'hook records differ')
    print('PASS matching hook target, original bytes and jump template')


if __name__ == '__main__':
    main()
