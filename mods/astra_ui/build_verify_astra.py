#!/usr/bin/env python3
"""Run the complete offline AstraUI pre-staging pass. Use --stage to package."""
import argparse
import importlib.util
from pathlib import Path
import shutil
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
PACK = ROOT / 'mods-testing'
COMMON = ROOT / 'source/src/ui_test_common'


def run(*args, cwd=ROOT):
    cmd = [sys.executable, *map(str, args)]
    print('+', ' '.join(cmd), flush=True)
    subprocess.run(cmd, cwd=cwd, check=True)


def check_pack_contract(mod):
    spec = importlib.util.spec_from_file_location('testing_builder', PACK / 'build_custom_pack.py')
    builder = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(builder)
    others = [PACK / 'components' / name for name in builder.DAILY_MODS if name != mod.name]
    # Use rebuilt companion outputs before the daily pack has been staged.
    companions = HERE.parents[1] / 'companion_v097/components'
    others = [companions / p.name if (companions / p.name).is_file() else p for p in others]
    builder.check_pack_conflicts([*others, mod])
    print('PASS daily pack hook and PRH1 slot audit. AstraUI owns slot 0.', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stage', action='store_true', help='Copy the verified mod and rebuild the testing pack')
    args = parser.parse_args()
    run(HERE / 'check_astra_firmware.py')
    run(COMMON / 'build.py', HERE / 'build.json')
    run(COMMON / 'verify.py', HERE / 'build.json')
    run(HERE / 'test_core_hook_install.py')
    run(HERE / 'test_astra_ui_unicorn.py')
    run(HERE / 'test_native_suite_unicorn.py')
    run(HERE / 'measure_astra_draw.py')
    run(HERE / 'render_previews.py')
    mod = HERE / 'build/AstraUI.mod'
    check_pack_contract(mod)
    if args.stage:
        shutil.copy2(mod, PACK / 'components' / mod.name)
        run(PACK / 'build_custom_pack.py', cwd=PACK)
        run(PACK / 'verify_mods_testing.py', cwd=PACK)
    print('PASS offline AstraUI verification' + (' and staging' if args.stage else ''), flush=True)


if __name__ == '__main__':
    main()
