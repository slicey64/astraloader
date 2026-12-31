#!/usr/bin/env python3
"""Verify generated variants, their pinned runners and their paired digests offline."""
import hashlib
import importlib.util
import json
from pathlib import Path
import tarfile

SOURCE = Path(__file__).resolve().parents[2]
TESTS = ('UiInvalTest', 'UiGateTest', 'KeyLogTest')


def load_runner(path):
    spec = importlib.util.spec_from_file_location('variant_runner', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    template = (SOURCE / 'components/template_libJit.so').read_bytes()
    original = b'82b2264d9adc1a7ab8067df938d89836654e7b97ac408c509ff1d4f2d9aa48fe'
    assert template.count(original) == 1
    for name in TESTS:
        root = SOURCE / 'experimental/standalone_tests' / name
        manifest = json.loads((root / 'manifest.json').read_text())['files']
        runner = load_runner(root / 'run_a7m3_ram_test.py')
        runner.verify_bundle(root)
        tar = (root / 'MLV2.TAR').read_bytes()
        jit = (root / 'libJit.so').read_bytes()
        assert jit == template.replace(original, hashlib.sha256(tar).hexdigest().encode(), 1)
        with tarfile.open(root / 'MLV2.TAR') as archive:
            mods = {m.name for m in archive.getmembers() if m.name.endswith('.mod')}
            assert mods & {t + '.mod' for t in TESTS} == {name + '.mod'}
            assert mods == {p.name for p in (SOURCE / 'components').glob('*.mod')
                            if p.stem not in TESTS or p.stem == name}
            for mod in mods:
                data = archive.extractfile(mod).read()
                assert len(data) % 4 == 0 and data == (SOURCE / 'components' / mod).read_bytes()
                assert hashlib.sha256(data).hexdigest() == manifest[mod]['sha256']
        print(f'PASS {name}: contents, exclusive test selection, runner pins and libJit digest')


if __name__ == '__main__':
    main()
