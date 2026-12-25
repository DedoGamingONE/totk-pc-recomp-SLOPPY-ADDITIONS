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


def compiler(args, layer, out):
    return [args.cc, *shlex.split(args.cflags), '-O2', '-march=x86-64-v3', '-Wall', '-I', str(layer.parent), '-I', str(layer),
            '-I', str(ROOT / 'runtime'), '-I', str(out), *(['-D_WIN32_WINNT=0x0A00'] if WIN else [])]


def call(cmd, what):
    r = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
    if r.returncode:
        raise SystemExit(f'cannot build {what}:\n{r.stderr[-3000:]}')


def compile_all(args, layer, files, out):
    """{source stem: object} of files, compiled against the headers in layer."""
    out.mkdir(exist_ok=True)
    (out / 'SDL3').mkdir(exist_ok=True)
    (out / 'SDL3/SDL_clipboard.h').write_text(STUB_H, encoding='utf-8')
    (out / 'stub.c').write_text('' if WIN else STUB, encoding='utf-8')
    objects = {p.stem: out / (p.stem + '.o') for p in files}
    with ThreadPoolExecutor(min(args.jobs, 6)) as pool:
        list(pool.map(lambda p: call([*compiler(args, layer, out), '-c', str(p), '-o', str(objects[p.stem])], p.name), files))
    return objects


def link(args, name, objects, out):
    exe = out / (name + ('.exe' if WIN else ''))
    call([args.cc, *shlex.split(args.cflags), *map(str, objects.values()), '-o', str(exe), *LIBS], name)
    return exe


def test_source(name):
    return ROOT / f'tests/platform_{name}_test.c'


def run(exe, secs, only=None, limit=120):
    """(what happened, output): ok, failed, or hung."""
    try:
        r = subprocess.run([str(exe), str(secs), *([only] if only else [])], capture_output=True, text=True, errors='replace',
                           timeout=limit, cwd=exe.parent)
    except subprocess.TimeoutExpired as e:
        return 'hung', str(e.stdout or '')
    return ('ok' if r.returncode == 0 else 'hung' if r.returncode == 3 else f'failed ({r.returncode})'), r.stdout + r.stderr


def planted(args, top, objects, i, name, fault):
    what, file, old, new, part = fault
    folder = top / f'fault{i}'
    shutil.copytree(LAYER, folder / 'platform')
    path = folder / 'platform' / file
    text = path.read_text(encoding='utf-8')
    if text.count(old) != 1:
        return False, f'{name}: fault "{what}" fits {text.count(old)} places in {file}, not 1'
    path.write_text(text.replace(old, new), encoding='utf-8')
    # only what the fault touches is compiled again
    files = [path] if path.suffix == '.c' else [*layer_sources(folder / 'platform'), test_source(name)]
    changed = compile_all(args, folder / 'platform', files, folder)
    own = {k: v for k, v in objects.items() if not k.endswith('_test') or k == test_source(name).stem}
    exe = link(args, name, {**own, **changed}, folder)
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
    ap.add_argument('--jobs', type=int, default=6)
    args = ap.parse_args()
    names = [n for n in platform_faults.FAULTS if not args.only or n in args.only.split(',')]
    bad = 0
    with tempfile.TemporaryDirectory(prefix='totk-platform-', ignore_cleanup_errors=True) as tmp:
        top = Path(tmp)
        out = top / 'base'
        out.mkdir()
        (out / 'stub.c').write_text('', encoding='utf-8')
        objects = compile_all(args, LAYER, [*layer_sources(LAYER), out / 'stub.c', *map(test_source, names)], out)
        for name in names:   # one at a time: they load every processor
            exe = link(args, name, {k: v for k, v in objects.items() if not k.endswith('_test') or k == test_source(name).stem}, out)
            got, out = run(exe, args.secs)
            print(f'{name}: {got}', flush=True)
            if got != 'ok':
                print(out)
                bad += 1
        if not args.no_faults:
            system = 'win' if WIN else 'linux'
            todo = [(n, f) for n in names for f in platform_faults.spelled(platform_faults.FAULTS[n], system)]
            with ThreadPoolExecutor(args.jobs) as pool:
                for ok, line in pool.map(lambda x: planted(args, top, objects, x[0], *x[1]), enumerate(todo)):
                    print(('ok    ' if ok else 'FAIL  ') + line, flush=True)
                    bad += not ok
            print(f'{len(todo)} planted faults')
    print('platform test: ' + (f'{bad} problems' if bad else 'all passed'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
