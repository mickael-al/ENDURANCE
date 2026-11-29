#!/usr/bin/env python3
"""Compile bounded collision-demand math with normal and engine fast-math flags."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix='terrain-collision-demand-') as temporary:
    for flags in ([], ['-ffast-math']):
        binary = Path(temporary) / ('demand-fast' if flags else 'demand')
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-O2', *flags,
                        '-I', str(root / 'ANTAGONIZ/Header/Miscellaneous'),
                        '-I', str(root / 'ThirdParty/glm'),
                        str(root / 'Tests/Terrain/check_collision_demand.cpp'), '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
