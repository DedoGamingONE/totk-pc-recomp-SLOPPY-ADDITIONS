"""The teleport page's list of places without the game: python tests/teleport_check.py [--cc clang]

Reads a hand-written teleports.txt, adds, renames and deletes places, and reads the written file back.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default='clang')
    cc = ap.parse_args().cc
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / 'teleport_check.exe'
        subprocess.run([cc, '-Wall', '-O1', '-DTELEPORT_TEST', '-I', str(ROOT / 'runtime'), '-o', str(exe),
                        str(ROOT / 'tests' / 'teleport_check.c'), '-lm'], check=True)
        subprocess.run([str(exe)], cwd=tmp, check=True)


if __name__ == '__main__':
    main()
