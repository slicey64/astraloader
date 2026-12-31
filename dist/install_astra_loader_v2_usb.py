#!/usr/bin/env python3
"""Plain USB-C Installer, Updater, Status Checker & Uninstaller for AstraLoader v2 (ILCE-7M3 FW 4.04).

Zero ESP32 multi-connector required — uses the exact same Mass Storage (054C:0C02) -> Jiritsu
Service Mode (054C:0336) + temporary /tmp/jiritsu/libJit.so handshake proven by run_a7m3_ram_test.py.

Usage (from mods-testing/astra_loader_v2/ or repo root):
  # Read-only local preflight (default, zero USB):
  .venv/bin/python mods-testing/astra_loader_v2/install_astra_loader_v2_usb.py --check

  # Read-only camera status over USB-C:
  .venv/bin/python mods-testing/astra_loader_v2/install_astra_loader_v2_usb.py status --run

  # Install / update AstraLoader v2 (+ reversible WBI1->WBI_ cold-boot toggle) over USB-C:
  .venv/bin/python mods-testing/astra_loader_v2/install_astra_loader_v2_usb.py install --run

  # Install without touching nflasha5 (e.g. if already WBI_ or testing env.txt only):
  .venv/bin/python mods-testing/astra_loader_v2/install_astra_loader_v2_usb.py install --run --no-wbi

  # Full factory revert over USB-C (removes /setting files + restores stock WBI1):
  .venv/bin/python mods-testing/astra_loader_v2/install_astra_loader_v2_usb.py uninstall --run
"""
from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import struct
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
for _cand in (
    HERE.parent / "usb_tools",
    HERE.parent,
    HERE.parents[2] / "mods-testing" if len(HERE.parents) >= 3 else HERE.parent,
):
    if (_cand / "run_a7m3_ram_test.py").is_file():
        sys.path.insert(0, str(_cand))
        break

import run_a7m3_ram_test as ram  # noqa: E402
import fetch_mod_log  # noqa: E402

