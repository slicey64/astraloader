#!/usr/bin/env python3
"""Open Gate, 6K, Pro 422 Advanced and Face Track on ONE simulated camera memory, each with the real loader (core.bin), used by a
random person: presses in MODS, dial, Playback, recording. After every step the bytes in the memory are compared with what
the four MODS lines say:
  a line says OFF -> nothing of that mod is in; ON -> it is in; ERR with words what to do -> it is in, ERR without -> it is not;
  while it says ON none of its bytes changes;
  never 6K with Open Gate or Pro 422, never Face Track with Open Gate; at the end everything can be switched off and every byte is stock.
  clash_test.py FIRST_SEED RUNS
Environment: OG_UPSTREAM_BIONZ, AVCAM, FW_LIB as in the mods' own tests; OG_SRC (folder), SIXK, P4 + P4SYMS, F1 to test other builds."""
import collections, gc, importlib.util, os, pathlib, random, sys
S = pathlib.Path(__file__).resolve().parents[1]; args = sys.argv[1:] or ["0", "40"]
def load(n, p):
    s = importlib.util.spec_from_file_location(n, p); m = importlib.util.module_from_spec(s); sys.modules[n] = m; sys.argv = [n]; s.loader.exec_module(m); return m
OGS = pathlib.Path(os.environ.setdefault("OG_SRC", str(S / "opengate_7m3"))); sys.path.insert(0, str(OGS)); sys.path.insert(0, str(S / "mod_common"))
six = load("t6", S / "sixk_2430/test_sixk_2430_unicorn.py"); p4 = load("t4", S / "pro_422_advanced/test_pro_422_advanced_unicorn.py")
f1 = load("t1", S / "face_120p/test_face_120p_unicorn.py"); og = load("tog", OGS / "test_opengate_7m3_unicorn.py")
if os.environ.get("P4"): p4.MOD = pathlib.Path(os.environ["P4"])
if os.environ.get("P4SYMS"): import json; p4.SYMS = json.loads(open(os.environ["P4SYMS"]).read())
if os.environ.get("F1"): f1.MOD = pathlib.Path(os.environ["F1"])
CODE6 = six.load_mod(pathlib.Path(os.environ.get("SIXK", S / "sixk_2430/build/Sixk2430.mod")))
PA0, AV = og.up.PA0, 0x035C6000
RAW = pathlib.Path(os.environ["AVCAM"]).read_bytes()
STOCK = bytearray(og.up.stock_image())
for i, (a, b) in enumerate(zip(RAW, p4.STOCK_IMG)):
    if a != b: STOCK[AV - PA0 + i] = b
