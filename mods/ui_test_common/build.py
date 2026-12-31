#!/usr/bin/env python3
"""Build a standalone SMOD v2 image. No installation or camera operations."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
from elftools.elf.elffile import ELFFile

FW = Path(os.environ.get('A7III_LIBOBJ', Path.home() / 'a7iii/fw_unpacked/firmware.tar_unpacked/0700_part_image/dev/nflasha15_unpacked/lib/libObj.so'))
FW_SHA = '1117453a969c9dedeb9bf6b006514fd9c2644a79085590a797189df109d64d23'
LIBS = [('libObj.so', 0x062c0000, 0x075ef000),
        ('viewUnified2.so', 0x1436c000, 0x14dfa000),
        # A7 III reference shim cave, within the last RX page of libtestcmd.
        ('libtestcmd.so', 0x05660000, 0x05663000)]
zig_spec = importlib.util.find_spec('ziglang')
zig_local = str(Path(zig_spec.origin).parent / 'zig') if zig_spec and zig_spec.origin else ''
ZIG = os.environ.get('A7III_ZIG') or zig_local or 'zig'
CC = os.environ.get('A7III_CC', 'clang')
os.environ.setdefault('ZIG_GLOBAL_CACHE_DIR', str(HERE.parents[3] / '.cache' / 'zig-a7iii'))
BAD = {2, 5, 6, 7, 8, 21, 22, 24, 25, 26, 27, 31, 38, 41, 43, 44,
       47, 48, 55, 94, 95, 96, 97, 98, 99, 131}


def run(args):
    print('+', ' '.join(map(str, args)), flush=True)
    subprocess.run(list(map(str, args)), check=True)


def fnv(data):
    h = 0x811c9dc5
    for b in data:
        h = ((h ^ b) * 0x01000193) & 0xffffffff
    return h


def check_obj(path):
    with path.open('rb') as f:
        for sec in ELFFile(f).iter_sections():
            if sec['sh_type'] in ('SHT_REL', 'SHT_RELA'):
                for rel in sec.iter_relocations():
                    if rel['r_info_type'] in BAD:
                        raise ValueError(f'{path}: forbidden relocation {rel["r_info_type"]}')


def main():
    config = Path(sys.argv[1]).resolve()
    cfg = json.loads(config.read_text())
    root = config.parent
    out = root / 'build'
    out.mkdir(exist_ok=True)
    fw = FW.read_bytes()
    if hashlib.sha256(fw).hexdigest() != FW_SHA:
        raise ValueError('pinned libObj.so SHA-256 mismatch')
    for name, expected in cfg.get('firmware_sha256', {}).items():
        if Path(name).name != name or not name.endswith('.so'):
            raise ValueError(f'invalid firmware library name: {name}')
        actual = hashlib.sha256((FW.parent / name).read_bytes()).hexdigest()
        if actual != expected:
            raise ValueError(f'pinned {name} SHA-256 mismatch')
    float_abi = cfg.get('float_abi', 'softfp')
    if float_abi not in ('soft', 'softfp'):
        raise ValueError(f'unsupported float ABI: {float_abi}')
    cc = [CC, '--target=thumbv7-linux-gnueabi', '-mthumb', '-mcpu=cortex-a5',
          f'-mfloat-abi={float_abi}', '-mfpu=none', '-fpie', '-ffreestanding', '-fno-builtin',
          '-fvisibility=hidden', '-fno-stack-protector', '-fno-unwind-tables',
          '-fno-asynchronous-unwind-tables', '-mno-movt', '-Os', '-Wall', '-Wextra', '-Werror']
    objs = []
    for i, src in enumerate(cfg['sources']):
        obj = out / f'{i}_{Path(src).stem}.o'
        run(cc + ['-c', root / src, '-o', obj])
        check_obj(obj)
        objs.append(obj)
    elfpath = out / (cfg['name'] + '.elf')
    run([ZIG, 'ld.lld', '--build-id=none', '--no-undefined', '-e', cfg['on'], '-T', HERE / 'mod.ld', *objs, '-o', elfpath])
    with elfpath.open('rb') as f:
        elf = ELFFile(f)
        image = elf.get_section_by_name('.image').data()
        bss_sec = elf.get_section_by_name('.bss')
        bss = (bss_sec['sh_size'] if bss_sec else 0) + cfg.get('bss', 0)
        symtab = elf.get_section_by_name('.symtab')
        symbols = {s.name: s['st_value'] for s in symtab.iter_symbols() if s.name}
        undefined = [s.name for s in symtab.iter_symbols() if s.name and s['st_shndx'] == 'SHN_UNDEF']
        if undefined:
            raise ValueError(f'undefined symbols: {undefined}')
        if symbols['__smod_bss'] != len(image):
            raise ValueError('image/BSS boundary mismatch')
    hooks = bytearray()
    for h in cfg.get('hooks', []):
        target = int(h['target'], 0)
        off = target - LIBS[0][1]
        layout = h.get('patch_layout', 'standard')
        if layout == 'standard':
            length, fix, prefix = 12, 8, bytes.fromhex('dff804f000bf00bf')
        elif layout == 'thumb_halfword':
            if target & 3 != 2:
                raise ValueError('thumb_halfword target must be 2 mod 4')
            # PC for a Thumb literal load is Align(target + 4, 4).
            # The literal at target + 10 therefore needs an immediate of 8.
            length, fix, prefix = 14, 10, bytes.fromhex('dff808f000bf00bf00bf')
        else:
            raise ValueError(f'unknown hook layout: {layout}')
        orig = fw[off:off+length]
        if len(orig) != length or off < 0:
            raise ValueError('invalid hook target')
        if orig != bytes.fromhex(h['expected']):
            raise ValueError(f'hook fingerprint mismatch at {target:#x}')
        patch = prefix + struct.pack('<I', symbols[h['handler']] | 1)
        hooks += struct.pack('<IBB2x16s16s', target, length, fix, orig, patch)
    rels = []
    used = []
    for spec in cfg.get('reloc_symbols', []):
        start = symbols[spec['symbol']]
        for i in range(spec.get('count', 1)):
            off = start + i * 4
            value = struct.unpack_from('<I', image, off)[0]
            matches = [j for j, (_, lo, hi) in enumerate(LIBS) if lo <= (value & ~1) < hi]
            if len(matches) != 1 or off & 3 or off >= 0x1000000:
                raise ValueError(f'invalid firmware literal {spec["symbol"]}+{4*i}: {value:#x}')
            j = matches[0]
            if j not in used:
                used.append(j)
            rels.append((off, j))
    trailer = bytearray()
    if rels:
        trailer += struct.pack('<IHH', 0x31434c52, len(used), len(rels))
        for j in used:
            name, lo, hi = LIBS[j]
            trailer += struct.pack('<II24s', lo, hi, name.encode())
        for off, j in rels:
            trailer += struct.pack('<I', off | (used.index(j) << 24))
        trailer += struct.pack('<I', fnv(trailer))
    flags = (4 if rels else 0) | cfg.get('flags', 0)
    name = cfg.get('display_name', cfg['name']).encode('ascii')
    if len(name) > 31:
        raise ValueError('display name too long')
    header = struct.pack('<III32s6I', 0x444f4d53, 2, flags, name, len(image), fnv(image), bss,
                         symbols[cfg['on']] | 1, symbols[cfg['off']] | 1, len(hooks)//40)
    mod = header + hooks + image + trailer
    (out / (cfg['name'] + '.mod')).write_bytes(mod)
    meta = {'symbols': symbols, 'bss': bss, 'code_size': len(image), 'flags': flags,
            'sha256': hashlib.sha256(mod).hexdigest(), 'relocs': rels}
    (out / 'symbols.json').write_text(json.dumps(meta, indent=2) + '\n')
    print(f'{cfg["name"]}.mod: {len(mod)} bytes, SHA256 {meta["sha256"]}')


if __name__ == '__main__':
    main()
