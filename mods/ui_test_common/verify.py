#!/usr/bin/env python3
"""Verify a built standalone module without contacting a camera."""
import hashlib
import json
from pathlib import Path
import re
import struct
import sys

from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB, CS_MODE_LITTLE_ENDIAN
from elftools.elf.elffile import ELFFile
from build import BAD, FW, FW_SHA, fnv


def verify(config):
    cfg = json.loads(config.read_text())
    out = config.parent / 'build'
    name = cfg['name']
    fw = FW.read_bytes()
    assert hashlib.sha256(fw).hexdigest() == FW_SHA, 'firmware SHA mismatch'
    for lib, expected in cfg.get('firmware_sha256', {}).items():
        assert Path(lib).name == lib
        assert hashlib.sha256((FW.parent / lib).read_bytes()).hexdigest() == expected, f'{lib} SHA mismatch'
    for i, src in enumerate(cfg['sources']):
        with (out / f'{i}_{Path(src).stem}.o').open('rb') as f:
            for sec in ELFFile(f).iter_sections():
                if sec['sh_type'] in ('SHT_REL', 'SHT_RELA'):
                    assert all(r['r_info_type'] not in BAD for r in sec.iter_relocations()), sec.name
    with (out / f'{name}.elf').open('rb') as f:
        elf = ELFFile(f)
        image = elf.get_section_by_name('.image').data()
        symbols = list(elf.get_section_by_name('.symtab').iter_symbols())
        assert not [s.name for s in symbols if s.name and
                    (s['st_shndx'] == 'SHN_UNDEF' or re.match(r'^(memcpy|memset|__aeabi_)', s.name))]
        maps = sorted((s['st_value'], s.name[:2]) for s in symbols if s.name.startswith(('$t', '$d', '$a')))
        funcs = [s for s in symbols if s['st_info']['type'] == 'STT_FUNC' and s['st_size']]
        md = Cs(CS_ARCH_ARM, CS_MODE_THUMB | CS_MODE_LITTLE_ENDIAN)
        count = 0
        for s in funcs:
            lo = s['st_value'] & ~1
            hi = lo + s['st_size']
            cuts = sorted({lo, hi, *(p for p, _ in maps if lo < p < hi)})
            for a, b in zip(cuts, cuts[1:]):
                mode = next((m for p, m in reversed(maps) if p <= a), '$t')
                if mode == '$d':
                    continue
                assert mode == '$t', (s.name, mode)
                ins = list(md.disasm(image[a:b], a))
                assert sum(i.size for i in ins) == b-a, (s.name, hex(a), hex(b))
                for i in ins:
                    assert not i.mnemonic.startswith('v'), (hex(i.address), i.mnemonic)
                    assert not (i.mnemonic.startswith(('mrc', 'mcr', 'cdp', 'ldc', 'stc'))
                                and re.search(r'\bp1[01]\b', i.op_str)), hex(i.address)
                count += len(ins)
    raw = (out / f'{name}.mod').read_bytes()
    assert len(raw) % 4 == 0, 'module size must be 4-byte aligned'
    magic, ver, flags, _, size, checksum, _, _, _, nh = struct.unpack_from('<III32s6I', raw)
    assert (magic, ver, nh) == (0x444f4d53, 2, len(cfg.get('hooks', [])))
    start = 68 + 40*nh
    assert raw[start:start+size] == image and size == len(image) and fnv(image) == checksum
    for i in range(nh):
        target, n, fix, orig, patch = struct.unpack_from('<IBB2x16s16s', raw, 68+40*i)
        h = cfg['hooks'][i]
        off = target - 0x062c0000
        assert target == int(h['target'], 0) and orig[:n] == fw[off:off+n]
        layout = h.get('patch_layout', 'standard')
        if layout == 'standard':
            assert (n, fix) == (12, 8) and patch[:8] == bytes.fromhex('dff804f000bf00bf')
        elif layout == 'thumb_halfword':
            assert target & 3 == 2 and (n, fix) == (14, 10)
            assert patch[:10] == bytes.fromhex('dff808f000bf00bf00bf')
            assert ((target + 4) & ~3) + 8 == target + fix
            assert (target + fix) & 3 == 0
            decoded = list(md.disasm(orig[:n], target))
            assert sum(ins.size for ins in decoded) == n, 'hook cuts a Thumb instruction'
        else:
            raise AssertionError(f'unknown hook layout {layout}')
    tail = raw[start+size:]
    if flags & 4:
        magic, nlib, nrel = struct.unpack_from('<IHH', tail)
        assert magic == 0x31434c52 and len(tail) == 12+32*nlib+4*nrel
        assert fnv(tail[:-4]) == struct.unpack_from('<I', tail, len(tail)-4)[0]
        for i in range(nrel):
            entry = struct.unpack_from('<I', tail, 8+32*nlib+4*i)[0]
            assert entry >> 24 < nlib and (entry & 0xffffff) % 4 == 0 and (entry & 0xffffff) < size
    else:
        assert not tail
    print(f'PASS {name}: firmware SHA, object relocations, linked helpers, SMOD/RLC1; '
          f'Capstone {len(funcs)} functions/{count} Thumb instructions, zero VFP/NEON')


if __name__ == '__main__':
    verify(Path(sys.argv[1]).resolve())
