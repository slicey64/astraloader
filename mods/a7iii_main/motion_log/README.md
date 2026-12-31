# Motion Log

Records how the camera moves while you film, so that Gyroflow or DaVinci Resolve (with the Gyroflow plugin) can steady the clip afterwards.

**It has not run on a real camera yet.** Reading, saving and the Mac tool are tested with made-up movement in a virtual A7 III. Two things only your camera can show: how often the numbers come, and their exact scale.

## What it saves

Five numbers for every picture, the same five that Sony's 5-axis stabiliser works with: turning left/right (yaw), up/down (pitch) and tilting (roll) from the gyroscope, and how far the stabilised sensor was moved sideways and up/down. The focal length is saved too.

After each recording a file `MOTION/C0012.MLG` is on the memory card, for the clip `C0012.MP4`. Movies in AVCHD get a name with the time instead (`T143005.MLG`).

## Use

1. MENU, **MODS**, **Motion Log**, centre button, **Mod Status: ON**. Press MENU until the picture is back.
2. Film. A small line at the top shows `MOTION 60/S` (values per second).
3. Stop. The line changes to `MOTION C0012: 1794`. Wait for it before you switch the camera off, about 2 seconds.
4. On the Mac, with the card in the reader: `./motion-gyroflow.sh /Volumes/Untitled`. It writes `C0012.gcsv` next to the log.
5. Gyroflow: open the clip, drop the `.gcsv` on it, pick your lens profile, let it guess the orientation, Auto sync, export.

Switch SteadyShot off for clips you want to steady with Gyroflow. With SteadyShot on, the sensor has already taken part of the movement out.

## Settings (on the same page as Mod Status)

| Setting | Options | |
|---|---|---|
| Show on screen | Off, **On** | the small line at the top |
| Test data | Off, **On** | looks as often as the camera has time during the first 4 seconds and keeps everything the stabiliser sends (up to 0.8 MB per clip). Needed for the first test, later you can switch it off |

## First test (2 minutes)

1. SteadyShot off, movie mode, 4K 24p or 30p, Motion Log ON.
2. Record: hold still for 3 seconds, turn the camera 90 degrees to the right within about 3 seconds, hold still for 3 seconds, stop.
3. Record the same again with SteadyShot on.
4. On the Mac: `./motion-gyroflow.sh /Volumes/Untitled/MOTION/C0012.MLG --turn 90` (the first clip). This measures the scale once and remembers it.
5. Send me both `.MLG` files, or what the tool prints.

## Limits

- One value per picture steadies the shake from picture to picture. It cannot take out the wobble inside one picture (rolling shutter); that needs several hundred values per second. The camera's Linux wakes a program 100 times per second at most, so more than that would need another way. The test data shows how many values the stabiliser really sends.
- 76 minutes at 24 or 30 minutes at 60 pictures per second fit into the memory, then it stops adding.
- If you start the next clip within 2 seconds, its first moment can be missing.
- `NO NUMBERS CAME`: the stabiliser was off or did not answer. `NOT SAVED`: no card, a full card or a locked card.

## How it works

The camera core keeps the last 16 pictures for its tracking autofocus (0x6460efb2, newest number 0x6460efaa, written by 0x63877dc0). The mod only reads this list, 100 times per second while a movie runs, in its own thread. Nothing in the camera's memory is changed and no function is patched. The file is written with Sony's own file functions 1.5 s after the recording ended. File layout: `struct head`, `pic`, `raw`, `dump` in `motion_log.c`.

Build: `BIONZ_ROOT=... MLV2_ROOT=... python3 build_motion_log.py`.

GPL-3.0-only: it is built with helper files of Abet Llacer (`cinema_common`, from github.com/abetllacer/a7iii-mods-private).
