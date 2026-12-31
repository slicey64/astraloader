#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The simulated camera of the mods on lab_kit.h (kit_sim.py) with an exposure: shutter speed dial, exposure compensation, AE
lock, photos, and a scene in front of the lens whose brightness histogram follows all of it the way the live view does.

Played by this file: Sony's camera model (what it answers, how late), the camera core behind the commands, the light meter,
the picture. Sony's own code of the setters runs for real up to the request it hands to the model. Commands, timing and the
order of things follow what the virtual camera showed; how a real camera's picture reacts to light is an assumption here
(glide, tone curve and noise can be set to be nasty).

    kit_tests.Kit = Expo        makes kit_tests.camera() build this one"""
import heapq
import math
import random

from kit_sim import *  # noqa: F401,F403
from kit_sim import Kit, _of
import camera_sim
import kit_tests

UI_THREAD = WORLD + 0x1F000
REMOTE = 0x15020012
HOLDER, HISTO, VMGR, FOUND, LAYERS = (WORLD + 0x39000 + 0x800 * i for i in range(5))
AUTO, MODE_P, MODE_A, MODE_S, MODE_M = range(5)                        # as Sony's UI counts them
SPEEDS = {3: """30 25 20 15 13 10 8 6 5 4 3.2 2.5 2 1.6 1.3 1 .8 .6 .5 .4 1/3 1/4 1/5 1/6 1/8 1/10 1/13 1/15 1/20 1/25 1/30 1/40
                1/50 1/60 1/80 1/100 1/125 1/160 1/200 1/250 1/320 1/400 1/500 1/640 1/800 1/1000 1/1250 1/1600 1/2000 1/2500
                1/3200 1/4000 1/5000 1/6400 1/8000""".split(),
          2: """30 20 15 10 8 6 4 3 2 1.5 1 .7 .5 1/3 1/4 1/6 1/8 1/10 1/15 1/20 1/30 1/45 1/60 1/90 1/125 1/180 1/250 1/350
                1/500 1/750 1/1000 1/1500 1/2000 1/3000 1/4000 1/6000 1/8000""".split()}      # one click each, by clicks per EV
ONE_SECOND = {n: SPEEDS[n].index("1") for n in SPEEDS}
# settings: the picture profile, the gamma of each (photo and movie have the same), and their twins in Memory Recall
SET_PP, SET_GAMMA = 0x0107031C, [*range(0x01070299, 0x010702A2), 0x010719F0]
SET_PP_MR, SET_GAMMA_MR = 0x01070EE2, [*range(0x01070E96, 0x01070E9C), 0x0107117B, 0x0107117C, 0x0107117D, 0x01071A7C]
SLOG2, SLOG3, HLG1, HLG2, HLG3, HLG, CINE2 = 11, 12, 13, 14, 15, 16, 7
CLIP = {SLOG2: 114, SLOG3: 102, HLG1: 93, HLG2: 102, HLG3: 107, HLG: 107, CINE2: 107}       # first level of a blown movie picture

# (share of the picture, stops above (+) or below (-) the point where white is lost at the camera's own exposure, spread)
DAY = [(.55, -3.2, .5), (.35, -1.8, .4), (.10, -.8, .2)]               # nothing blown, nearly a stop of room
SKY = [(.60, -3.5, .6), (.25, -1.5, .4), (.15, 1.2, .2)]               # a bright sky, 1.2 to 1.6 stops too much


def srgb(lin):
    return 0 if lin <= 0 else 12.92 * lin if lin <= .0031308 else 1.055 * lin ** (1 / 2.4) - .055


def rec709(lin):
    return 0 if lin <= 0 else 4.5 * lin if lin < .018 else 1.099 * lin ** .45 - .099


def slog3(x):                                                          # reflectance -> 0..1023
    return 420 + math.log10((x + .01) / .19) * 261.5 if x >= .01125 else x * (171.2102946929 - 95) / .01125 + 95


def slog2(x):
    return 64 + 876 * (.432699 * math.log10(155 * x / .9 / 219 + .037584) + .616596 + .03) if x >= 0 else 64 + 876 * (x * 3.53881278538813 / .9 + .030001222851889303)


def hlg(e):                                                            # 0..1 of the scene's peak -> signal
    return math.sqrt(3 * e) if e <= 1 / 12 else .17883277 * math.log(12 * e - .28466892) + .55991073


def peak(code, f, hi):                                                 # the x where f(x) reaches code
    lo = 0
    for _ in range(60):
        mid = (lo + hi) / 2
        lo, hi = (mid, hi) if f(mid) < code else (lo, mid)
    return hi


class Expo(Kit):
    """mode: MODE_*, tv: one of SPEEDS, iso: 0 = AUTO, bias in steps, per_ev: 3 or 2 steps per stop, ael: 0 locked, 1 off.
    effect: Live View Display "Setting Effect": 0 ON, 1 OFF. wheel: where the compensation dial on the camera stands, in steps.
    click: which way +1 turns the shutter speed (-1 = longer). lag: ms until the model shows a change, glide: ms the picture
    takes to follow (it is 63 % there). shoulder: how flat the picture gets near white (1 = like the table, .5 = twice as much
    room as the table says). sees: the live view follows the compensation only so far (stops)."""
    def __init__(self, mods, mode=MODE_A, tv="1/60", iso=0, bias=0, per_ev=3, ael=1, effect=0, wheel=0, click=-1, lag=60, glide=120,
                 scene=DAY, shoulder=1.0, noise=.01, sees=3, busy=0, lose=(), sony_shows=False, pp=0, gamma=0, mr=False, write=250, **k):
        self.mode, self.iso, self.per_ev, self.ael, self.effect, self.wheel, self.click = mode, iso, per_ev, ael, effect, wheel, click
        self.tv, self.bias = -1 if tv == "BULB" else SPEEDS[per_ev].index(tv), wheel or bias
        self.lag, self.glide, self.scene, self.shoulder, self.noise, self.sees = lag, glide, scene, shoulder, noise, sees
        self.busy, self.lose, self.clicks, self.write = busy, set(lose), 0, write
        self.queue, self.nth, self.rng = [], 0, random.Random(7)
        self.objs, self.pars, self.sent, self.relays, self.calls = {}, {}, [], [], []
        self.histo, self.sony_shows, self.his_sent, self.sets = False, sony_shows, [], 0
        self.exposing, self.awake, self.of_list, self.no_model = False, 0, {}, set()
        super().__init__(mods, **k)
        self.home = self.tv                                           # the speed at which the scene is as bright as `scene` says
        self.w32(OBJ + 0x13289F4, VMGR)
        self.w32(VMGR, 0)
        self.w32(VMGR + 0x18, LAYERS)
        self.w32(HOLDER + 0x1C, HISTO)
        self.w32(HISTO, OBJ + 0x12486F8)
        self.w8(HISTO + 0x490, int(sony_shows))
        self.w8(VIEW + 0xA87505, int(mr))
        self.backup.update({SET_PP: 0 if mr else pp, SET_PP_MR: pp if mr else 0, **{n: 0 for n in SET_GAMMA + SET_GAMMA_MR}})
        if pp:
            self.backup[(SET_GAMMA_MR if mr else SET_GAMMA)[pp - 1]] = gamma
        self.gamma = gamma if pp else 0
        self.ui, self.seen = self.shown(), self.light()
        self.numbers()
        self.later(200, self.tick)

    # ---------------- time ----------------
    def later(self, ms, f, *a):
        self.nth += 1
        heapq.heappush(self.queue, (self.now + max(0, ms), self.nth, f, a))

    def _others(self, ms):
        end = self.now + ms
        while self.queue and self.queue[0][0] <= end:
            if self.queue[0][0] > self.now:
                super()._others(self.queue[0][0] - self.now)
            _, _, f, a = heapq.heappop(self.queue)
            f(*a)
        super()._others(end - self.now)

    # ---------------- the exposure ----------------
    @property
    def by_time(self): return self.mode == MODE_M and self.iso         # only the shutter speed makes a difference

    def stops(self):
        """How much brighter than at the start, for a photo taken now."""
        if self.by_time:
            return (self.home - self.tv) / self.per_ev
        return 0 if self.ael == 0 else self.bias / self.per_ev

    def light(self):
        """The same in the live picture."""
        if self.effect and not self.movie:
            return 0
        s = self.stops()
        return s if self.by_time else max(-self.sees, min(self.sees, s))

    def speed(self):
        t = SPEEDS[self.per_ev][self.tv] if self.tv >= 0 else None
        return (0xFFFF, 1) if not t else (1, int(t[2:])) if "/" in t else (round(float(t) * 10), 10) if "." in t else (int(t), 1)

    def seconds(self): return self.speed()[0] / self.speed()[1]

    def shown(self):
        n, d = self.speed()
        return {(0x0F, 0x12C): self.mode, (0x35, 0x1B8): n, (0x35, 0x1B9): d, (0x33, 0x1AE): self.bias, (0x33, 0x1AB): 1,
                (0x33, 0x1B1): {2: 3, 3: 2}[self.per_ev], (0x48, 0x1F4): self.iso, (0x42, 0x1E2): self.ael, (0x67, 0x2DE): self.effect}

    def ui_soon(self): self.later(self.lag, lambda: setattr(self, "ui", self.shown()))

    def change(self, what, v):
        assert not self.exposing, "exposure changed during an exposure"
        setattr(self, what, v)
        self.ui_soon()

    def turn(self, n):
        """The shutter speed dial, by hand or by command. It stops at both ends; BULB comes after 30 s."""
        if self.mode in (MODE_S, MODE_M):
            v = self.tv - n * self.click * -1 if self.click < 0 else self.tv + n
            self.change("tv", max(-1 if self.mode == MODE_M else 0, min(len(SPEEDS[self.per_ev]) - 1, v)))

    # ---------------- Sony's model: UI thread only ----------------
    def ui_only(self): assert self.u.reg_read(TP) == UI_THREAD, "Sony's UI model used from the wrong thread"

    def f_model(self):
        self.ui_only()
        assert self.text(self.arg(0), 8) == "@M00B" and self.arg(3) == 0
        self.of_list[self.arg(2)] = self.arg(1)
        return 1

    def f_find(self):
        self.ui_only()
        v = self.ui.get((self.of_list[self.arg(0)], self.arg(1)))
        if v is None or (self.of_list[self.arg(0)], self.arg(1)) in self.no_model:
            return 0
        self.u.mem_write(FOUND, struct.pack("<5I", 0, 0, 0, 0, v & 0xFFFFFFFF))
        return FOUND

    def request(self):
        """Sony's setters end here: (model, command, {number: value})."""
        self.ui_only()
        camera_sim._request(self)
        at, _, v = self.requests[-1]
        assert at == "@M00B", at
        if 0x1AC in v:
            sw, step, n = v[0x1A9], v[0x1AF], v[0x1AC]
            assert sw == 1 and step == {2: 3, 3: 2}[self.per_ev] and abs(n) <= 5 * self.per_ev, v
            self.calls.append(("bias", n))
            if self.wheel == 0 and not (self.mode == MODE_M and self.iso):
                top = 2 * self.per_ev if self.movie else 5 * self.per_ev
                self.later(20, self.change, "bias", max(-top, min(top, n)))
        else:
            (n,) = v.values()
            assert n in (0, 1), v
            self.calls.append(("ael", n))
            self.later(20, self.change, "ael", n)

    # ---------------- messages to the camera's objects ----------------
    def f_handle(self): assert self.arg(0) in (5, 8), self.arg(0); return 0xCA3E00 + self.arg(0)

    def f_msg(self):
        assert self.arg(0) not in self.objs
        self.objs[self.arg(0)] = dict(cat=self.arg(1), id=self.arg(2), par={}, relay=None)
        return self.arg(0)

    def f_msg0(self):
        assert self.arg(0) not in self.objs
        self.objs[self.arg(0)] = {}
        return self.arg(0)

    def f_unmsg(self): del self.objs[self.arg(0)]; return 0

    def par(self, t):
        assert self.arg(0) not in self.pars
        self.pars[self.arg(0)] = (t, self.arg(1))
        return self.arg(0)

    def f_unpar(self): del self.pars[self.arg(0)]; return 0
    def f_add(self): self.objs[self.arg(0)]["par"][self.arg(1)] = self.pars[self.arg(2)]; return 0

    def f_relay(self):
        assert self.arg(1) == 1 and self.pars[self.arg(2)][0] == "u"
        self.objs[self.arg(0)]["relay"] = self.pars[self.arg(2)][1]
        return 0

    def f_get(self):
        v = self.objs[self.arg(0)].get(self.arg(1))
        self.w32(FOUND + 0x40, v or 0)
        return 0 if v is None else FOUND + 0x40

    def f_uint(self): return self.r32(self.arg(0))

    def send(self, sync):
        obj, m = self.arg(0) - 0xCA3E00, self.objs[self.arg(1)]
        reply = self.objs[self.arg(2)] if sync else None
        assert self.u.reg_read(TP) != UI_THREAD, "a command that waits for its answer on the UI thread"
        assert m["cat"] == {5: 0x3200, 8: 0x3100}[obj] and (m["relay"] is not None) == (obj == 8), m
        self.sent.append((self.now, obj, m["id"], {k: v[1] for k, v in m["par"].items()}, sync))
        if obj == 8:
            assert not self.relays or m["relay"] == self.relays[-1] + 1
            self.relays.append(m["relay"])
        if (obj, m["id"]) == (5, 0x201C):
            assert sync and m["par"][0x1050][0] == "b" and m["par"][0x1051] == ("u", 200)
            self.histo = bool(m["par"][0x1050][1])
            self.his_sent.append(self.histo)
            reply[0x1001] = 0
            return 0
        if (obj, m["id"]) == (8, 0x6504):
            (key, (t, v)), = m["par"].items()
            v = (v & 0xFF) - ((v & 0x80) << 1)
            assert sync and key == 0x9574 and t == "c" and v
            if self.now < self.busy or self.exposing:
                return 0xA000
            self.clicks += 1
            if self.clicks not in self.lose:
                self.later(10, self.turn, v)
            return 0
        raise AssertionError(f"unknown command {m}")

    def f_awake(self): self.awake += 1; return 0

    # ---------------- photos ----------------
    def f_enqueue(self):
        camera_sim._enqueue(self)
        if self.events[-1] == REMOTE:
            self.later(6, self.remote)
        return self.arg(0)

    def path(self): return struct.unpack("<I", self.phys(T_PATH))[0]

    def remote(self):
        """The still view takes one picture for the infrared remote, all by itself."""
        if self.path() == 2 and not self.no_photo and not self.exposing:
            self.later(45, self.expose)

    def expose(self):
        self.exposing, self.taking = True, 1
        self.poke(T_PATH, struct.pack("<I", 4))
        self.photos.append(dict(t=self.now, tv=self.speed(), bias=self.bias, stops=self.stops()))
        self.later(max(20, 1000 * self.seconds()), self.over_now)

    def over_now(self):
        self.exposing = False
        self.later(self.write, self.back)

    def back(self):
        self.taking = 0
        self.poke(T_PATH, struct.pack("<I", 2))

    # ---------------- light, picture, numbers ----------------
    def level(self, ev):
        """The histogram's level (0..127) of something ev stops above the point where white is lost."""
        flat = 2.0                                                    # from two stops below white on the curve gets flatter
        ev = min(0, ev)
        ev = ev * self.shoulder if ev > -flat else -flat * self.shoulder + (ev + flat)
        lin, g = 2 ** ev, self.gamma
        if g == SLOG3:
            top = 884 if self.movie else 884
            x = peak(top, slog3, 100) * lin
            return int(slog3(x) / 4 - 16) // 2 if self.movie else int(slog3(x) / 8)
        if not self.movie:
            return int(255 * srgb(lin)) // 2
        if g in CLIP:
            code = 2 * CLIP[g] + 17                                   # 8 bit video code where it ends
            f = {SLOG2: slog2}.get(g) or (lambda x: 64 + 876 * hlg(x)) if g in (SLOG2, HLG1, HLG2, HLG3, HLG) else lambda x: 64 + 876 * rec709(x)
            return int(f(peak(4 * code, f, 40) * lin) / 4 - 16) // 2
        x = peak(255, lambda x: 16 + 219 * rec709(x), 4) * lin
        return int(16 + 219 * rec709(x) - 16) // 2

    def bins(self, seen=None, noise=0):
        out, seen = [0] * 128, self.seen if seen is None else seen
        for share, ev, spread in self.scene:
            w = [math.exp(-(k / 4) ** 2 / 2) for k in range(-10, 11)]
            for k, one in zip(range(-10, 11), w):
                n = 50000 * share * one / sum(w)
                out[max(0, min(127, self.level(ev + spread * k / 4 + seen)))] += n * (1 + self.rng.uniform(-noise, noise))
        return [min(65535, round(v)) for v in out]

    def tick(self):
        self.later(200, self.tick)
        self.seen += (self.light() - self.seen) * (1 - math.exp(-200 / max(1, self.glide)))
        if (self.histo or self.sony_shows) and self.path() in (2, 8, 9):
            self.numbers()

    def numbers(self):
        self.sets += 1
        self.u.mem_write(HISTO + 0x90, struct.pack("<128H", *self.bins(noise=self.noise)))

    def blown(self, stops):
        """Share of the picture that is lost at an exposure so many stops brighter than at the start."""
        b, hi = self.bins(seen=stops), (127 if not self.movie else 118) if self.gamma not in CLIP else 110 if not self.movie and self.gamma == SLOG3 else CLIP[self.gamma]
        return sum(b[hi:]) / sum(b)

    def f_id(self): assert self.text(self.arg(0), 8) == "@M05B"; return 0x5B
    def f_holder(self): self.ui_only(); assert (self.arg(0), self.arg(1)) == (LAYERS, 0x5B); return HOLDER

    def f_backup_mr(self):
        assert self.arg(0) == 0
        n = self.arg(1)
        if n not in self.backup:
            self.odd.append(f"setting {n:#x}")
        self.w8(self.arg(2), self.backup.get(n, 0))
        return 0


