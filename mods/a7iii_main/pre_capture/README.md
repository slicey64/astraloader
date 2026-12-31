# Pre-Capture: photos from before you pressed

For the Sony A7 III (ILCE-7M3), firmware 4.04. Lives in the camera's memory only: take the battery out and it is gone.

Hold the shutter button half-way and the camera already shoots, but saves nothing. It only keeps the last photos in its memory. Press all the way and those photos from **before** the press are saved, and shooting goes on. Let go without pressing and nothing is saved at all. Olympus calls this Pro Capture.

**The two display settings are new and have not run on a real camera yet.** The earlier build saved photos on the owner's camera, but the screen went black, even with Silent Shooting on. Now the last picture stays on the screen while a photo is taken (**Screen: Keep picture**) and a thin white border flashes at every photo (**Shot timing: White frame**). Both are preset. If the picture tears, freezes or looks wrong, choose **Screen: Sony** and everything is as before.

## How to use it

1. Mode dial on **P, A, S or M**.
2. Drive mode: **Cont. Shooting**. **Lo** is best for following something: you see live pictures between the photos. **Hi** takes more photos, and the screen shows the photos just taken instead. (Seen in the virtual camera with Silent Shooting on; Hi+ has not been tried on a real camera.)
3. MENU, Camera Settings2, **Silent Shooting: On**.
4. MENU, tab **MODS**, open **Pre-Capture**, **Mod Status: ON**. Leave the menu.
5. Press the shutter **half-way** and hold it. The box counts `PRE-CAPTURE 4/10`, then says `READY: 10 PHOTOS - 1.2 S`: that is how many photos it has and how far back they go.
6. When it happens, press **all the way**. The photos from before are saved, and it goes on shooting for as long as you hold.
7. Let go. The box says `SAVED 10 FROM BEFORE - 7 AFTER`.

If you only go back to half-way, it starts keeping photos again at once.

## Settings

| Setting | Choices | What it does |
|---|---|---|
| Photos before press | 5, **10**, 15, 20, 30 | How many photos from before the press are saved. |
| Photos after press | **While I hold**, 1, 5, 10 | How many are saved after it. 1 = the photo that is under way when you press. |
| Longest wait | 10 s, **30 s**, 1 min, 2 min, 5 min | After that it stops by itself, so that the camera does not get hot. Press half-way again to go on. |
| Shutter | **Silent only**, Any | "Any" also allows the mechanical shutter. It then clicks and wears out all the time while you hold half-way. |
| Screen | Sony, **Keep picture** | "Sony" = black for a moment at a photo, as in Sony's own bursts. "Keep picture" = the last complete live picture stays instead. It stands still for that moment: the sensor is busy with the photo. |
| Shot timing | Off, **White frame**, White corners, Black frame, Black corners | Flashes for about 60 ms after each exposure report while buffering or shooting. The marks are screen overlays. They do not indicate a successful card write. |

## Good to know

- **Fewer photos than you chose?** The camera's memory is full. The mod notices this, lets the oldest photo go and keeps as many as fit. Compressed RAW or JPEG only makes room for more.
- Silent shutter reads the sensor line by line: fast things can look slanted, and some lamps make stripes.
- Pressing straight through without a pause is an ordinary burst.
- Shot Lab and in-camera Multi Shot also use the shutter button. If one of them is on, the box says which one to switch off.
- `NOT SAVED: 3 - CHECK THE CARD`: the camera refused to write so many photos (card full or locked).
- Switch the mod off only when the access light is out. Otherwise one photo that was not wanted can be saved.
- What the box says when something is not set right: `PRE-CAPTURE: NO CARD`, `PRE-CAPTURE: INTERVAL SHOOTING IS ON`, `PRE-CAPTURE: SWITCH THE FLASH OFF`, `PRE-CAPTURE: DRIVE MODE TO CONT. SHOOTING`, `PRE-CAPTURE: TURN SILENT SHOOTING ON`, `PRE-CAPTURE NEEDS THE DIAL ON P/A/S/M`, `PRE-CAPTURE DOES NOT WORK WITH BULB`.

## How the screen setting works

The black comes from Sony. The first step of every photo (`Stage_CaptureInit`, av-cam 0x63911834) turns the screen and HDMI black at the first photo of a burst, and at every later one if a live picture was shown since the photo before. It ends with the first picture that is marked as good. Pre-Capture did not add anything to it: Sony's own burst goes black just as often and just as long.

The same step looks at a switch that Sony left in the firmware and never uses: bit 4 of the byte 0x6433cd21 (0 as shipped). If it is set, the screen is not turned black, and live view stops only after the picture that is under way is complete. The mod sets this bit in RAM right before it starts a burst and clears it when the burst is over. Before that it checks the firmware bytes at both places that read the bit, the pointer to the block, the byte next door that must stay 0 (0x6433ccac) and that the switch itself is 0. If anything differs, it logs `pc_screen_skip` and Sony's black stays; a failed restore is logged as `pc_screen_restore`. Bursts that you start yourself without waiting half-way are Sony's and go black as always.

The border follows the exposure reports and can lag or skip a flash if the UI is busy. It surrounds the screen at a fixed position. The [Sony α9 III shooting timing display](https://helpguide.sony.net/ilc/2380/v1/en/contents/0414L_electronic_shutter_timing.html) inspired the choice of light or dark marks.

## What was tested

- 49 tests with the finished file (Sony's real burst handler, everything around it simulated) and more than 300 random users: letting go, full press, power switch, mode dial, time limit, refused shots, wrong firmware bytes, failed memory mapping, OFF at any moment. The switch is always 0 again afterwards and nothing else in that page is ever written.
- Virtual camera with Sony's firmware 4.04, dial on M, Silent Shooting on, JPEG:

| Burst speed | Sony's own burst, mod OFF | Pre-Capture, Screen: Sony | Pre-Capture, Screen: Keep picture |
|---|---|---|---|
| Lo | black at every photo, 0.16 to 0.19 s each | the same | never black, live pictures between the photos |
| Mid | black once, 0.1 s, then photo after photo | the same | never black |
| Hi | black once, 0.17 to 0.19 s, then photo after photo | the same | never black |
| Hi+ | black once, then the simulation stops after one photo | the same | the same stop, never black |

  Lo and Hi were run with the finished file, Mid and Hi+ with the same switch set by hand. Hi with the finished file: half press alone took 12 photos and saved none; with the full press 10 from before and 3 after were saved. Lo: 4 from before and 2 after.
- Only a real camera can show: whether the picture that stays is clean (not torn), how bright the first live pictures after a photo are (with the mechanical second curtain they could be dark, so try Silent Shooting first), and whether the burst is as fast as before.
