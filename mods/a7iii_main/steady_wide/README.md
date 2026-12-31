# Steady Wide (Sony A7 III, firmware 4.04)

Lets the stabilised sensor move further than Sony allows: in live view and video, and in photos. RAM only, starts OFF, gone when the battery is taken out.

**Never tried on a camera, and not on the virtual camera either. So far only simulated with Sony's own code (see "What was tested").**

It replaces Steady Range, which widened live view and video only. The two refuse to be ON together.

## Settings
| Setting | Choices |
|---|---|
| Live view and video | Sony, 1.5x, 2x, Max, 80% of photo |
| Photos | Sony, 1.5x, 2x, Max |

Both start at 1.5x and can be changed while the mod is ON.
- **Live view and video depend on Photos.** The camera never gives them more than about 80 % of the photo number. So Max in video needs Photos on 2x or Max.
- **Keep Photos at least as high as Live view and video.** A normal single photo starts where the sensor happens to be, so a sensor far out needs a wide photo limit.
- **Silent photos taken one at a time** follow the live view setting, not the photo one (read in the program, not seen on a camera).

## How far the sensor may go, in um and degrees
| Lens | Photo: Sony | 1.5x | 2x | Max | Video: Sony | 1.5x | 2x | Max |
|---|---|---|---|---|---|---|---|---|
| 16 mm | 170 (0.61) | 260 (0.93) | 340 (1.22) | 750 (2.68) | 83 (0.30) | 125 (0.45) | 167 (0.60) | 502 (1.80) |
| 24 mm | 260 (0.62) | 390 (0.93) | 510 (1.22) | 750 (1.79) | 125 (0.30) | 188 (0.45) | 251 (0.60) | 604 (1.44) |
| 28 mm | 300 (0.61) | 450 (0.92) | 600 (1.23) | 750 (1.53) | 146 (0.30) | 219 (0.45) | 293 (0.60) | 604 (1.24) |
| 35 mm | 380 (0.62) | 570 (0.93) | 750 (1.23) | 750 (1.23) | 183 (0.30) | 274 (0.45) | 366 (0.60) | 604 (0.99) |
| 50 mm | 460 (0.53) | 690 (0.79) | 750 (0.86) | 750 (0.86) | 261 (0.30) | 392 (0.45) | 523 (0.60) | 604 (0.69) |
| 75 mm | 580 (0.44) | 750 (0.57) | 750 (0.57) | 750 (0.57) | 392 (0.30) | 589 (0.45) | 604 (0.46) | 604 (0.46) |
| 85 mm | 620 (0.42) | 750 (0.51) | 750 (0.51) | 750 (0.51) | 444 (0.30) | 604 (0.41) | 604 (0.41) | 604 (0.41) |
| 105 mm | 690 (0.38) | 750 (0.41) | 750 (0.41) | 750 (0.41) | 500 (0.27) | 604 (0.33) | 604 (0.33) | 604 (0.33) |
| 135 mm | 800 (0.34) | 800 | 800 | 800 | 500 (0.21) | 644 (0.27) | 644 (0.27) | 644 (0.27) |
| 200 mm | 1080 (0.31) | 1080 | 1080 | 1080 | 500 (0.14) | 750 (0.21) | 750 (0.21) | 750 (0.21) |
| 400 mm | 790 (0.11) | 790 | 790 | 790 | 500 (0.07) | 636 (0.09) | 636 (0.09) | 636 (0.09) |
| 600 mm | 600 (0.06) | 750 (0.07) | 750 (0.07) | 750 (0.07) | 483 (0.05) | 604 (0.06) | 604 (0.06) | 604 (0.06) |

- The video columns have both settings on the same choice.
- Photos never get less than Sony gives and never more than Sony's own largest number (1080 um, which Sony uses at 200 mm). From 120 to 420 mm Sony already allows 750 um or more in photos, so nothing changes there.
- A lens that tells the camera a larger limit of its own keeps it. Some lenses may set the photo limit alone; then Photos changes nothing. The log shows it.

## What to expect (calculated, not seen)
- **Standing still, 42 mm video:** the shake that stays goes from 37 % (Sony) to about 25 % at 1.5x and 20 % at 2x. Max adds almost nothing (notes/video_pull.md, preliminary).
- **Walking or turning:** little. While the camera turns, Sony switches the steadying off, and a wider limit makes the jumps of the picture larger, most of all at Max.
- **Photos up to about 1/8 s held still:** no visible difference; the sensor hardly ever reaches Sony's limit in that time. The gain is at about 1/2 s and longer, or when the camera still moves.

## Adapted lenses
With an adapted lens ("lens type 5") Sony's photo limit has no cap, so a wider number could reach the chip's end stop. The mod refuses to go ON with one, and if you change to one while it is ON, the live view and video number is Sony's again within 0.1 s, until a normal lens is back. The photo setting has no effect on these lenses.

## If the page says ERR
| Name on the page | Meaning |
|---|---|
| Steady Wide | It did not go ON and changed nothing. The reason is in the log. Usual ones: Steady Range is ON, an adapted lens is on. Press once for OFF, remove the reason, press again. |
| Steady Wide: press again | It was still busy. Press once more. |
| Steady: pull the battery | It could not put Sony's numbers back. Press once more; if it stays, take the battery out for 10 seconds. |

