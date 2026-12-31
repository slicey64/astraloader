# Wobble Fix (Sony A7 III, firmware 4.04)

After some starts of the camera the stabiliser rocks the sensor by itself, about 22 times a second. That blurs photos around 1/30 s. This mod shows the rocking as a number on the live picture, and it can give the sensor's motors calmer settings. It lives in memory only, starts OFF, and is gone when the battery is taken out.

**It has never run on a camera. The calmer settings have only been tried in a simulation. Why the wobble starts is not proven.**

| Setting | Choices | What it does |
|---|---|---|
| Motors | **Sony**, Calm | Sony: the mod only watches. Calm: the calmer settings |
| Show wobble | Off, **On** | the number on the live picture |

## Before you choose Calm: what it changes and what can go wrong
- It changes six numbers of the motor control. The motors keep pulling only a third as hard while the sensor is not yet in its place, and they follow the hand's movement more directly. Force, damping, travel and Sony's motor protection stay Sony's.
- In the simulation the rocking stops within a quarter of a second, and the motors do not work harder than now. Photos at 1/60 to 1/30 s get a little steadier even without the rocking. At 1/8 s and longer they may get a little worse.
- **On the real camera it could buzz or hum, get warm, tremble, or fail to hold the sensor in its place. If anything like that happens: Mod Status OFF, battery out, do not use it again.**
- The mod goes back to Sony's settings by itself when the sensor buzzes for about two seconds or Sony's motor protection reacts. It says so on the screen.
- Calm acts with every lens up to 450 mm. Above that Sony uses other settings, which stay as they are, even though the line says CALM.

## The test, with and without (about 20 minutes)
You need a lens between about 30 and 75 mm, SteadyShot on, a photo mode with 1/30 s, and a card. MENU, Setup, Power Save Start Time: **30 Min**, so that the camera does not fall asleep in the middle. Leave Motion Log, Steady Wide and the other new mods OFF.

1. Battery out for 10 seconds, back in. Load the pack.
2. MENU, tab 7 (**MODS**), last page, last line: **Wobble Fix**. Motors: **Sony**. Show wobble: **On**. Mod Status: **ON**. It must say ON, not ERR. Go back to the picture.
3. Mode dial on movie; no need to record. There the stabiliser works all the time. In photo mode it seems to rest until the shutter is half-pressed, so tilting alone shows nothing there. Hold the camera for 30 seconds and tilt it slowly a little up and down. Watch the **first number**.
   - **It goes over 5 again and again: that is the wobble.** Write down MOST and go on with step 4.
   - **It stays under 3: no wobble after this start.** Power switch OFF, wait 5 seconds, ON (battery stays in, the mod stays on), and do step 3 again. If ten starts show nothing, stop here and tell me: then there is nothing to compare today.
   - Between 3 and 5: not clear. Treat it as no wobble.
   - Do not go by MOST alone here. It keeps its highest value when the camera is switched off and on, and a knock can push it up. It only starts from zero again when you change Motors.
4. Mode dial back to photo, camera stays on. Take ten photos at 1/30 s of something with fine detail. Do not switch the camera off after that.
5. MENU, MODS, Wobble Fix, Motors: **Calm**. Back to the picture. Keep your finger off the shutter: it says ONE MOMENT, then the line ends with CALM. **Listen and feel. A buzz, hum, tremble or knock: go to step 8 at once, then take the battery out.**
6. Mode dial on movie, the same 30 seconds, then write down MOST (it has started from zero). Mode dial on photo, the same ten photos.
7. Motors: **Sony**, mode dial on movie, 30 seconds, write down MOST once more.
8. Mod Status **OFF**, wait until it says OFF.
9. Before the battery comes out: plug the cable in, wait 10 seconds and get the log with the command below. Tell me the three MOST numbers and which photos belong to which.

```bash
~/a7iii-mods/load-mod.sh logs
```

**It works if the three numbers are high, low, high** (over 5, under 3, over 5). High, low, low proves nothing: then the wobble may have stopped by itself.

## What the number means
How far a corner of a 24 MP photo swings to and fro, in pixels, over the last second. In six clips of your camera: 0.3 to 2.8 when calm; 7 to 10 in the middle and up to 20 in the two clips with the wobble. Turning the camera quickly does not count.

## Words on the screen
| Line | Meaning |
|---|---|
| WOBBLE 1.2 PX   MOST 1.6   SONY | now, the most since Motors was last changed (not since the last start), whose settings |
| MEASURING | the first two seconds |
| ONE MOMENT | the settings are being changed, half a second |
| WAITING FOR THE STABILISER | the camera is not talking to the stabiliser right now; the change comes when it does |
| NO NUMBERS IN THIS MODE | the stabiliser sends nothing here |
| CALM REFUSED | the camera's settings are not the ones this mod knows; nothing was changed |
| BUZZ - BACK TO SONY MOTORS, MOTOR PROTECTION - BACK TO SONY MOTORS, WENT BACK | the mod went back by itself. Do not choose Calm again |
| SONY MOTORS AGAIN - NOW SWITCH THE MOD OFF | see the next table |

| Name in the list, with ERR | Meaning |
|---|---|
| Wobble Fix | it did not start and changed nothing |
| Wobble Fix: no start | it could not reach the stabiliser's settings and changed nothing |
| Wobble Fix: leave the menu | Calm was still active and the stabiliser cannot be told from here. Go back to the live picture, wait for SONY MOTORS AGAIN, then switch the mod off once more |

If it stays stuck: battery out for 10 seconds. That always brings Sony's settings back.

---

## For whoever works on it
GPL-3.0-only (`lab_kit.h`). No hooks. All proofs, numbers and scripts: `~/a7iii-lab/notes/wobble_fix.md`.

- **What is written:** settings page 19, bytes 0xdb to 0xe0 (`14 16 0f 0a 08 06` to `06 06 04 0e 0e 0a`: the integral 20 22 15 to 6 6 4 and the forward term 10 8 6 to 14 14 10 of the gain set for stabilising), and for a fifth of a second page 5, byte 0x7f = 0x11, so that Sony's own set 1 runs while the numbers of set 2 change. Sony's own sender takes both to the chip; the mod only sets its place, and shortens its two page lists meanwhile. Everything else stays untouched, and after OFF every byte is Sony's again.
- **It refuses** unless both page lists, both copies of set 1, set 2 and page 5 are exactly those of 4.04, and waits while somebody else (Motion Log's fast record) uses the sender.
- **Log** `/tmp_bt/mods/wobble_fix.log`: `kit_on`, `wf_calm_numbers_in ms`, `wf_sony_numbers_in ms`, every ten seconds a line such as `sony most 19.2 mean 8.9 px, place 24 -8 um, buzz 2.2`; `wf_refused` with 2 page lists, 3 set 1, 4 set 2, 5 page 5, 6 a write that did not read back, 7 Sony's numbers came back twenty times; `wf_protection` with the chip's code.
- **Build:** `source tools/kitenv.sh; RE_PYTHON=$PY; cd dev/src/wobble_fix && $PY -B build_wobble_fix.py`
- **Tests:** `test_wobble_fix_unicorn.py [NAME ...]` runs the finished mod under the real loader next to Sony's real sender (camera side) and the chip's real receiver, with the packets of the six clips (`world.py`).
