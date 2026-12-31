#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""SteadyWide.mod under the real loader with its thread: settings, lens changes, every refusal, lost writes, a refused OFF, a look-up of the core during every
write, and Steady Range and Steady Wide together in one camera in random order. CORE_BIN = the loader (tools/kitenv.sh); part = first argument (all: none)."""
import itertools, random, struct, sys, time
from wide_sim import *
VAL = {0: SV, 1: [2, 14, 57, 75, 75, 90, 108, 98, 75], 2: [2, 18, 75, 75, 75, 90, 108, 98, 75], 3: [75, 75, 75, 75, 75, 90, 108, 98, 75]}
FOC = [16, 128, 560, 896, 1904, 2558, 3200, 4805, 6748]
WORD = {0: 1340 << 16 | 501, 1: 2011 << 16 | 750, 2: 2681 << 16 | 750, 3: 8041 << 16 | 750}
RANGE_K = (2010, 2680, 8040); TYPE = (0x431f, 0xb50); part = sys.argv[1] if len(sys.argv) > 1 else ''


def new(**kw): mem = start_memory(); c = Clock(mem); return Cam('steady_wide', c, **kw), c, mem, {p: bytes(b) for p, b in mem.items()}
def kind(mem, k): struct.pack_into('<I', mem[TYPE[0]], TYPE[1], k)
def wanted(mem, video, photo, wide=True): return u32(mem, 0x4614, 0xab8) == WORD[video if wide else 0] and table(mem) == (VAL[photo], FOC if photo else SP)
def sonys(mem, first): return mem[0x4614] == first[0x4614] and mem[0x4702] == first[0x4702]
def only_ours(cam):
    for _, p, o, n, v, who in cam.w: assert (p, n) == (0x4614, 4) and o == 0xab8 or p == 0x4702 and (n == 1 and 0xee4 <= o < 0xeed or n == 4 and 0xefc <= o <= 0xf10 and o % 4 == 0), (p, o, n)
def title(t): print('%-9s' % part, t, flush=True)


def settings():
    for v, p in itertools.product(range(4), range(4)):
        cam, c, mem, first = new(); cam.option([v, p]); assert cam.press() == 'ON' and wanted(mem, v, p), (v, p, cam.log)
        c.pass_(300); n = len(cam.w); c.pass_(3000); assert len(cam.w) == n and cam.th['alive'] and cam.maps == 5, 'must be quiet'
        assert cam.press() == 'OFF' and sonys(mem, first) and cam.maps == 0 and not cam.th['alive']; only_ours(cam)
        assert all(mem[q] == first[q] for q in (0x35c6, 0x431f, 0x4320))
    title('16 pairs of settings: ON, quiet afterwards, OFF, every byte Sony\'s again, nothing else written')
    r = random.Random(3); cam, c, mem, first = new(); cam.press(); worst = 0
    for _ in range(250):
        o = [r.randrange(4), r.randrange(4)]; cam.option(o); t = c.now
        while not wanted(mem, *o): c.pass_(5); assert c.now - t < 400
        worst = max(worst, c.now - t); c.pass_(r.randrange(0, 250))
    cam.option([9, 200]); c.pass_(400); assert wanted(mem, 0, 0); assert cam.press() == 'OFF' and sonys(mem, first); only_ours(cam)
    title('250 changes of the settings while ON, slowest %d ms; unknown setting = Sony' % worst)


def lens():
    cam, c, mem, first = new(); cam.option([3, 3]); assert cam.press() == 'ON'; worst = 0; r = random.Random(5); wide = True
    for _ in range(400):
        k = r.choice((0, 1, 3, 4, 4, 5, 5, 6)); kind(mem, k); t = c.now
        if k != 3: wide = k == 4
        while not wanted(mem, 3, 3, wide): c.pass_(1); assert c.now - t <= 100, k
        worst = max(worst, c.now - t); c.pass_(r.randrange(0, 300)); assert wanted(mem, 3, 3, wide), k
    kind(mem, 5); c.pass_(100); assert limits(mem, 300 * 16, 5, 1) == (300 * 16 * 1340 >> 12,) * 2            # an adapted 300 mm: exactly Sony's number
    assert cam.press() == 'OFF' and sonys(mem, first); title('400 lens changes while ON: wider only with type 4, at the latest %d ms later' % worst)
    cam, c, mem, first = new(); cam.option([3, 3]); kind(mem, 3); assert cam.press() == 'ON' and wanted(mem, 3, 3, False); kind(mem, 4); c.pass_(100); assert wanted(mem, 3, 3)
    kind(mem, 3); c.pass_(300); assert wanted(mem, 3, 3); kind(mem, 0); c.pass_(100); kind(mem, 3); c.pass_(200); assert wanted(mem, 3, 3, False); kind(mem, 5); c.pass_(200)
    assert wanted(mem, 3, 3, False) and cam.press() == 'OFF' and sonys(mem, first); title('ON before the lens is ready (type 3): waits for type 4')
    cam, c, mem, first = new(); cam.option([1, 1]); cam.press()
    c.pass_(200); n = len(cam.w)
    for f in (28, 35, 50, 75, 50): c.f16 = f * 16; c.pass_(1500)
    for f in range(16 * 28, 16 * 75, 3): c.f16 = f; c.pass_(17)
    assert len(cam.w) == n; c.f16 = 50 * 16; title('zooming while ON: the mod writes nothing, the core works out the limits by itself')
    kind(mem, 5); c.pass_(1500); cam.press(); print(cam.log)


def refusals():
    def poke(p, o, b): return lambda mem: mem[p].__setitem__(slice(o, o + len(b)), b)
    cases = [('other firmware', poke(0x35c6, 4, b'XXXX'), {}), ('adapted lens', poke(*TYPE, b'\5'), {}), ('thread not started', None, dict(thread_err=11)), ('other library', None, dict(lib_ok=False))]
    cases += [('no memory page %x' % p, None, dict(nomem=[p])) for p in PAGES] + [('Steady Range on (%d)' % k, poke(0x4614, 0xaba, struct.pack('<H', k)), {}) for k in RANGE_K]
    cases += [('settings byte +%x' % o, poke(0x4614, 0xa9e + o, bytes([BLOCK[o] ^ (2 if o == 0x1a else 1)])), {}) for o in (0, 1, 2, 3, 0x1a, 0x1b, 0x1c, 0x1d, *range(0x1e, 0x27))]
    cases += [('table byte +%x' % o, lambda mem, o=o: mem[0x4702].__setitem__(0xee4 + o, mem[0x4702][0xee4 + o] ^ 1), {}) for o in range(48)]
    for n, change, kw in cases:
        cam, c, mem, first = new(**kw); cam.option([2, 3])
        if change: change(mem)
        first = {p: bytes(b) for p, b in mem.items()}; assert cam.press() == 'ERR', n; assert sonys(mem, first) and cam.maps == 0, n
        assert n == 'thread not started' or not cam.w, n; c.pass_(500); assert cam.press() == 'OFF' and sonys(mem, first) and cam.core.name() == 'Steady Wide', n
        if n in ('adapted lens', 'other firmware') or n.startswith('Steady'):
            mem.update({p: bytearray(b) for p, b in start_memory().items()}); assert cam.press() == 'ON' and wanted(mem, 2, 3), n; assert cam.press() == 'OFF'
    title('%d refusals: page says ERR, no byte changed; the next press says OFF, and it works once the reason is gone' % len(cases))
    title(cam_log_reasons(cases[:4] + cases[6:7] + cases[10:11] + cases[13:14] + cases[-1:]))


def cam_log_reasons(cases):
    out = []
    for n, change, kw in cases:
        cam, c, mem, _ = new(**kw)
        if change: change(mem)
        cam.press(); out.append(cam.log.strip().split('\n')[0])
    return 'words in the log: ' + ' | '.join(dict.fromkeys(out))


def faults():
    places = [(0x4614, 0xab8, 4), (0x4614, 0xab8, 2), (0x4614, 0xaba, 2)] + [(0x4702, 0xee4 + i, 1) for i in range(9)] + [(0x4702, 0xef0 + 4 * i, 4) for i in range(3, 9)]
    n = 0
    for pl in places:
        for o in ([3, 3], [1, 2]):
            cam, c, mem, first = new(); cam.option(o); cam.stick(*pl); t = cam.press()
            if t == 'ON': assert pl[0] == 0x4702 and pl[2] == 1 and VAL[o[1]][pl[1] - 0xee4] == SV[pl[1] - 0xee4], (pl, o); assert wanted(mem, *o), (pl, o); assert cam.press() == 'OFF'
            else: assert t == 'ERR' and cam.core.name() == 'Steady Wide', (pl, o)
            assert sonys(mem, first), (pl, o); n += 1
            if t == 'ERR': assert cam.press() == 'OFF' and sonys(mem, first) and cam.maps == 0
    title('a place that does not take the write, at ON: %d cases, rolled back to Sony\'s bytes each time' % n)
    for pl in places:
        cam, c, mem, first = new(); cam.option([3, 3]); assert cam.press() == 'ON'; cam.stick(*pl); same = bytes(cam.stuck[pl[:2]]) == first[pl[0]][pl[1]:pl[1] + pl[2]]; t = cam.press()
        if same: assert t == 'OFF' and sonys(mem, first); continue
        assert t == 'ERR' and cam.core.name() == 'Steady: pull the battery', (pl, t); cam.stuck.clear(); t = cam.press(); assert t == 'OFF' and sonys(mem, first) and cam.core.name() == 'Steady Wide', (pl, t, cam.log)
    title('a place that does not take the write back, at OFF: ERR with "Steady: pull the battery"; the next press takes everything out')
    for what, ch in (('word', lambda m: struct.pack_into('<H', m[0x4614], 0xaba, 1500)), ('Steady Range\'s number', lambda m: struct.pack_into('<I', m[0x4614], 0xab8, 2680 << 16 | 500)), ('table', lambda m: m[0x4702].__setitem__(0xee9, 77))):
        for goes_on in (False, True):
            cam, c, mem, first = new(); cam.option([2, 2]); cam.press(); c.pass_(250); keep = {p: bytes(b) for p, b in mem.items()}; ch(mem); n = len(cam.w); held = bytes(mem[0x4614]), bytes(mem[0x4702]); c.pass_(2000)
            assert len(cam.w) == n and (bytes(mem[0x4614]), bytes(mem[0x4702])) == held and cam.log.count('hands off: ') == 1
            if not goes_on: assert cam.press() == 'ERR' and (bytes(mem[0x4614]), bytes(mem[0x4702])) == held, what
            for p in (0x4614, 0x4702): mem[p][:] = keep[p] if not goes_on else first[p]                                    # gone again: our numbers stand there, or Sony's
            if goes_on: c.pass_(200); assert wanted(mem, 2, 2) and cam.log.count('going on\n') == 1, what
            assert cam.press() == 'OFF' and sonys(mem, first), what
    title('another program changes the word or the table while ON: hands off (OFF is refused meanwhile); once that is gone the mod goes on by itself')
    cam, c, mem, first = new(); cam.press()
    for i in range(300): struct.pack_into('<H', mem[0x4614], 0xaba, 1500 if i % 2 else 1340); struct.pack_into('<H', mem[0x4614], 0xab8, 500); c.pass_(100)
    assert cam.log.count('\n') < 65; title('the log stays short when somebody else keeps changing the numbers: %d lines' % cam.log.count('\n'))
    cam, c, mem, first = new(); cam.option([2, 2]); cam.press(); struct.pack_into('<I', mem[0x4614], 0xab8, WORD0); c.pass_(100); assert wanted(mem, 2, 2); assert cam.press() == 'OFF' and sonys(mem, first)
    title('Sony\'s word loaded anew by the core while ON: ours is back within 100 ms')
    cam, c, mem, first = new(); cam.press(); c.pass_(50); cam.frozen = True; t = c.now; assert cam.press() == 'ERR' and cam.core.name() == 'Steady Wide: press again' and c.now - t >= 5000 and wanted(mem, 1, 1)
    cam.frozen = False; assert cam.press() == 'OFF' and sonys(mem, first) and cam.maps == 0; title('thread busy for more than 5 s: ERR "Steady Wide: press again", then OFF')
    cam, c, mem, first = new(); cam.option([3, 3]); cam.press(); c2 = Clock(mem); again = Cam('steady_wide', c2); again.option([1, 1]); assert again.press() == 'ON' and wanted(mem, 1, 1); assert again.press() == 'OFF' and sonys(mem, first)
    title('the menu program was started anew with our numbers still in the camera: ON takes them over, OFF puts Sony\'s back')


def race():
    """The core's look-up may meet any moment of our writing. Its reads: first and last focal length, the search, the pair again, the two values. A look-up takes far less than the 50 ms between
    our steps, so it can meet the writes of one step only (a step = writes with no sleep between them)."""
    r = random.Random(11); most = 0; total = 0; naive = 0
    for a, b in itertools.permutations(range(4), 2):
        cam, c, mem, first = new(); cam.option([1, a]); cam.press(); c.pass_(200); t0 = bytearray(mem[0x4702][0xee4:0xf14]); n = len(cam.w); cam.option([1, b]); c.pass_(400)
        w = [(t, o - 0xee4, sz, v) for t, p, o, sz, v, _ in cam.w[n:] if p == 0x4702]; assert w and table(mem) == (VAL[b], FOC if b else SP)
        states = [bytes(t0)]
        for t, o, sz, v in w: s = bytearray(states[-1]); s[o:o + sz] = v.to_bytes(sz, 'little'); states.append(bytes(s))
        T = [(list(s[:9]), list(struct.unpack_from('<9I', s, 12))) for s in states]
        for v, p in T: assert all(x < y for x, y in zip(p, p[1:])) and max(v) <= 108, (a, b)                                    # rising at every moment, never above 1080 um
        steps, k = [], 0
        for i in range(1, len(w) + 1):
            if i == len(w) or w[i][0] - w[i - 1][0] >= 50: steps.append((k, i)); k = i
        ends = [look(*T[0], f) for f in range(16, 16001, 7)], [look(*T[-1], f) for f in range(16, 16001, 7)]
        for lo, hi in steps + [(0, len(w))] * 2:                       # the last two rounds: what would happen without the sleeps
            for _ in range(4000):
                f = r.choice((r.randint(16, 16000), r.randint(400, 1300))); at = sorted(r.randint(lo, hi) for _ in range(13)); q = iter(at); P = lambda i: T[next(q, at[-1])][1][i]
                x, y = P(0), P(8)
                if f < x: i = j = 0; ratio = 0
                elif f >= y: i = j = 8; ratio = 0
                else:
                    j = 1
                    while j < 8 and f >= P(j): j += 1
                    i = j - 1; p0, p1 = T[at[-3]][1][i], T[at[-3]][1][j]; d = (p1 - p0 << 3) & 0xffffffff; ratio = ((((f - p0) & 0xffffffff) << 11 & 0xffffffff) + (d >> 1) & 0xffffffff) // d if d else 0
                v0, v1 = T[at[-2]][0][i], T[at[-1]][0][j]; res = (v0 + ((ratio * (v1 - v0) & 0xffffffff) >> 8)) & 0xffff
                if (lo, hi) == (0, len(w)) and len(steps) > 1: naive = max(naive, res); continue
                most = max(most, res); total += 1; assert res <= 108, (a, b, f / 16, res)
    title('%d look-ups in the middle of our writes: at most %d um; without the sleeps it could have been %d um' % (total, most * 10, naive * 10))


def both(seeds=range(60)):
    seen = {}; quirk = 0
    for seed in seeds:
        r = random.Random(seed); mem = start_memory(); first = {p: bytes(b) for p, b in mem.items()}; c = Clock(mem); W, R = Cam('steady_wide', c), Cam('steady_range', c); hist = []; wide = True; late = False
        def check(ev):
            w, k = W.page(), R.page(); word = u32(mem, 0x4614, 0xab8); tab = table(mem); hist.append((ev, w, k, hex(word))); seen[w[0], k[0]] = seen.get((w[0], k[0]), 0) + 1
            assert not (w[0] == 'ON' and k[0] == 'ON'), hist[-6:]
            if w[0] == 'ON': assert wanted(mem, W.opts[0], W.opts[1], wide), hist[-6:]
            else: assert tab == (SV, SP) and word == (RANGE_K[R.opts[0]] << 16 | 500 if k[0] == 'ON' or k[0] == 'ERR' and late else WORD0), hist[-6:]
        for _ in range(r.randint(10, 40)):
            ev = r.choices(('wide', 'range', 'wopt', 'ropt', 'lens', 'time'), (5, 5, 3, 2, 3, 2))[0]
            if ev == 'wide': ev += ' ' + W.press()
            elif ev == 'range': ev += ' ' + R.press(); late = False
            elif ev == 'wopt': W.option([r.randrange(4), r.randrange(4)])
            elif ev == 'ropt':
                R.option([r.randrange(3)])
                if R.page()[0] == 'ERR' and u32(mem, 0x4614, 0xab8) != WORD0 and W.page()[0] != 'ON': late = True; quirk += 1      # Steady Range takes a changed setting also while its page says ERR
            elif ev == 'lens':
                k = r.choice((1, 3, 4, 4, 4, 5)); kind(mem, k)
            kn = u32(mem, *TYPE); on_before = W.page()[0] == 'ON'; c.pass_(r.choice((250, 300, 700)))
            wide = struct.unpack('<I', W.u.mem_read(W.bss + 20, 4))[0] == 1                          # S->wide, and it must follow the lens:
            if W.page()[0] == 'ON' and kn != 3: assert wide == (kn == 4), hist[-6:]
            check(ev)
        for _ in range(12):
            for m in (W, R):
                if m.page()[0] != 'OFF' and r.random() < .6: m.press(); c.pass_(200)
        assert W.page()[0] == R.page()[0] == 'OFF' and all(mem[p] == first[p] for p in (0x4614, 0x4702)), hist[-6:]; only_ours(W)
    title('Steady Wide and Steady Range in one camera, %d random runs: never both ON, never a foreign number left, all Sony\'s at the end. Seen (Wide, Range): %s; %d times Steady Range became active from ERR by a changed setting' % (len(seeds), seen, quirk))


if __name__ == '__main__':
    print('loader', SHA[:12])
    for n, f in (('settings', settings), ('lens', lens), ('refusals', refusals), ('faults', faults), ('race', race), ('both', both)):
        if part and n != part: continue
        p0, part = part, n; t = time.time(); f(); print('%-9s %.0f s' % (n, time.time() - t)); part = p0
    print('all passed')
