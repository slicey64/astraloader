# AstraLoader v2 (ILCE-7M3 FW 4.04)

Native in-process `LD_PRELOAD` mod loader for Sony a7 III (ILCE-7M3 FW 4.04):
- Zero `guard`, zero `ptrace`, zero `/etc` writes — uses `/setting/mode/dmode` + `/setting/env.txt`
- Dual-slot FAT32 + exFAT SD loading (**Slot 1 `/dev/mmcb1`** first, **Slot 2 `/dev/mmca1`** fallback)
- Loose `SD:/MODS/*.mod` + optional `AUTO.CFG` (up to **48 mods**), with legacy `MLV2.TAR` + `MLV2.SHA` fallback
- Reversible cold-boot toggle (`nflasha5` `"WBI1"` <-> `"WBI_"` with 512-byte backup at `/setting/nflasha5_hdr.bak`)

## Plain USB-C Install / Update / Status / Revert (No ESP32 Multi-Connector Required)

Put the camera in **USB Connection: Mass Storage** (power ON, plug in a normal USB-C cable):

```sh
# 1. Read-only local SHA-256 preflight (zero USB activity)
.venv/bin/python mods-testing/astra_loader_v2/install_astra_loader_v2_usb.py --check

# 2. Read-only camera status over USB-C
.venv/bin/python mods-testing/astra_loader_v2/install_astra_loader_v2_usb.py status --run

# 3. Install / update AstraLoader v2 (+ reversible WBI1->WBI_ cold-boot toggle)
.venv/bin/python mods-testing/astra_loader_v2/install_astra_loader_v2_usb.py install --run

# 4. Full factory revert over USB-C (removes /setting files + restores stock WBI1)
.venv/bin/python mods-testing/astra_loader_v2/install_astra_loader_v2_usb.py uninstall --run
```

> Pass `--no-wbi` with `install --run` if you want to update `/setting/astra_loader.so` + `/setting/astra_core.bin` without touching `nflasha5`.

## SD Card Setup (`SD:/MODS/`)

Copy the contents of `SD_CARD_MODS/` into a `MODS/` folder at the root of any FAT32 or exFAT SD card in **Slot 1** or **Slot 2**:
- Add or remove any `.mod` file by dragging and dropping into `SD:/MODS/`.
- Optional `SD:/MODS/AUTO.CFG`: uncomment any filename or display name (e.g. `AstraUI.mod`) to auto-enable on boot without pressing `MENU`.
- **Safe bypass:** Booting with no `/MODS/` folder (or touching `/setting/disable_astra_loader`) boots 100% stock Sony firmware.

## Emergency Recovery

If you ever need recovery outside USB-C Service Mode, `install_astra_loader_v2.sh` can also be run over the `a7iii-shell` multi-connector recovery shell (`uninstall` / `restore-wbi`).
