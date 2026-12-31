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
| `AstraUI.mod` | UI / OS | Full-screen 60 Hz cinema HUD (Live View, Swiss-minimal Menu, `Fn` drawer, live Sony histogram, taller EV meter, themes, custom USB Connected screen & Tamagotchi) |
| `OpenGate7M3.mod` | Video | Full-sensor 3:2 Open Gate video recording + Top/Centred desqueeze HUD sync |
| `FilmSims3D.mod` | Color / Look | 57 custom 3D LUT film simulations with live overlay picker |
| `RecipeLab.mod` | Color / Look | 77 film recipe presets with live overlay picker |
| `FalseColor.mod` | Monitoring | Exposure false-color overlay |
| `Face120p.mod` | Autofocus | Face/Eye AF in 120p slow-motion |
| `Pro422Advanced.mod` | Video | 4:2:2 / high-bitrate codec tables |
| `XavcSI.mod` | Video | All-Intra (XAVC S-I) recording mode |
| `CineCleanNR.mod` | Video | Reduced internal video noise reduction |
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

All 19 staged `.mod` binaries pass offline ARMv7 Thumb zero-VFP/NEON, relocation, and cross-mod SMOD hook audits (0 hook conflicts).

---

## Previews (`AstraUI.mod`)

| Video Live View | Photo Live View |
|---|---|
| ![Video Live View](docs/previews/preview_live_video.png) | ![Photo Live View](docs/previews/preview_live_photo.png) |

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
* [pogi's repo](https://github.com/abetllacer/a7iii-mods-private) for pro 422, XAVC S-I, cine clean NR, 6K 24p/30p, 120p face tracking, false color, NTSC/PAL banner removal, film sims/recipe lab ports, opengate porting and overall reverse-engineering, arri curves rework and other miscellaneous work
* [voxivoid](https://github.com/voxivoid/recipe-lab-sony-pmca) for the original recipe lab mod
* [nolan2628](https://github.com/voxivoid/recipe-lab-sony-pmca) for the original film sims 3D plugin
* [JovanXin](https://github.com/JovanXin/a7iii) for the RAW film, steady wide, wobble fix, long clips, motion log, video eye AF and pre-capture mods