MWF = "_ZN3MWF17ParamStd_TemplateI%sLNS_5Param4TypeE%dEE%s"
for t, code in (("i", 7), ("j", 8), ("b", 1), ("a", 3)):
    kind = {"i": "i", "j": "u", "b": "b", "a": "c"}[t]
    camera_sim.IMPORT_DO[MWF % (t, code, "C1E" + t)] = lambda c, kind=kind: c.ret(c.par(kind))
    camera_sim.IMPORT_DO[MWF % (t, code, "D1Ev")] = _of("f_unpar")
camera_sim.IMPORT_DO.update({
    "_ZN3MWF6ObjMsgC1Ejj": _of("f_msg"), "_ZN3MWF6ObjMsgC1Ev": _of("f_msg0"), "_ZN3MWF6ObjMsgD1Ev": _of("f_unmsg"),
    "_ZN3MWF6ObjMsg8AddParamEjRKNS_5ParamE": _of("f_add"), "_ZN3MWF6ObjMsg19SetCommonRelayParamEjRKNS_5ParamE": _of("f_relay"),
    "_ZNK3MWF6ObjMsg8GetParamEj": _of("f_get"), "_ZNK3MWF17ParamStd_TemplateIjLNS_5Param4TypeE8EE8GetValueEv": _of("f_uint"),
    "_ZN3MWF5ObjIf16IssueCommandSyncEPvPNS_6ObjMsgES3_": lambda c: c.ret(c.send(True)),
    "_ZN3MWF5ObjIf17IssueCommandAsyncEPvPNS_6ObjMsgE": lambda c: c.ret(c.send(False)),
    "Backup_read": lambda c: camera_sim._bkup_read(c), "Backup_read_setting_attr": _of("f_backup_mr")})
camera_sim.STUB_AT.update({
    VIEW + 0x15DFF0: _of("f_model"), VIEW + 0x161814: _of("f_find"), VIEW + 0x15AA58: lambda c: (c.request(), c.ret(0)),
    OBJ + 0x3AC55E: _of("f_handle"), OBJ + 0x114444: _of("f_awake"), OBJ + 0x8626D2: lambda c: c.f_enqueue(),
    OBJ + 0x104BE4: _of("f_id"), OBJ + 0x86AA2E: _of("f_holder")})
kit_tests.Kit = Expo
