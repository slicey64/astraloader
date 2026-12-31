"""gen_stock.py FOLDER_WITH_LIBS : writes motion_stock.h, the FNV-1a of the first 12 bytes of every function in motion_log_trampoline.S."""
import re, sys, pathlib
from elftools.elf.elffile import ELFFile
H = pathlib.Path(__file__).resolve().parent; BASE = {'libObj.so': 0x062c0000, 'viewUnified2.so': 0x1436c000, 'libInfraFsys.so': 0x04c50000}
L = pathlib.Path(sys.argv[1]); out = ['/* FNV-1a of the first 12 bytes of each function in the 4.04 libraries, in the order of ml_api (gen_stock.py). */']
libs = {}
for n, b in BASE.items():
    p = next(q for q in (L / 'lib' / n, L / 'lib2' / n) if q.exists()); e = ELFFile(open(p, 'rb')); libs[n] = (b, p.read_bytes(), [(s['p_vaddr'], s['p_filesz'], s['p_offset']) for s in e.iter_segments() if s['p_type'] == 'PT_LOAD'])
for a, c in re.findall(r'\.word (0x[0-9a-f]{8})\s+/\* (.*?) \*/', (H / 'motion_log_trampoline.S').read_text().split('/* data */')[0]):
    a = int(a, 16) & ~1; n, (b, raw, seg) = max(((n, v) for n, v in libs.items() if v[0] <= a), key=lambda x: x[1][0])
    o = next(a - b - v + f for v, z, f in seg if v <= a - b < v + z); k = raw[o:o + 12]; h = 0x811c9dc5
    for x in k: h = (h ^ x) * 0x01000193 & 0xffffffff
    out.append(f'0x{h:08x}u,   /* {k.hex()} {c.split("(")[0].split(":")[0] if n == "libInfraFsys.so" else c} */')
(H / 'motion_stock.h').write_text('\n'.join(out) + '\n'); print(len(out) - 1, 'functions')