for va, b in six.KIT_YC_STOCK.items(): o = va - 0x60000000 - PA0; STOCK[o:o + len(b)] = b
STOCK = bytes(STOCK); LEN_AV = len(p4.STOCK_IMG); del RAW
def get(m, va, n): o = va - 0x60000000 - PA0; return bytes(m[o:o + n])
SITES = [(0x03B2F67E, "40eb0300"), (0x03B2F690, "0020"), (0x03934EEC, "0022"), (0x03934F0A, "42eb0c02"), (0x03934F38, "0023")]
UN = [u for u in og.up._UNITS if u["modes"] >> 15 & 1 and u["sys"] in (0, 1)]
def isin(m):
    """what is in the memory, read from the bytes alone"""
    s = set()
    if get(m, 0x63957624, 4) != bytes.fromhex("014b7b44"): s.add("6K")
    if any(int.from_bytes(m[u["pa"] - PA0:u["pa"] - PA0 + u["width"]], "little") == u["target"] != u["stock"] for u in UN): s.add("OG")
    if any(m[a - PA0:a - PA0 + len(h) // 2] != bytes.fromhex(h) for a, h in SITES): s.add("F1")
    k6 = {va for va, _s, _t in six.EXPECTED_BLOCKS} if "6K" in s else set()
    if any(get(m, va, ln) != p4.POOL[off:off + ln] for va, off, ln, nv, n in p4.BLKS if va not in k6): s.add("P4")
    return s
def places(m, k):
    """the bytes in every place that the mod writes"""
    if k == "6K": return {va: get(m, va, len(x)) for va, _s, x in six.EXPECTED_BLOCKS}
    if k == "P4": return {va: get(m, va, ln) for va, off, ln, nv, n in p4.BLKS}
    if k == "OG": return {u["pa"]: bytes(m[u["pa"] - PA0:u["pa"] - PA0 + u["width"]]) for u in UN}
    return {a: bytes(m[a - PA0:a - PA0 + len(h) // 2]) for a, h in SITES}
class View:
    """another harness's image: the shared memory from PA base on"""
    def __init__(self, w, base, size): self.w, self.b, self.n = w, base - PA0, size
    def __len__(self): return self.n
    def __getitem__(self, i):
        if isinstance(i, slice): a, b, _ = i.indices(self.n); return bytes(self.w.m[self.b + a:self.b + b])
        return self.w.m[self.b + i]
    def __setitem__(self, i, v): a, b, _ = i.indices(self.n); assert len(v) == b - a; self.w.m[self.b + a:self.b + b] = v
class World:
    def __init__(self, seed, av, core1, libs, stock_libs):
        r = self.r = random.Random(seed); self.m = bytearray(STOCK); self.av, self.libs, self.sl = av, libs, stock_libs
        self.vm = vm = og.Cam(self.m); co = vm.loader()
        for h in vm.m["hooks"]: vm.mu.mem_map(h["target"] & ~0xFFF, 0x1000); vm.mu.mem_write(h["target"], h["orig"]); co.hook(h["target"], h["orig"], h["tmpl"])
        code, on, off = CODE6; self.mu6, self.l6, self.w6 = six.make_vm(code, View(self, AV, LEN_AV))
        self.mu6.core = six.CoreSim(self.mu6, six.RET_SENTINEL, six.STACK_TOP - 0x100, "6K 24p/30p", six.MOD_BASE, len(code), 0, on, off, 0)
        self.c4 = p4.Cam([r.randrange(4), r.randrange(4), r.randrange(3), r.randrange(3), r.randrange(4), r.randrange(3)]); self.c4.img = View(self, AV, LEN_AV); self.c4.loader()
        self.core = {"OG": co, "6K": self.mu6.core, "P4": self.c4.core, "F1": core1}; self.hist = []; self.mine = {}; self.seen = collections.Counter()
    def press(self, k):
        if k == "F1": self.av[:] = self.m[AV - PA0:AV - PA0 + len(self.av)]
        self.vm.log = b""; s = self.core[k].press()
        if k == "F1": self.m[AV - PA0:AV - PA0 + len(self.av)] = self.av
        return s
    def pages(self): return {k: (c.state(), c.name()) for k, c in self.core.items()}
    def check(self, ev):
        p, i = self.pages(), isin(self.m); self.hist.append(f"{ev}: pages {dict((k, v[0] if v[0] != 'ERR' else v) for k, v in p.items())} in camera {sorted(i)}"); why = []
        for k, (st, nm) in p.items():
            self.seen[f"{k} {st}"] += 1
            if st == "OFF" and k in i: why.append(f"{k} page OFF but in the camera")
            if st == "ON" and k not in i and not (k == "P4" and self.zero()): why.append(f"{k} page ON but not in the camera")
            if st != "ON": self.mine.pop(k, None)
            elif k not in self.mine: self.mine[k] = places(self.m, k)
            elif places(self.m, k) != self.mine[k]: why.append(f"{k} page ON, but some of it was taken out")
            if st == "ERR" and (": " in nm) != (k in i): why.append(f"{k} page ERR {nm!r}, in the camera: {k in i}")
        for a, b in (("6K", "OG"), ("6K", "P4"), ("F1", "OG")):
            if a in i and b in i: why.append(f"{a} and {b} both in")
        if not i and bytes(self.m) != STOCK: why.append("bytes differ: " + og.up.first_diff(bytes(self.m), STOCK))
        if p["F1"][0] == "OFF" and self.libs() != self.sl: why.append("Face Track OFF but the libraries differ")
        for w in why: raise AssertionError(w)
    def zero(self): return not any(self.c4.uc.mem_read(self.c4.bss, 6))
def run(seed, core1, libs, av, stock):
    w = World(seed, av, core1, libs, stock[:2]); r = w.r; vm = w.vm
    try:
        for _ in range(r.randint(8, 40)):
            ev = r.choices(["OG", "6K", "P4", "F1", "stills", "pb", "tick", "rec"], [5, 5, 5, 4, 5, 4, 3, 1])[0]
            if ev in w.core: ev += " pressed -> " + w.press(ev)
            elif ev == "stills": vm.stills = not vm.stills; ev = f"photo planes {vm.stills}"
            elif ev == "pb": vm.pb ^= 1; vm.tick(); ev = f"Playback {vm.pb}"
            elif ev == "tick": vm.tick()
            else: vm.rec ^= 1; w.c4.rec = vm.rec; ev = f"recording {vm.rec}"
            w.check(ev)
        vm.rec = w.c4.rec = 0; vm.stills = True; vm.pb = 1; vm.tick()
        for _ in range(40):
            todo = [k for k, (st, _n) in w.pages().items() if st != "OFF"]
            if not todo: break
            k = r.choice(todo); w.check("end, " + k + " pressed -> " + w.press(k))
        if todo or bytes(w.m) != STOCK: raise AssertionError(f"not all OFF and stock at the end: {todo}")
    except AssertionError as e: return f"seed {seed}: {e}\n   " + "\n   ".join(w.hist[-7:]), w.seen
    return None, w.seen
def main():
    tot, bad, kinds = collections.Counter(), [], collections.Counter()
    for s in range(int(args[0]), int(args[0]) + int(args[1])):
        t = f1.TestFace120p(); e, seen = t._run_case(script=lambda core, st, libs, av, log, stock: run(s, core, libs, av, stock)); tot += seen; gc.collect()
        if e: bad.append(e); kinds[e.split(": ", 1)[1].split("\n")[0].split(" PA ")[0]] += 1
    for e in bad[:int(os.environ.get("SHOW", 2))]: print(e[:2200])
    print(f"seeds {args[0]}+{args[1]}: {len(bad)} bad {dict(kinds)};", dict(tot))
    sys.exit(bool(bad))
main()
