#!/usr/bin/env python3
"""Compile and run the host-only fillRect enumeration in a temporary directory."""
from pathlib import Path
import os
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='astra-render-') as tmp:
    binary = Path(tmp) / 'measure'
    subprocess.run([os.environ.get('CC', 'clang'), '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                    str(HERE / 'measure_astra_draw.c'), str(HERE / 'astra_draw.c'),
                    str(HERE / 'astra_registry.c'), str(HERE / 'astra_menu.c'), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
