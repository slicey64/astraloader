#!/usr/bin/env python3
"""Fetch temporary camera logs with a bounded service-reply reader.

The reader follows the local CT1 implementation and preserves partial bytes
if a transfer stalls. Live mode enters service mode and uses MOUNT,
SET_FILE_PATH, GET_FILE2 and UNMOUNT.

Use --list to inspect paths offline without accessing USB.
"""
from __future__ import annotations

import argparse
import datetime
import importlib.util
import os
from pathlib import Path
import platform
import struct
import sys
import traceback

ROOT = Path(__file__).resolve().parent
DEFAULT_REPO = ROOT
DEFAULT_OUT = ROOT / "camera_logs"
DEFAULT_PATHS = ('/tmp_bt/mlv2/receipt', '/tmp_bt/mods/mod_loader.log', '/tmp_bt/mods/ui_inval_test.log', '/tmp_bt/mods/ui_gate_test.log', '/tmp_bt/mods/key_log.log', '/tmp_bt/mods/astra_ui.log', '/tmp_bt/mods/telemetry_probe.log', '/tmp_bt/mods/film_sims_3d.log', '/tmp_bt/mods/recipe_lab.log', '/tmp_bt/mods/opengate_7m3.log', '/tmp_bt/mods/false_color.log', '/tmp_bt/mods/pro_422_advanced.log', '/tmp_bt/mods/xavc_si.log', '/tmp_bt/mods/photo_color_fix.log', '/tmp_bt/mods/bracket_lab.log', '/tmp_bt/mods/sixk_2430.log', '/tmp_bt/mods/face_120p.log', '/tmp_bt/mods/arrivederci.log', '/tmp_bt/mods/no_tv_nag.log')


