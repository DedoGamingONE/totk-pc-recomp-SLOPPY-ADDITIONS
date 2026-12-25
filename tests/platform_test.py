"""Stress tests of the platform layer (runtime/platform) and proof that they notice faults.

    python tests/platform_test.py --cc clang [--secs 0.5] [--only sync,thread] [--no-faults] [--cflags "..."]

Builds each tests/platform_<name>_test.c with the layer's sources of this system and runs it. Then every planted fault
(tests/platform_faults.py) goes into a private copy of the sources, one at a time, and the test has to fail or hang on
it; a fault nobody notices fails this check. Exit 1 when anything is wrong.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

import platform_faults

ROOT = Path(__file__).resolve().parents[1]
LAYER = ROOT / 'runtime/platform'
WIN = os.name == 'nt'
LIBS = (['-lbcrypt', '-lpsapi', '-luser32', '-lwinmm', '-lole32', '-lshell32', '-luuid', '-ladvapi32'] if WIN
        else ['-lpthread', '-ldl', '-lm'])
# What the Linux files call outside the layer: SDL's clipboard and the settings.
STUB = 'int SDL_SetClipboardText(const char *t) { return t != 0; }\nint cfg_bool(const char *n) { return n != 0; }\n'
STUB_H = 'int SDL_SetClipboardText(const char *text);\n'


def layer_sources(folder):
    """The layer's sources of this system in folder."""
    other = ('_linux', 'linux') if WIN else ('_win', 'win32')
    return sorted(p for p in folder.glob('*.c') if not p.stem.endswith(other))


def build(args, name, layer, out, optimise='-O2'):
    exe = out / (name + ('.exe' if WIN else ''))
    stub = out / 'stub.c'
    stub.write_text('' if WIN else STUB, encoding='utf-8')
    (out / 'SDL3').mkdir(exist_ok=True)
    (out / 'SDL3/SDL_clipboard.h').write_text(STUB_H, encoding='utf-8')
    cmd = [args.cc, *shlex.split(args.cflags), optimise, '-march=x86-64-v3', '-Wall', '-I', str(layer.parent), '-I', str(layer),
           '-I', str(ROOT / 'runtime'), '-I', str(out), *(['-D_WIN32_WINNT=0x0A00'] if WIN else ['-D_GNU_SOURCE']),
           str(ROOT / f'tests/platform_{name}_test.c'), *map(str, layer_sources(layer)), str(stub), '-o', str(exe), *LIBS]
    r = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
    if r.returncode:
        sys.exit(f'cannot build {name} from {layer}:\n{r.stderr[-3000:]}')
    return exe


def run(exe, secs, only=None, limit=120):
    """(what happened, output): ok, failed, or hung."""
    try:
        r = subprocess.run([str(exe), str(secs), *([only] if only else [])], capture_output=True, text=True, errors='replace',
                           timeout=limit, cwd=exe.parent)
    except subprocess.TimeoutExpired as e:
        return 'hung', str(e.stdout or '')
    return ('ok' if r.returncode == 0 else 'hung' if r.returncode == 3 else f'failed ({r.returncode})'), r.stdout + r.stderr


def planted(args, top, i, name, fault):
    what, file, old, new, part = fault
    folder = top / f'fault{i}'
    shutil.copytree(LAYER, folder / 'platform')
    path = folder / 'platform' / file
    text = path.read_text(encoding='utf-8')
    if text.count(old) != 1:
        return False, f'{name}: fault "{what}" fits {text.count(old)} places in {file}, not 1'
    path.write_text(text.replace(old, new), encoding='utf-8')
    exe = build(args, name, folder / 'platform', folder)
    for _ in range(3):   # a rare interleaving gets three chances
        got, out = run(exe, args.secs, part, 40)
        if got != 'ok':
            line = next((l for l in out.splitlines() if l.startswith(('FAIL', 'HANG'))), got)
            shutil.rmtree(folder, ignore_errors=True)
            return True, f'{name}: "{what}" noticed: {line[:110]}'
    return False, f'{name}: "{what}" in {file} was NOT noticed'


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    ap.add_argument('--cflags', default='', help='more compiler arguments (a sysroot)')
    ap.add_argument('--secs', type=float, default=0.5, help='length of each stress part')
    ap.add_argument('--only', default='')
    ap.add_argument('--no-faults', action='store_true')
    ap.add_argument('--jobs', type=int, default=4)
    args = ap.parse_args()
    names = [n for n in platform_faults.FAULTS if not args.only or n in args.only.split(',')]
    bad = 0
    with tempfile.TemporaryDirectory(prefix='totk-platform-', ignore_cleanup_errors=True) as tmp:
        top = Path(tmp)
        for name in names:   # one at a time: they load every processor
            exe = build(args, name, LAYER, top)
            got, out = run(exe, args.secs)
            print(f'{name}: {got}', flush=True)
            if got != 'ok':
                print(out)
                bad += 1
        if not args.no_faults:
            system = 'win' if WIN else 'linux'
            todo = [(n, f[1:]) for n in names for f in platform_faults.FAULTS[n] if f[0] in ('both', system)]
            with ThreadPoolExecutor(args.jobs) as pool:
                for ok, line in pool.map(lambda x: planted(args, top, x[0], *x[1]), enumerate(todo)):
                    print(('ok    ' if ok else 'FAIL  ') + line, flush=True)
                    bad += not ok
            print(f'{len(todo)} planted faults')
    print('platform test: ' + (f'{bad} problems' if bad else 'all passed'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
