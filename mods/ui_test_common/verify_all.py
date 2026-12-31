#!/usr/bin/env python3
"""Build and verify the standalone modules entirely offline."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
COMMON = 'source/src/ui_test_common'
MODULES = ('ui_inval_test', 'ui_gate_test', 'keylog_test')


def run(*args):
    cmd = [sys.executable, *args]
    print('+', ' '.join(cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def main():
    run('-m', 'pip', 'check')
    for name in MODULES:
        run(f'{COMMON}/build.py', f'source/src/{name}/build.json')
        run(f'{COMMON}/verify.py', f'source/src/{name}/build.json')
    run('source/src/ui_gate_test/check_gate_capstone.py')
    run('source/src/keylog_test/check_static.py')
    run('-u', 'source/src/ui_inval_test/test_ui_inval.py')
    run('-u', 'source/src/ui_gate_test/test_gate_unicorn.py')
    run('-u', 'source/src/keylog_test/test_keylog_unicorn.py')
    run('-m', 'unittest', 'discover', '-s', 'tests', '-v')
    run(f'{COMMON}/check_pack.py')
    print('PASS all offline checks', flush=True)


if __name__ == '__main__':
    main()
