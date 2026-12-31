#!/usr/bin/env python3
"""Rebuild, verify, stage and pack the standalone tests without camera access."""
from pathlib import Path
import subprocess
import sys

SOURCE = Path(__file__).resolve().parents[2]
COMMON = SOURCE / 'src' / 'ui_test_common'
TESTS = (('ui_inval_test', 'UiInvalTest.mod'), ('ui_gate_test', 'UiGateTest.mod'),
         ('keylog_test', 'KeyLogTest.mod'))


def run(*args):
    subprocess.run([sys.executable, *map(str, args)], cwd=SOURCE, check=True)


def main():
    # Finish every build and verification before changing components.
    for directory, _ in TESTS:
        config = SOURCE / 'src' / directory / 'build.json'
        run(COMMON / 'build.py', config)
        run(COMMON / 'verify.py', config)
    run(SOURCE / 'tools' / 'stage_mods.py',
        *(SOURCE / 'src' / directory / 'build' / filename for directory, filename in TESTS))


if __name__ == '__main__':
    main()