USB_STAGE_PREFIX = "/tmp/jiritsu/../../tmp_bt/al2_usb"
USB_RECEIPT_CAM_PATH = "/tmp_bt/al2_usb/receipt.txt"
USB_CHUNK_BYTES = 20480


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def verify_local_bundle(bundle_dir: pathlib.Path) -> dict[str, bytes]:
    manifest_path = bundle_dir / "astra_loader_v2_manifest.json"
    if not manifest_path.is_file():
        raise FileNotFoundError(f"Missing {manifest_path}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    files_meta = manifest["files"]
    loaded: dict[str, bytes] = {}
    for name in ("astra_loader.so", "astra_core.bin", "astra_usb_helper.so"):
        p = bundle_dir / name
        if not p.is_file():
            raise FileNotFoundError(f"Missing {p}")
        data = p.read_bytes()
        exp = files_meta[name]
        got_sha = sha256_bytes(data)
        if len(data) != exp["bytes"] or got_sha != exp["sha256"]:
            raise ValueError(f"Digest mismatch for {name}: got ({len(data)}, {got_sha}) != ({exp['bytes']}, {exp['sha256']})")
        loaded[name] = data
    return loaded


def execute_usb_action(
    stack,
    action: str,
    bundle: dict[str, bytes],
    *,
    no_wbi: bool = False,
    poll_sleep: float = 0.5,
) -> tuple[str, list[dict]]:
    events: list[dict] = []
    svc_dev, svc_auth, senser = ram.enter_service_mode(stack, events, poll_sleep=poll_sleep)

    mounted = False
    uploaded_lib = False
    receipt_text = ""
    last_read_err = ""
    try:
        if hasattr(senser, "driver") and hasattr(senser, "_sequence"):
            fetch_mod_log.install_service_reader(senser)
        ram.jiritsu_cmd(senser, ram.JIRITSU_MOUNT, b"\x00\x00", events)
        mounted = True

        # 1. Trigger astra_usb_helper.so via /tmp/jiritsu/libJit.so, then immediately delete it.
        uploaded_lib = True
        ram._upload_file(senser, ram.LIBJIT_TARGET, bundle["astra_usb_helper.so"], events)
        ram.jiritsu_cmd(senser, ram.JIRITSU_SET_FILE_PATH, b"\x00" + ram.LIBJIT_TARGET.encode("ascii") + b"\x00", events)
        ram.jiritsu_cmd(senser, ram.JIRITSU_FILE_DELETE2, b"\x00", events)
        uploaded_lib = False

        if poll_sleep > 0:
            time.sleep(min(1.5, poll_sleep * 3))

        # 2. Upload command + (for install) chunked payloads + SHA-256 sidecars into /tmp_bt/al2_usb/.
        if action == "status":
            cmd_bytes = b"STATUS\n"
        elif action == "install":
            cmd_bytes = b"INSTALL_NOWBI\n" if no_wbi else b"INSTALL\n"
            for prefix, fname, sha_name in (
                ("l", "astra_loader.so", "loader.sha"),
                ("c", "astra_core.bin", "core.sha"),
            ):
                blob = bundle[fname]
                ram._upload_file(senser, f"{USB_STAGE_PREFIX}/{sha_name}", (sha256_bytes(blob) + "\n").encode("ascii"), events)
                n_chunks = (len(blob) + USB_CHUNK_BYTES - 1) // USB_CHUNK_BYTES
                for idx in range(n_chunks):
                    chunk = blob[idx * USB_CHUNK_BYTES : (idx + 1) * USB_CHUNK_BYTES]
                    ram._upload_file(senser, f"{USB_STAGE_PREFIX}/{prefix}{idx:03d}", chunk, events, log_event=False)
        elif action == "uninstall":
            cmd_bytes = b"UNINSTALL\n"
        else:
            raise ValueError(f"Unknown action {action}")

        ram._upload_file(senser, f"{USB_STAGE_PREFIX}/cmd.txt", cmd_bytes, events)
        ram._upload_file(senser, f"{USB_STAGE_PREFIX}/usb_ready", b"ok\n", events)

        # 3. Poll for /tmp_bt/al2_usb/receipt.txt using the proven 3-byte GET_FILE2_ARGS selector.
        for _ in range(30):
            if poll_sleep > 0:
                time.sleep(min(0.5, poll_sleep))
            for via in ram.FETCH_VIAS:
                try:
                    ram.jiritsu_cmd(
                        senser,
                        ram.JIRITSU_SET_FILE_PATH,
                        b"\x00" + (via + USB_RECEIPT_CAM_PATH).encode("ascii") + b"\x00",
                        events,
                        log_event=False,
                    )
                    raw = ram.jiritsu_cmd(senser, ram.JIRITSU_GET_FILE2, ram.GET_FILE2_ARGS, events, log_event=False)
                    receipt_text = raw.decode("utf-8", errors="replace")
                    if "AL2_USB_RESULT=" in receipt_text or "AL2_USB_ERR=" in receipt_text:
                        break
                except Exception as exc:
                    last_read_err = f"{via}: {exc}"
            if "AL2_USB_RESULT=" in receipt_text or "AL2_USB_ERR=" in receipt_text:
                break
        if not receipt_text and last_read_err:
            events.append({"t": ram._utc_now(), "event": f"receipt_read_err: {last_read_err}"})
    finally:
        if uploaded_lib:
            try:
                ram.jiritsu_cmd(senser, ram.JIRITSU_SET_FILE_PATH, b"\x00" + ram.LIBJIT_TARGET.encode("ascii") + b"\x00", events)
                ram.jiritsu_cmd(senser, ram.JIRITSU_FILE_DELETE2, b"\x00", events)
            except Exception:
                pass
        if mounted:
            try:
                ram.jiritsu_cmd(senser, ram.JIRITSU_MOUNT, b"\x00\x01", events)
            except Exception:
                pass
        ram._leave_service_mode(stack, svc_dev, svc_auth, events)

    return receipt_text, events


def main(argv: list[str] | None = None) -> int:
    default_bundle = HERE if (HERE / "astra_loader_v2_manifest.json").is_file() else (HERE.parent / "dist")
    ap = argparse.ArgumentParser(description="Plain USB-C installer/uninstaller for AstraLoader v2 (ILCE-7M3 FW 4.04)")
    ap.add_argument("action", nargs="?", choices=("status", "install", "uninstall"), default="status")
    ap.add_argument("--bundle-dir", type=pathlib.Path, default=default_bundle)
    ap.add_argument("--check", action="store_true", help="Read-only local SHA-256 verification only (zero USB)")
    ap.add_argument("--run", action="store_true", help="Execute the selected action on a connected ILCE-7M3 over USB-C")
    ap.add_argument("--no-wbi", action="store_true", help="For install: skip nflasha5 WBI1->WBI_ toggle")
    args = ap.parse_args(argv)

    bundle = verify_local_bundle(args.bundle_dir)
    print(f"LOCAL BUNDLE OK ({args.bundle_dir}):")
    for nm, blob in bundle.items():
        print(f"  {nm:22s} {len(blob):6d} B  {sha256_bytes(blob)}")

    if args.check or not args.run:
        print("\nRead-only preflight complete (zero USB activity). Pass --run to execute on camera.")
        return 0

    pmca_dir = ram._default_pmca_dir()
    stack = ram.load_usb_stack(pmca_dir)
    receipt, events = execute_usb_action(stack, args.action, bundle, no_wbi=args.no_wbi)
    print("\n=== Camera USB-C Receipt ===")
    if receipt.strip():
        print(receipt.strip())
    else:
        print("(no receipt returned)")
        for ev in events[-4:]:
            print("  diag:", ev)
    if "AL2_USB_RESULT=OK" not in receipt:
        return 1
    if args.action == "install":
        print("\nInstall complete! Unplug USB-C, put your SD card (with /MODS/) in Slot 1 or Slot 2, pull battery, and power ON.")
    elif args.action == "uninstall":
        print("\nFactory revert complete! Camera is back to 100% stock.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