def load_runner(repo_dir: Path):
    path = (repo_dir / "run_a7m3_ram_test.py").resolve()
    if not path.is_file():
        raise FileNotFoundError(f"runner not found: {path}")
    spec = importlib.util.spec_from_file_location("a7m3_runner", path)
    if spec is None or spec.loader is None:
        raise ImportError(f"cannot load {path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def read_service_answer(driver, sequence):
    """Read service replies without discarding bytes at 0x8000 boundaries.

    Adapted from the local CT1 reader. The reader sends no packets.
    """
    out = bytearray()
    total = None
    while True:
        raw = b""
        for _ in range(4):
            raw = bytes(driver.read(12))
            if raw:
                break
        if len(raw) != 12:
            raise RuntimeError(f"invalid service header length {len(raw)}")
        size, _func, seq, _version, _micon, _offset, response = struct.unpack("<IHHBBBB", raw)
        if seq != sequence:
            raise RuntimeError(f"service sequence {seq}, expected {sequence}")
        if total is None:
            total = size
            if total > 64 * 1024 * 1024:
                raise RuntimeError(f"service reply too large: {total}")
        part = min(total - len(out), 0x100000)
        received = empty = 0
        cap = 0x1000 if sys.platform.startswith("linux") else 0x8000
        while received < part:
            want = min(part - received, cap)
            try:
                chunk = bytes(driver.read((want + 511) // 512 * 512,
                                          timeout=15000 if not received and not empty else 2000))
            except Exception as exc:
                if type(exc).__name__ != "GenericUsbException":
                    raise
                chunk = b""
            if not chunk:
                empty += 1
                if empty > 4:
                    exc = RuntimeError(f"service reply stalled at {len(out)} of {total} bytes")
                    exc.partial = bytes(out)
                    raise exc
                continue
            if len(chunk) > want:
                raise RuntimeError("service reply exceeded requested part")
            empty = 0
            out.extend(chunk)
            received += len(chunk)
        if len(out) >= total:
            return response, bytes(out)


def install_service_reader(senser) -> None:
    """Route replies through the bounded reader."""

    def safe_send_senser_packet(pFunc, data, oData=None):
        if oData is not None:
            raise RuntimeError("oData redirection unsupported")
        header = struct.pack(
            "<IHHBBBB", len(data), pFunc, senser._sequence, 0, 0, 0, 0
        )
        senser.driver.write(header + bytes(data))
        response, out = read_service_answer(senser.driver, senser._sequence)
        senser._sequence += 1
        return response, out

    senser.sendSenserPacket = safe_send_senser_packet


def require_native_usb_host() -> None:
    """WSL USB forwarding can lose the camera on service-mode re-enumeration."""
    if sys.platform.startswith("linux") and (
        "microsoft" in platform.release().lower() or os.environ.get("WSL_DISTRO_NAME")
        or os.environ.get("WSL_INTEROP")
    ):
        raise RuntimeError("Live capture requires native Linux or macOS. WSL USB re-enumeration is unsupported.")


def read_cam_file(runner, senser, cam_path: str, events: list[dict]) -> tuple[bytes | None, str]:
    errors = []
    for via in runner.FETCH_VIAS:
        try:
            runner.jiritsu_cmd(
                senser,
                runner.JIRITSU_SET_FILE_PATH,
                b"\x00" + (via + cam_path).encode("ascii") + b"\x00",
                events,
            )
            data = runner.jiritsu_cmd(senser, runner.JIRITSU_GET_FILE2, runner.GET_FILE2_ARGS, events)
            return data, f"ok {len(data)} B via {via}"
        except runner.JiritsuStatus as exc:
            errors.append(f"{via}: {exc.status:#010x}" if hasattr(exc, "status") else f"{via}: {exc}")
        except Exception as exc:
            partial = getattr(exc, "partial", None)
            if partial:
                return partial, f"partial {len(partial)} B via {via} ({exc})"
            errors.append(f"{via}: {exc}")
    return None, "not read (" + "; ".join(errors) + ")"


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--repo-dir", type=Path, default=DEFAULT_REPO)
    ap.add_argument("--out-dir", type=Path, default=None)
    ap.add_argument("--list", action="store_true", help="List default paths without accessing USB")
    ap.add_argument("paths", nargs="*", help="Camera paths to fetch, or the default list")
    args = ap.parse_args(argv)

    if args.list:
        print("\n".join(args.paths or DEFAULT_PATHS))
        return 0
    require_native_usb_host()
    runner = load_runner(args.repo_dir)
    stack = runner.load_usb_stack(args.repo_dir)

    stamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
    out_dir = args.out_dir or (DEFAULT_OUT / stamp)
    out_dir.mkdir(parents=True, exist_ok=True)
    events: list[dict] = []
    session = auth = senser = None
    mounted = False
    rc = 0
    try:
        session, auth, senser = runner.enter_service_mode(stack, events)
        install_service_reader(senser)
        runner.jiritsu_cmd(senser, runner.JIRITSU_MOUNT, b"\x00\x00", events)
        mounted = True
        for cam_path in args.paths or DEFAULT_PATHS:
            data, status = read_cam_file(runner, senser, cam_path, events)
            print(f"  {cam_path}: {status}")
            if data is not None:
                suffix = ".partial" if status.startswith("partial ") else ""
                (out_dir / (Path(cam_path).name + suffix)).write_bytes(data)
                if suffix:
                    rc = 1
            elif args.paths:
                rc = 1
    except Exception:
        traceback.print_exc()
        rc = 1
    finally:
        if mounted and senser is not None:
            try:
                runner.jiritsu_cmd(senser, runner.JIRITSU_MOUNT, b"\x00\x01", events)
            except Exception as exc:
                print(f"cleanup umount error: {exc!r}", file=sys.stderr)
        if session is not None and auth is not None:
            try:
                runner._leave_service_mode(stack, session, auth, events)
            except Exception as exc:
                print(f"cleanup service-exit error: {exc!r}", file=sys.stderr)
        print(f"Saved in: {out_dir}")
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
