# Video Eye AF (Sony A7 III, firmware 4.04)

In video, Sony aims the focus at the middle between both eyes, with an area about half as wide as the face. This mod aims at **one eye**, stays on that eye while the person moves, and shows a small box on it, the way newer Sony cameras do. It lives in memory only, starts OFF, and is gone when the battery is taken out.

**Use this pack, not video_eye_1.** The first build kept its message to the focus code in one byte of Sony's focus tuning table. The camera core has a routine that saves such tables when it shuts down, so that byte could have outlived the battery. This build writes nothing into Sony's tables.

**It has never been tried on a face with a real camera.** In the virtual camera, with a made-up face, the focus area moved onto the eye and followed it. Whether the picture gets sharper, and whether the lens starts hunting with the smaller area, only your camera can show.

It uses the A7 III's own face and eye finder. It cannot find eyes that the camera does not find: far away, in profile, behind dark glasses.

| Setting | Choices | What it does |
|---|---|---|
| Eye | **Nearer eye**, Left in picture, Right in picture | which eye; left and right as you see them on the screen |
| Focus area | **Normal**, Small | Normal: a third of the face wide. Small: a quarter, more exact but more likely to hunt |
| Eye box | **On**, Off | the box on the eye |

With the camera held upright, Left and Right work like Nearer eye.

## First test (10 minutes)
1. Load the pack:
   - MENU, Network, Bluetooth Settings, Bluetooth Function: **Off**. MENU, Setup, USB Connection: **Mass Storage**.
   - Switch the camera off, battery out, card out. Power switch ON for 5 seconds, then OFF. Wait 10 seconds, battery back in (at least half full). Switch on and wait for the live picture.
   - Plug the cable in, wait 10 seconds, then in Terminal:

```bash
~/a7iii-mods/experimental/video_eye_1/load.sh
```

   - It asks for your Mac password and then for YES. It has to end with INSTALLED. If not, do what it says there.
   - Unplug the cable, switch the camera off, put the card in, switch it on. Press MENU and close it again; that starts the mods.
2. Mode dial on **Movie**. Lens on AF, Focus Mode **AF-C**, Focus Area **Wide**. In the Face/Eye AF settings: face/eye priority **On**, subject **Human**. Use 4K 24p or 30p, or HD up to 60p, not 120p.
3. Leave the other focus mods (Focus Lab, Face Track 120p), RAW Film and Open Gate 3:2 OFF.
   - **Whenever you use RAW Film from this pack: never in HD 50p or 60p.** There a small delay in Sony's software could freeze the camera. 4K 24p/30p and HD 24p/30p are fine.
4. MENU, tab 7 (**MODS**), page PAGE, line LINE: **Video Eye AF**. Mod Status: **ON**. It must say ON, not ERR. Go back to the picture.
5. Point the camera at a person whose face is about a quarter of the picture wide, with a wide aperture. After a moment it should say `FOCUS IS ON ONE EYE` and show the box.
6. Let the person turn the head slowly to both sides, walk to and fro, and look away and back. Record 20 seconds of it.
7. Record the same 20 seconds with Mod Status **OFF**, and compare the two clips on the Mac: is the eye sharper, and does the focus pump?
8. If it hunts with Normal, stop there. If it is calm, try **Small**.

Afterwards, before the battery comes out, get the log:

```bash
~/a7iii-mods/load-mod.sh logs
```

## What you see
| On the screen | Meaning |
|---|---|
| a white box on an eye | the focus is being sent to that eye right now |
| a green box | the camera says it is in focus (read from Sony's code, not yet seen on a camera) |
| no box | no eye found just now, or the face is narrower than about 1/13 of the picture: Sony's normal way |
| `EYE SEEN BUT NOT USED - SEE README` | Sony's focus code is not running for faces: check AF-C and face/eye priority. If they are right: power switch OFF, 5 seconds, ON |
| `STOPPED - THE CAMERA CORE HAS CHANGED` | something else changed the same place; the mod has let go. Switch it OFF |
| ERR in the list | the camera's memory is not what the mod knows; it changed nothing |

If anything freezes: battery out for 10 seconds. That always brings Sony's camera back.

## Limits
- Over HDMI the box can sit too near the middle from top to bottom. The focus itself is not affected.
- The eye counts as lost after a fifth of a second; then the other one is taken. It changes to a nearer eye only when that one has been nearer for 0.4 seconds.
- In photo modes the mod does nothing.
- After OFF, 148 bytes of our code stay in an empty place of the memory, unused, until the battery comes out. Everything else is as before.

## What has been checked, and how
- **25 offline tests, all passed.** Sony's own focus code, run on the Mac with 4,500 made-up faces: without a chosen eye the result is Sony's to the pixel, with one the area is centred on it. ON, OFF, every setting, refusals, power switch, recording, nonsense data. After every step they check that Sony's focus tuning table is unchanged.
- **Virtual camera, with this whole pack:** it loads; the mod switches ON; with a face fed into the running camera core for 22 seconds, the area went onto the eye and followed it, and so did the box; it switches OFF and Sony's code is back.
- **Not checked in the virtual camera** (left out on request): the other settings, playback, taking a photo with it ON, and five minutes without a restart. The settings and photo mode are covered by the offline tests only.
- **Only the real camera can show:** whether the eye finder gives eyes in video at all, the lens, and whether the real chip takes the new code at once.

---
The pack is `raw_film_2` with every mod unchanged, and Video Eye AF added (38 mods). For whoever works on it: `src/video_eye`, notes `~/a7iii-lab/notes/swarm/eye_af_video.md`.
