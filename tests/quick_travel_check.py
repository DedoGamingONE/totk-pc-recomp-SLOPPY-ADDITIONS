"""Build tests/quick_travel_check.c with runtime/quick_travel.c and run it on fast travel event files.

The files come from the player's game: Event/EventFlow/DmF_SY_WarpIn.110.bfevfl.zs and DmF_SY_WarpOut.bfevfl.zs with the
zstd compression removed (for example `tkvsc export <path> --decompress`). They stay under build/; none is in the
repository. A mod's copies can be checked the same way.

Usage: quick_travel_check.py [--cc CLANG] [--sanitize] FILE.bfevfl [...]
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests' / 'diff'))
from common import MSYS_BIN, compiler  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc')
    ap.add_argument('--sanitize', action='store_true', help='build with the address and undefined behaviour sanitizers')
    ap.add_argument('files', nargs='+')
    a = ap.parse_args()
    work = ROOT / 'build' / 'test' / 'quick_travel'
    work.mkdir(parents=True, exist_ok=True)
    exe = work / ('quick_travel_check.exe' if os.name == 'nt' else 'quick_travel_check')
    env = dict(os.environ)
    if os.name == 'nt' and MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    subprocess.check_call([a.cc or compiler(), '-O1', '-g', '-Wall', '-Wextra',
                           *(['-fsanitize=address,undefined', '-fno-sanitize-recover=all'] if a.sanitize else []), '-DQUICK_TRAVEL_NO_RUNTIME', '-I', str(ROOT / 'runtime'),
                           str(ROOT / 'tests' / 'quick_travel_check.c'), str(ROOT / 'runtime' / 'quick_travel.c'),
                           '-lm', '-o', str(exe)], env=env)
    return subprocess.run([str(exe), *a.files], env=env).returncode


if __name__ == '__main__':
    sys.exit(main())
