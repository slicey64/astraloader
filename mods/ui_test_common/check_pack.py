#!/usr/bin/env python3
"""Validate each test mod in an isolated pack. Never invokes the camera runner."""
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile

SOURCE = Path(__file__).resolve().parents[2]
NAMES = ('ui_inval_test', 'ui_gate_test', 'keylog_test')
TEST_FILES = {'UiInvalTest.mod', 'UiGateTest.mod', 'KeyLogTest.mod'}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def hooks(data):
    count = struct.unpack_from('<I', data, 64)[0]
    assert count <= 8
    return {struct.unpack_from('<I', data, 68 + 40*i)[0] for i in range(count)}


def main():
    for name in NAMES:
        build = SOURCE / 'src' / name / 'build'
        mods = list(build.glob('*.mod'))
        assert len(mods) == 1, (name, mods)
        mod = mods[0]
        base_hooks = set()
        for existing in (SOURCE / 'components').glob('*.mod'):
            if existing.name not in TEST_FILES:
                base_hooks |= hooks(existing.read_bytes())
        assert not (hooks(mod.read_bytes()) & base_hooks), f'{name}: overlapping pack hook'
        with tempfile.TemporaryDirectory(prefix='a7iii-pack-check-') as temp:
            root = Path(temp)
            components = root / 'components'
            components.mkdir()
            for src in (SOURCE / 'components').iterdir():
                if src.name in TEST_FILES and src.name != mod.name:
                    continue
                if src.is_file() and (src.suffix == '.mod' or src.name in (
                    'guard', 'mlv2.req', 'core.bin', 'template_libJit.so', 'mlv2_ram_launch.sh'
                )):
                    shutil.copy2(src, components / src.name)
            shutil.copy2(mod, components / mod.name)
            for filename in ('build_custom_pack.py', 'run_a7m3_ram_test.py'):
                shutil.copy2(SOURCE / filename, root / filename)
            result = subprocess.run([sys.executable, str(root / 'build_custom_pack.py')],
                                    cwd=root, capture_output=True, text=True)
            if result.returncode:
                raise RuntimeError(result.stdout + result.stderr)
            manifest = json.loads((root / 'manifest.json').read_text())['files']
            tar = (root / 'MLV2.TAR').read_bytes()
            jit = (root / 'libJit.so').read_bytes()
            assert sha(tar) == manifest['MLV2.TAR']['sha256']
            assert sha(jit) == manifest['libJit.so']['sha256']
            template = (components / 'template_libJit.so').read_bytes()
            original = b'82b2264d9adc1a7ab8067df938d89836654e7b97ac408c509ff1d4f2d9aa48fe'
            assert template.count(original) == 1
            assert jit == template.replace(original, sha(tar).encode(), 1)
            with tarfile.open(root / 'MLV2.TAR') as archive:
                for member in archive.getmembers():
                    if member.name.endswith('.mod'):
                        data = archive.extractfile(member).read()
                        assert member.size % 4 == 0, member.name
                        assert data == (components / member.name).read_bytes(), member.name
                        assert sha(data) == manifest[member.name]['sha256'], member.name
                assert archive.extractfile(mod.name).read() == mod.read_bytes()
            print(f'PASS {mod.name}: isolated pack build, tar contents and paired digest verified')
            print(f'  MLV2.TAR {sha(tar)}  libJit.so {sha(jit)}')
    print('PASS fetch_mod_log.py registration is checked by tests/test_fetch_mod_log.py')


if __name__ == '__main__':
    main()
