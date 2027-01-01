# AstraLoader V2

reversible RAM-wipe persistent SD loaded mod pack plus redesigned UI for the a7iii

includes mods like opengate 3:2, film emulation, 6k oversampled 1080p and IBIS modification (see [credits](#credits) for attributions)

please note, this is a work in progress. this isn't finished, so things may change

> **Safety Notice:** Strictly pinned to **ILCE-7M3 FW 4.04**. Never install or run on another camera model or firmware version. All firmware-extracted Sony binaries (`libObj.so`, `viewUnified2.so`, `libtestcmd.so`, `av-cam.bin`, eMMC dumps) are intentionally excluded and gitignored. 

---

## Highlights

### AstraLoader v2 (`loader/` → `dist/`)
- **Native in-process `LD_PRELOAD` architecture:** Uses Sony's built-in `/setting/mode/dmode` + `/setting/env.txt` mechanism (zero `/etc` writes, zero `guard`, zero `ptrace`).
- **Dual-slot FAT32 & exFAT SD loading:** Checks **Slot 1 (`/dev/mmcb1`)** first, falls back to **Slot 2 (`/dev/mmca1`)**.
- **Drop-in `SD:/MODS/*.mod` + optional `AUTO.CFG`:** Supports up to **48 mods** with full `MlModsApi` runtime registry, plus legacy `MLV2.TAR` fallback.
- **Plain USB-C install, update & revert:** Zero ESP32 multi-connector required (`dist/install_astra_loader_v2_usb.py`), with reversible `nflasha5` cold-boot toggle (`WBI1` ↔ `WBI_`, 512-byte backup saved at `/setting/nflasha5_hdr.bak`).
- **Safe bypass:** Booting with no `/MODS/` folder (or touching `/setting/disable_astra_loader`) boots 100% stock Sony firmware.

### Included Mod Suite (`mods/` → `dist/SD_CARD_MODS/`)

| Mod | Category | Summary |
|---|---|---|
| `AstraUI.mod` | UI / OS | Full-screen 60 Hz cinema HUD & Swiss-minimal Menu (`Fn` drawer, Shutter Angle `180°/90°/360°/172.8°` auto-sync, Anamorphic `1.33x–2.0x` + dual aspect guides + dimmed matte masks, live histogram with highlight/shadow clip alerts, Safe-Mode conflict guard, native `C1/C2/C3/AEL` quick actions, Film Preset Pack submenu, SD-persisted config & 3 shooting profiles, themes, custom USB Connected screen & Tamagotchi) |
| `OpenGate7M3.mod` | Video | Full-sensor 3:2 Open Gate video recording + Top/Centred desqueeze HUD sync |
| `FilmSims3D.mod` | Color / Look | Hardware 3D LUT film simulations organized into curated packs (Fuji, Cinema & ARRI, Sony, Ricoh GR, Leica & Hassy, Lumix & Pentax) + SD card `.cube`/`.lut`/`.zplook` pack support |
| `RecipeLab.mod` | Color / Look | Photo film recipes organized into curated packs (Fuji, Kodak, Cinema & GR, Leica & Sony, Ilford B&W, Classic Color) + SD card custom preset support |
| `BracketLab.mod` | Photo | Hookless HDR exposure bracketing (3/5/7 shots, auto-restores exposure), intervalometer (2s–60s), and remote self-timer triggered from C1/C2/C3/Trash |
| `FalseColor.mod` | Monitoring | Exposure false-color overlay |
| `Face120p.mod` | Autofocus | Face/Eye AF in 120p slow-motion |
| `Pro422Advanced.mod` | Video | 4:2:2 / high-bitrate codec tables |
| `XavcSI.mod` | Video | All-Intra (XAVC S-I) recording mode |
| `PhotoColorFix.mod` | Utility | Auto-on repair for pink/green-tinted photos left by older `CineCleanNR.mod` (resets saved DFENR byte `0x64340d14` to stock `0`, 0 hooks, 0 threads) |
| `Sixk2430.mod` | Video | 6K 24p/30p video modes |
| `ArriCurves.mod` | Color / Look | ARRI-style log/tone curves |
| `NoTvNag.mod` | Utility | Suppresses NTSC/PAL selector nag |
| `SteadyWide.mod` | Stabilization | Wider steady-shot stabilization margin |
| `WobbleFix.mod` | Stabilization | Rolling-shutter / stabilization wobble correction |
| `LongClips.mod` | Video | Removes 29m59s video recording limit |
| `MotionLog.mod` | Telemetry | Motion/gyro metadata logging |
| `VideoEye.mod` | Autofocus | Video Eye-AF enhancements |
| `PreCapture.mod` | Photo | Pre-shutter burst buffering |
| `RawFilm.mod` | Video | Raw film capture pipeline |

All 20 staged `.mod` binaries pass offline ARMv7 Thumb zero-VFP/NEON, relocation, and cross-mod SMOD hook audits (13 unique hooks, 0 conflicts).

---

## Adding mods/presets/LUTs

In order to add new `.mod` files to the loader that aren't included or are personally created for your own use, all you have to do is add the `.mod` files into the existing `SD:/MODS` folder on the root of your SD card. To adjust what mods auto-start at boot, edit `SD:/MODS/AUTO.CFG` with a one-word file name per line. 

Adding 3D/1D LUTs is as simple as placing them in the `SD:/LUTS` or `SD:/MODS/LUTS` folder on your SD card. AstraLoader supports `.cube`, `.LUT`, and `.zplook` file extensions. It is limited to 16 files at 2MB max each. If the LUT has a title name embedded, it reads that name instead of the filename.

Photo presets can be added under `SD:/PRESETS` or `SD:/MODS/PRESETS`. For now, the supported file extensions are `.preset`, `.cfg`, `.ini`, or `.txt`. Max of 16 files at 32kb each, or 32 total custom presets. This can be modified later down the line, but there are plenty included for now. For creating your own custom preset, here's a sample:

```ini
[Warm Street]
style = Portrait       # Standard, Vivid, Neutral, Portrait, Landscape, BW, Clear, Deep, Light, Sunset, Night, Autumn, Sepia
con = -1               # -3 to +3
sat = +1               # -3 to +3
sharp = 0              # -3 to +3
wb = 5600K             # AWB, Keep, Daylight, Cloudy, Shade, Tungsten, or 2500–9900
ab = A2                # A0–A7 / B1–B7 or -7..+7
gm = G1                # G0–G7 / M1–M7 or -7..+7
dro = Lv2              # Off, Auto, or Lv1–Lv5
pe = Off               # Off (0) or 1–13 (skipped automatically if FilmSims3D is active)
```

The UI automatically writes `ASTRA_CFG.DAT` as a saved profile directly to your SD card so the settings survive battery pulls, and can be transferred between cameras or backed-up. 

## Key AstraUI & Companion Features

- **Preserves Stock Custom Keys & Stock `Fn` Menu:** Unassigned `C1/C2/C3/AEL` keys and the `Fn` button pass straight through to Sony's native bindings by default (no rebinding required); AstraUI yields automatically whenever Sony's native `Fn`, Quick Navi, ISO/WB/Drive/Focus Area pages, or Auto Review open. Optional **Setup -> Keys -> Fn key** (`Stock / Astra`) enables the Astra Fn drawer.
- **2-Level Anti-Aliased Typography:** Smooth alpha-blended anti-aliasing on `MD` (22 pt) and `LG` (26.5 pt) glyphs in AstraUI and live FilmSims3D/RecipeLab pickers, budgeted automatically so labels never truncate and every frame stays below the 1,900 `fillRect` hardware ceiling.
- **Flat 1-Tap Controls & Grouped Photo / Mods Tabs:** Binary `On/Off` settings, 0-sub-option mods, and the `Power` row in Mod Detail toggle directly in one press without nested `[Off / On]` popups. **Photo** is organized into 5 categories (`Quality & File`, `Focus`, `Exposure & Drive`, `Shutter & IBIS`, `Noise Reduction`) and **Mods** is grouped into 4 categories (`Video & Codec`, `Color & Look`, `Focus & IBIS`, `Photo & Tools`), while video and look mods remain directly accessible on **Video** and **Look**.
- **Touch-Scrollable Menus & Multi-Selector Joystick:** Vertical finger-drag smoothly scrolls menus, category lists, option lists, and pack submenus without accidental activation (while playback and auto-review pass all touch gestures straight to Sony). Full 8-way Multi-Selector joystick navigation + hardware hold-repeat + center push work across AstraUI menus and live FilmSims3D/RecipeLab pickers.
- **Shutter Angle & Auto-Sync:** Choose `180°`, `90°`, `360°`, or `172.8°` in **Video -> Shutter angle** to display live shutter angle on the HUD and automatically step shutter speed when switching frame rates (`24p / 30p / 60p / 120p`), pausing during recording and yielding to manual dial overrides.
- **Anamorphic, Dual Aspect Guides & Dimmed Matte Masks:** Configure `1.33x / 1.5x / 1.8x / 2.0x` desqueeze guides, simultaneous dual-deliverable frame guides (`16:9+9:16`, `2.39+4:5`, `2.39+9:16`), and letterbox/pillarbox matte opacity (`40% / 65% / 95% / Lines`) in **Setup -> Assist**.
- **Histogram Clipping & Shadow-Crush Alert:** Highlight clipped top bins in red and crushed shadow bins in cyan right on the live 48-bin histogram—plus optional 3 px top/bottom live-view border alerts without distorting the panel LUT.
- **Pack-Based Film Presets (POC):** Opening **Film Sims 3D** or **Recipe Lab** from **Look** or **Mods** opens a dedicated pack submenu with pack names, short descriptions, and look counts so you only flip through a focused pack (`4–21` looks) instead of all 57/77 entries at once, with **Up/Down** hopping packs live.
- **Safe-Mode Conflict Guard:** Live warning banner and toggle guard in **Setup -> System** that blocks known mutually-exclusive combinations (`OpenGate` vs `6K`/`RawFilm`, `6K` vs `Pro 422`/`XAVC S-I`/`RawFilm`, `FilmSims3D` vs `ArriCurves`, `PreCapture` vs `BracketLab`, and `RawFilm` at `>= 50p`).
- **Native Custom Key Quick Actions:** Bind `C1`, `C2`, `C3`, `AEL`, or any `Fn` drawer slot in **Setup -> Keys** to one-tap actions (`Next Film Look`, `Film Picker`, `Next Recipe`, `Recipe Picker`, `Shutter Angle`, `Anamorphic`, `Clip Alert`), any mod toggle, or any AstraUI setting.
- **Persistent Config & Shooting Profiles:** Automatically saves AstraUI settings (`ASTRA_CFG.DAT`) and 3 user profiles (`ASTRA_P1.DAT`–`ASTRA_P3.DAT`) to your SD card across battery pulls without ever auto-enabling experimental mods.
- **Bracket Lab (`BracketLab.mod`):** Hookless HDR exposure bracketing (`±1.0` to `±3.0 EV`, 3/5/7 shots in both P/A/S and Manual+Fixed ISO), intervalometer (`2s–60s`, 3 to Unlimited shots), and self-timer (`2s / 5s / 10s`), with instant mid-run cancel and guaranteed exposure restore.

---

## Previews (`AstraUI.mod`)

| Video Live View | Photo Live View |
|---|---|
| ![Video Live View](docs/previews/preview_live_video.png) | ![Photo Live View](docs/previews/preview_live_photo.png) |

| Film Sims 3D Pack Submenu | Recipe Lab Pack Submenu |
|---|---|
| ![Film Sims Pack Submenu](docs/previews/preview_pack_filmsims.png) | ![Recipe Lab Pack Submenu](docs/previews/preview_pack_recipelab.png) |

| Grouped Photo Tab | Grouped Mods Tab |
|---|---|
| ![Grouped Photo Tab](docs/previews/preview_photo_groups.png) | ![Grouped Mods Tab](docs/previews/preview_mods_groups.png) |

| Menu | `Fn` Quick Drawer |
|---|---|
| ![Menu](docs/previews/preview_menu_look.png) | ![Fn Drawer](docs/previews/preview_fn_drawer.png) |

| Open Gate 3:2 Top HUD | Custom USB Connected Screen |
|---|---|
| ![Open Gate HUD](docs/previews/preview_opengate_top_hud.png) | ![USB Connected](docs/previews/preview_usb_obsidian.png) |

---

## Quick Start (Plain USB-C — No Hardware Tool Needed)

1. Install Python USB dependencies in a virtual environment:
   ```sh
   python3 -m venv .venv
   .venv/bin/pip install -r requirements.txt
   ```
2. Set the camera to **USB Connection: Mass Storage**, power ON, and connect a normal USB-C cable.
3. Run the installer from the repo root (use `sudo` on macOS if required for raw USB access):
   ```sh
   # Local SHA-256 preflight (zero USB activity)
   .venv/bin/python dist/install_astra_loader_v2_usb.py --check

   # Check current camera install status over USB-C
   .venv/bin/python dist/install_astra_loader_v2_usb.py status --run

   # Install / update AstraLoader v2 (+ reversible WBI1 -> WBI_ toggle)
   .venv/bin/python dist/install_astra_loader_v2_usb.py install --run

   # Full factory revert (removes /setting files + restores stock WBI1)
   .venv/bin/python dist/install_astra_loader_v2_usb.py uninstall --run
   ```
4. Copy `dist/SD_CARD_MODS/` to a `MODS/` folder at the root of any **FAT32 or exFAT** SD card in **Slot 1** or **Slot 2** (`SD:/MODS/`).
   - Optionally uncomment mod names in `SD:/MODS/AUTO.CFG` (e.g., `AstraUI.mod`) to auto-enable on boot.
   - Power cycle the camera (pull battery after initial `install`).

### Fetch Camera Logs (Read-Only)
```sh
.venv/bin/python usb_tools/fetch_mod_log.py
```

---

## Repository Layout

```text
AstraLoader/
├── loader/          # AstraLoader v2 C/ASM source, installers, and Unicorn/E2E tests
├── usb_tools/       # Plain USB-C Jiritsu Service Mode transport, log fetcher, and pmca
├── mods/
│   ├── astra_ui/    # AstraUI source, font/pet/icon generators, Unicorn tests, preview renderer
│   ├── cinema_common/
│   ├── ui_test_common/
│   ├── companion/   # Companion v0.9.7 mod sources & build/audit scripts
│   └── a7iii_main/  # Integrated a7iii-main mod sources
├── dist/            # Ready-to-use release bundle (loader binaries, USB installer, SD_CARD_MODS/)
├── docs/previews/   # Host-rendered 640x480 AstraUI previews
└── LICENSES/        # Third-party licenses (GPL-3.0, MIT)
```

---

## Building From Source

All mods and loader binaries compile offline as **ARMv7 Thumb / ARM soft-float (`-mfpu=none`, zero VFP/NEON)** using `clang` / `zig cc` and verify against pinned FW 4.04 firmware binaries (`libObj.so`, `viewUnified2.so`, `libtestcmd.so`, `av-cam.bin`, which you must extract from your own camera — never committed here):

```sh
python3 -m venv .venv
.venv/bin/pip install -r requirements-build.txt
```

See individual build scripts inside `loader/` and `mods/` for full Capstone zero-VFP/NEON, relocation, and 3-base Unicorn verification gates.

## Licenses
See [LICENSES/](LICENSES/) for upstream `sony-pmca-re` and `prism-research` licenses.

## Credits

the UI and reworked mod loader was built by me, but the mods themselves wouldn't be possible without these legends:

* [prism-research](https://github.com/AlphaPrism-dev/prism-research/) for the original Arri Curves mod, opengate work, the mlv2 loader and other miscellaneous BIONZ-X research for other cameras that laid the groundwork for most of what these mods run on
* [pogi's repo](https://github.com/abetllacer/a7iii-mods-private) for pro 422, XAVC S-I, Photo Color Fix, 6K 24p/30p, 120p face tracking, false color, NTSC/PAL banner removal, film sims/recipe lab ports, opengate porting and overall reverse-engineering, arri curves rework and other miscellaneous work
* [voxivoid](https://github.com/voxivoid/recipe-lab-sony-pmca) for the original recipe lab mod
* [nolan2628](https://github.com/voxivoid/recipe-lab-sony-pmca) for the original film sims 3D plugin
* [JovanXin](https://github.com/JovanXin/a7iii) for the RAW film, steady wide, wobble fix, long clips, motion log, video eye AF and pre-capture mods

