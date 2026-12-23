"""Build and run tests/heap_meter_check.c for both game versions: python tests/heap_meter_check.py [--clang <clang>]"""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--clang', default='C:/msys64/ucrt64/bin/clang.exe')
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as d:
        # heap_meter.c reads the game's globals at MOD_MAIN_BASE + offset: here a variable the test sets
        (Path(d) / 'layout.h').write_text('extern unsigned long long test_base;\n#define MOD_MAIN_BASE test_base\n')
        for version in (121, 143):
            exe = Path(d) / f'check{version}.exe'
            subprocess.run([a.clang, '-std=gnu17', '-O1', '-Wall', '-Wno-unused-function', f'-DTEST_VERSION={version}',
                            f'-I{d}', f'-I{ROOT / "runtime"}', str(ROOT / 'tests' / 'heap_meter_check.c'), '-o', str(exe)],
                           check=True)
            subprocess.run([str(exe)], check=True, timeout=30)
            print(version, 'passed')


if __name__ == '__main__':
    main()
