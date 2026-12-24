"""Build and run tests/heap_guard_check.c: python tests/heap_guard_check.py [--clang <clang>]"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--clang', default='C:/msys64/ucrt64/bin/clang.exe')
    a = ap.parse_args()
    env = {k: v for k, v in os.environ.items() if not k.startswith('TOTK_')}
    with tempfile.TemporaryDirectory() as d:
        exe = Path(d) / 'check.exe'
        subprocess.run([a.clang, '-std=gnu17', '-O1', '-Wall', '-Wno-deprecated-declarations', f'-I{ROOT / "runtime"}',
                        str(ROOT / 'tests' / 'heap_guard_check.c'), str(ROOT / 'runtime' / 'heap_guard.c'), '-o', str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True, timeout=30, env=env)
        subprocess.run([str(exe), 'off'], check=True, timeout=30, env={**env, 'TOTK_TEX_HEAP_GUARD': '0'})
        subprocess.run([str(exe), 'off'], check=True, timeout=30,
                       env={**env, 'TOTK_TEST_MEM_ROOM': '200000,65536'})   # a pretended large PC: nothing cut
    print('heap guard: passed')


if __name__ == '__main__':
    main()