Log: `/tmp_bt/mods/steady_wide.log`. It says ON, OFF or why not, and after each change of focal length the limits that the camera itself worked out, for example `35 mm: live view and video 274 um, photo 570 um`.

## First test
It is in the pack `~/a7iii-mods/experimental/tests_1228` (load it with its `load.sh`). Normal E-mount lens, 35 mm or wider, SteadyShot ON, Steady Range OFF, card in. About 20 minutes.
1. Battery out for 10 seconds, back in, load the pack.
2. MENU, MODS, Steady Wide: Live view and video **1.5x**, Photos **1.5x**, Mod Status **ON**. It must say ON, not ERR. Go back to the picture.
3. Move the camera gently and listen. Zoom through the range and wait 3 seconds at 28, 35, 50 and 75 mm. **A knock, buzz, tremble or wobble: Mod Status OFF at once, battery out, stop here.**
4. Photo of an evenly lit wall at f/2.8, ON and OFF: the corners must not be clearly darker or softer with ON.
5. Motion Log ON, Gyro speed **60** (not fast), Test data **On**. At 35 mm, standing still, film six clips of 20 to 25 seconds: Steady Wide ON, OFF, OFF, ON, ON, OFF. Copy the six new `.MLG` files from the folder `MOTION` on the card to a folder `ibis` on the desktop.
6. 35 mm, 1/2 s, 10 photos of something with fine detail with Steady Wide ON, 10 with it OFF.
7. Mod Status OFF. Camera on the Mac, then `~/a7iii-mods/load-mod.sh logs`. Copy the clips and photos.
8. All calm? The same with both settings on **2x**, another day with **Max**.

It works if the log says 274 and 570 um at 35 mm (Sony: 183 and 380), and if the report of the clips shows a live limit of about 274 um with ON and 183 um with OFF. The report sorts the clips into ON and OFF by itself:

```bash
~/a7iii-lab/tools/ibis_report/ibis-report.sh --split ~/Desktop/ibis --out ~/Desktop/ibis_report
```

## Risks in plain words
- **The wobble in clips C0001 and C0002 was larger the further the sensor stood above its centre.** A wider limit lets it go further out, so the wobble could come more often or stronger. This is the main thing to watch.
- Corners: at 750 um the darkest corner loses about 0.2 stop more, calculated for the Tamron 28-75. Softer corners are possible. Video in 16:9 stays inside the circle a photo needs anyway.
- Photos with the camera held upright: less room to correct a twist of the camera (all of it up to about 510 um, 68 % at 750 um). Held level, nothing is lost up to 750 um.
- Live view on Max: a photo taken right after moving the camera can lose a little sharpness, about 1 pixel at 1/8 s and 35 mm (calculated).
- Whether the motors need more power or get warmer further out is not known.

## How it works
The camera core works the limits out anew 60 times a second. For photos it looks up a table of 9 numbers at 9 focal lengths (0x64702ee4); the mod puts other numbers and other focal lengths there. For live view and video it uses one 32-bit word (0x64614ab8: 500 um and 0.30 degrees). Nothing in the stabiliser chip is changed, and no code. A small thread looks at the settings and at the kind of lens ten times a second and is the only one that writes while the mod is ON. Numbers it does not know are left alone. Details: notes/steady_wide.md.

## Build and tests
```
source ~/a7iii-lab/tools/kitenv.sh; export RE_PYTHON=$PY
$PY dev/src/steady_wide/build_steady_wide.py
$PY dev/src/steady_wide/test_steady_wide_unicorn.py      # with its thread, on the memory of the running virtual camera
$PY dev/src/steady_wide/test_steady_wide_menu.py         # as a file in Sony's real menu code
$PY t/steady_wide/limits_test.py full                    # its bytes in Sony's two real limit routines
$PY t/steady_wide/chip_test.py                           # those limits in the stabiliser chip's own code
```
Set `CORE_BIN=~/a7iii-lab/dev/components/core.bin` for the second loader.

### What was tested (all simulated, all passed; the first two tests under both loaders)
- All 16 pairs of settings; 250 changes while ON (at the latest 0.2 s later); OFF brings back every byte.
- 400 lens changes while ON; adapted lens at ON; ON before the lens is ready; zooming (the mod writes nothing).
- 78 cases in which it must refuse (firmware, lens, Steady Range, every byte it relies on changed): nothing written, ERR, OFF at the next press. After a lens, firmware or Steady Range refusal it works once the reason is gone.
- Writes that do not hold, at ON and at OFF; numbers changed by somebody else; a busy thread; the menu program started anew.
- 144,000 look-ups of the core in the middle of the writes: never more than 1080 um.
- Steady Range and Steady Wide pressed in random order, 60 runs: never both ON, never a foreign number left.
- The file in Sony's menu: names, settings, library addresses moved, damaged file refused.
- 604,758 runs of Sony's limit routine: every 1/16 mm from 12 to 1000 mm, live view and release; lenses that allow 500 or 1000 um themselves at every whole mm.
- The chip: limits arrive unchanged, the right one counts in each phase, the circle and the share for turning.

### What is not proven
Everything on a real camera: that the core takes the table from memory there as it does in the virtual camera, the numbers of real lenses, picture quality, the wobble, warmth. No test with the mod ON has run in the virtual camera.

Licence: GPL-3.0-only.
