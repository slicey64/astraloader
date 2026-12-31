#!/usr/bin/env python3
"""Bounded FW 4.04 evidence checks for AstraUI. No device access."""
import hashlib
from pathlib import Path
import re
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ui_test_common'))
from build import FW, FW_SHA
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
from elftools.elf.elffile import ELFFile

VIEW_SHA = 'f561a1e5fa0d10d55727dd4a10ced97c9613b698a40b489ff9317634485e5129'
TESTCMD_SHA = '2f90a95259cc5320efe064fb2bd4e0bdd6ddfd185a023d57f7a37373c9db47d2'
CORE_SHA = '3795031f320e1ac1e6e52dcfb5fe68f42925108f3a6582763557be8708ed6e43'


def checked(path, sha):
    data = path.read_bytes()
    actual = hashlib.sha256(data).hexdigest()
    if actual != sha:
        raise ValueError(f'{path.name}: SHA256 mismatch {actual}')
    print(f'PASS {path.name} SHA256 {actual}')
    return data


def main():
    font = (Path(__file__).resolve().parent / 'astra_font.h').read_text()
    for size in ('xs', 'md', 'lg'):
        body = re.search(r'astra_' + size + r'_adv\[\] = \{(.*?)\};', font, re.S)
        if not body:
            raise ValueError(f'missing {size} font advances')
        advances = [int(x) for x in re.findall(r'\d+', body[1])]
        digits = advances[ord('0')-33:ord('9')-33+1]
        if len(digits) != 10 or len(set(digits)) != 1:
            raise ValueError(f'{size} font digits have unequal advances')
        print(f'PASS {size} tabular digit advance {digits[0]} px')
    obj = checked(FW, FW_SHA)
    view = checked(FW.with_name('viewUnified2.so'), VIEW_SHA)
    checked(FW.with_name('libtestcmd.so'), TESTCMD_SHA)
    root = Path(__file__).resolve().parents[3]
    core = checked(root / 'source/companion_v097/reference/core_v2_legacy.bin', CORE_SHA)
    if b'UI01' in core or b'MAPI' in core:
        raise ValueError('loader changed: recheck the UI API ABI before binding')
    # Verify mlv2.req strips the 20-byte MLCR header when mapping core.bin[0x14:] into RAM.
    c_magic, c_ver, c_size, c_fnv, c_entry = struct.unpack_from('<5I', core, 0)
    if (c_magic, c_ver, c_size, c_fnv, c_entry) != (0x52434c4d, 2, 0x29a8, 0xa61677a2, 1):
        raise ValueError('core.bin MLCR v2 header mismatch')
    payload = core[0x14:]
    if len(payload) != c_size:
        raise ValueError(f'core.bin payload size {len(payload):#x} != {c_size:#x}')
    fnv = 0x811c9dc5
    for b in payload:
        fnv = ((fnv ^ b) * 0x01000193) & 0xffffffff
    if fnv != c_fnv:
        raise ValueError(f'core.bin payload FNV {fnv:#x} != {c_fnv:#x}')
    if struct.unpack_from('<4I', payload, 0) != (0xe92d6a02, 0x4b8e4ff0, 0x429ab091, 0xd01d4680):
        raise ValueError('core.bin payload entry prologue mismatch')
    if struct.unpack_from('<2I', payload, 0x1adc) != (0xf890b5f8, 0x4604308d):
        raise ValueError('core.bin payload toggle prologue mismatch')
    # Verify core_init PC-relative ShimState+0x14/+0x18/+0x1c offsets match payload space.
    for pool_off, add_off, expect in ((0x3a4, 0x2c6, 0x2225), (0x3a8, 0x2ce, 0x2681), (0x3ac, 0x2d6, 0x1c0d)):
        delta, = struct.unpack_from('<i', payload, pool_off)
        if add_off + 4 + delta != expect:
            raise ValueError(f'core.bin ShimState fn offset mismatch at {pool_off:#x}: {add_off+4+delta:#x} != {expect:#x}')
    print('PASS core.bin MLCR v2 payload-space offsets (+0x09a0/+0x19d0/+0x1adc/+0x1c0c/+0x2224/+0x2680)')
    fingerprints = {
        0x5e1078: '034b044a7b4480b500af9b58186880bd',
        0x5e1426: '90f83132b0b5054600af9bb1d0f82c32',
        0x60dfb0: '024880b57844006800af80bddc53ce00',
        0x611fb4: '2de9f04786b004af994604460d469046',
        0x6120e8: '90b583b0044600affbf75eff5cb12278',
        0x61211e: '80b500affbf745ff03685b69984780bd',
        0x812344: '2de9f04182b00d4602af044690f80414',
        0x5e1320: '98b500af1ef72ce5044640b100f1740024f276fa48f209fc012384f8243298bd',
        0x614ca8: '044b80b57b4400af1878003818bf0120',
        0x865224: '98b501220d4c00af0d4b7c440d49e358',
        0x8f9052: '80b5034600af0a4649b100212a201160',
        0x8f903c: '80b5024600af4a2000210df442e2bde8',
        0x8f9010: '80b584b000230246029004af05490648',
        0x8f8fe4: '80b584b000230246029004af05490648',
        0x805842: 'b0b582b000af0446394600f12000',
        0x883c7c: 'b0b584b00d4604af1446096a',
    }
    for off, hex_bytes in fingerprints.items():
        expected = bytes.fromhex(hex_bytes)
        if obj[off:off+len(expected)] != expected:
            raise ValueError(f'libObj.so +{off:#x}: fingerprint mismatch')
    for off, hex_bytes in ((0x2eddb2, '80b5162200af0323bde8804071f60dbb'),
                           (0x2eec14, '80b500af69f62cea1b380b288cbf0020'),
                           (0x2ef584, '80b500af6df694ed40280bd003dc1028'),
                           (0x2e603c, '90b587b000af0021381d77f6f4e80f48'),
                           (0x2e608c, '90b587b000af0021381d77f6cce80f48'),
                           (0x2ccf9c, '90b587b000af0021381d90f644e90f48'),
                           (0x456638, 'f0b589b000af00200c46394615461e46'),
                           (0x161950, 'f8b500af104c114b7c44e658336813f0'),
                           (0x2f2a2a, '98b500af1446fff798fe20b103682146'),
                           (0x2f28e8, '80b500affff73aff18b103689b6b9847'),
                           (0x2f28d0, '98b500af1446fff745ff20b103682146'),
                           (0x2f2888, '98b500af1446fff769ff20b103682146'),
                           (0x2f285c, '98b500af1446fff77fff20b103682146'),
                           (0x2f2844, '98b500af1446fff78bff20b103682146'),
                           (0x15d230, '07c68fe288ca8ce27cf0bce5'),
                           (0x15cb30, '07c68fe288ca8ce26cf5bce5'),
                           (0x15dff0, '07c68fe287ca8ce2d8f6bce5'),
                           (0x161814, '80b5012200afbde88040fdf7cdbf'),
                           (0x15867c, '07c68fe28bca8ce2ecf5bce5'),
                           (0x1617cc, 'f8b50e4600af0121054c0546fcf75eeb'),
                           (0x15c7b8, '07c68fe288ca8ce2dcf7bce5')):
        expected = bytes.fromhex(hex_bytes)
        if view[off:off+len(expected)] != expected:
            raise ValueError(f'viewUnified2.so +{off:#x}: fingerprint mismatch')
    literal, = struct.unpack_from('<I', obj, 0x614cbc)
    pend = 0x614ca8 + 0xcde788
    if literal != 0xcde780 or 0x614cb0 + literal != pend:
        raise ValueError('pending byte PC-relative calculation mismatch')
    with FW.open('rb') as f:
        elf = ELFFile(f)
        if not any(seg['p_type'] == 'PT_LOAD' and seg['p_flags'] & 2 and
                   seg['p_vaddr'] <= pend < seg['p_vaddr'] + seg['p_memsz']
                   for seg in elf.iter_segments()):
            raise ValueError('pending byte is outside writable PT_LOAD')
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    # begin_scene forwards a four-byte color to the canvas virtual method;
    # the actual GPU clear operation and video composition require hardware.
    scene = list(md.disasm(obj[0x6120e8:0x612116], 0x6120e8))
    if not any(i.mnemonic == 'blx' for i in scene) or not any(
            i.mnemonic == 'ldrb' and i.op_str == 'r2, [r4, #3]' for i in scene):
        raise ValueError('begin_scene color dispatch changed')
    for off, length in ((0x805842, 0x48), (0x883c7c, 12)):
        ins = list(md.disasm(obj[off:off+length], off))
        if not ins or sum(i.size for i in ins) != length:
            raise ValueError(f'incomplete Thumb window at {off:#x}')
    print(f'PASS GPU/input/widget fingerprints, view queries, writable pend +{pend:#x}')
    print('PASS bounded Thumb hook windows')
    print('PASS playback query and begin_scene color dispatch; GPU clear semantics need hardware')
    new = (root / 'source/companion_v097/components/core.bin').read_bytes()
    magic, version, size, checksum, entry = struct.unpack_from('<5I', new)
    value = 0x811c9dc5
    for byte in new[20:]:
        value = ((value ^ byte) * 0x01000193) & 0xffffffff
    assert (magic, version, size, checksum, entry) == (0x52434c4d, 2, len(new)-20, value, 1)
    print(f'PASS rebuilt MLCR v2 core: {len(new)} B SHA256 {hashlib.sha256(new).hexdigest()}')
    print('PASS native MAPI ABI is exercised by test_native_suite_unicorn.py')


if __name__ == '__main__':
    main()
