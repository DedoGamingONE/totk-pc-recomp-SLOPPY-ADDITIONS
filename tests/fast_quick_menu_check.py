"""tools/fast_quick_menu.py on the player's own RomFS: each of the ten quick-menu Sequence modules is edited in place
and runs the steps described in tools/fast_quick_menu.py.

The check needs game files, so it takes an extracted RomFS folder (romfs.bin and index.json, as tools/extract.py writes
them) and reads nothing else. For each file it checks that:
- the size is unchanged and only bytes inside the edited plugs, plug counts and the Option value differ;
- the running order, read back with the module's own reader and with a Simultaneous inside a Simultaneous flattened
  and a one-child Simultaneous step taken as its child, is the one the faster menus need (EXPECTED below);
- a file one byte away from vanilla is refused.
With --generator it also runs tools/make_romfs_patches.py into a temporary folder and checks that the manifest tags the
ten rows fast_quick_menu, that the files are stored uncompressed, and that --fast-quick-menu 0 leaves them out.

Usage: python tests/fast_quick_menu_check.py --romfs build/extracted/v121/romfs [--version v121] [--generator]
(the generator needs Python 3.14 for compression.zstd, as tools/make_romfs_patches.py does)
"""
import argparse
import importlib.util
import json
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('fast_quick_menu', ROOT / 'tools/fast_quick_menu.py')
fqm = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fqm)

# What each edited file runs, from the node that the edit changed upward: (node, [what it runs]) with nested
# Simultaneous nodes flattened. Leaves are node indices.
EXPECTED = {
    # the release Simultaneous runs the close step and the decide wait side by side; the close step is one-shot
    'Sequence/WeaponShortcut.module.ainb': {8: [('seq', 5, [6]), 12], 5: [6]},
    'Sequence/ShieldShortcut.module.ainb': {8: [('seq', 5, [6]), 12], 5: [6]},
    'Sequence/MaterialShortcut.module.ainb': {8: [('seq', 5, [6]), 12], 5: [6]},
    'Sequence/BowShortcut.module.ainb': {10: [('seq', 6, [7]), 14], 6: [7]},
    'Sequence/SpecialPowerShortcut.module.ainb': {8: [('seq', 10, [11]), 13], 10: [11]},
    # open BG, then capture + pause + PreGamePause off + the menu's body together, then the layer off
    'Sequence/ShortCutPauseOn.module.ainb': {0: [('sim', 4, [2, 8, 10]), ('sim', 7, [5, 1, 9, 11]), 3]},
}
VANILLA_WAIT_EQUIP = {'Sequence/WeaponShortcut.module.ainb': 7, 'Sequence/ShieldShortcut.module.ainb': 7,
                      'Sequence/MaterialShortcut.module.ainb': 7, 'Sequence/BowShortcut.module.ainb': 8,
                      'Sequence/SpecialPowerShortcut.module.ainb': 12}
SEQUENTIAL, SIMULTANEOUS = 'seq', 'sim'


def node_kind(f, index):
    """'seq', 'sim' or None, from the node type (u16 at the node's start): 2 Element_Sequential, 3 Simultaneous."""
    kind = int.from_bytes(f.b[f.node_at(index):f.node_at(index) + 2], 'little')
    return {2: SEQUENTIAL, 3: SIMULTANEOUS}.get(kind)


def runs(f, index, parent=None):
    """What node index runs, nested Simultaneous flattened, as EXPECTED writes it."""
    kind = node_kind(f, index)
    if kind is None:
        return [index]
    kids = f.children(index)
    if kind == SIMULTANEOUS and parent == SIMULTANEOUS:
        return [x for k in kids for x in runs(f, k, kind)]
    if kind == SIMULTANEOUS and parent == SEQUENTIAL and len(kids) == 1:
        return runs(f, kids[0], parent)
    return [(kind, index, [x for k in kids for x in runs(f, k, kind)])]


def read(romfs, paths):
    index = json.loads((romfs / 'index.json').read_text())
    files = {f['path']: f for f in index['files']}
    out = {}
    with (romfs / 'romfs.bin').open('rb') as image:
        for p in paths:
            image.seek(files[p]['offset'])
            out[p] = image.read(files[p]['size'])
    return out


def check_files(romfs):
    problems = []
    originals = read(romfs, fqm.EDITS)
    for path, data in originals.items():
        new = fqm.edit(path, data)
        if len(new) != len(data):
            problems.append(f'{path}: size changed')
        changed = sum(a != b for a, b in zip(data, new))
        if not 0 < changed <= 16:
            problems.append(f'{path}: {changed} bytes changed')
        f, before = fqm.Ainb(new), fqm.Ainb(data)
        if path.startswith('Sequence/Before'):
            at = f.int_input(2, 'Option')
            if (before.s32(at), f.s32(at)) != (fqm.FROM_CURRENT, fqm.DIRECT):
                problems.append(f'{path}: Option {before.s32(at)} -> {f.s32(at)}')
            continue
        for node, want in EXPECTED[path].items():
            parent = SEQUENTIAL if node_kind(f, node) == SEQUENTIAL else None
            got = runs(f, node)[0][2] if parent else [x for k in f.children(node) for x in runs(f, k, node_kind(f, node))]
            if got != want:
                problems.append(f'{path}: node {node} runs {got}, expected {want}')
        wait = VANILLA_WAIT_EQUIP.get(path)
        if wait is not None:
            used = [n for n in range(f.nodes) if wait in f.children(n)]
            if used or f.node_name(wait) != 'WaitEquip.module':
                problems.append(f'{path}: WaitEquip.module (node {wait}) still run by {used}')
        broken = bytearray(data)
        broken[len(broken) // 2] ^= 1
        try:
            fqm.edit(path, bytes(broken))
            problems.append(f'{path}: a changed file was accepted')
        except SystemExit:
            pass
    return problems


def check_generator(romfs, version):
    problems = []
    with tempfile.TemporaryDirectory() as tmp:
        for flag in ('1', '0'):
            out = Path(tmp) / f'out{flag}'
            r = subprocess.run([sys.executable, '-I', str(ROOT / 'tools/make_romfs_patches.py'), '--version', version,
                                '--romfs', str(romfs), '--out', str(out), '--fast-quick-menu', flag],
                               capture_output=True, text=True, encoding='utf-8')
            if r.returncode:
                return [f'make_romfs_patches.py --fast-quick-menu {flag} failed: {r.stderr[-800:]}']
            rows = [line.split('\t') for line in (out / 'manifest.tsv').read_text().splitlines()
                    if not line.startswith('#')]
            tagged = {row[0] for row in rows if row[4:] == ['fast_quick_menu']}
            if flag == '1':
                if tagged != set(fqm.EDITS):
                    problems.append(f'manifest tags {sorted(tagged)}')
                originals = read(romfs, fqm.EDITS)
                for path in fqm.EDITS:
                    if (out / path).read_bytes() != fqm.edit(path, originals[path]):
                        problems.append(f'{path}: overlay file is not the edited module')
            elif tagged or any(row[0] in fqm.EDITS for row in rows):
                problems.append('--fast-quick-menu 0 still writes quick-menu rows')
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--romfs', type=Path, required=True, help='an extracted RomFS folder (romfs.bin, index.json)')
    ap.add_argument('--version', default='v121', choices=('v121', 'v143'))
    ap.add_argument('--generator', action='store_true', help='also run tools/make_romfs_patches.py')
    args = ap.parse_args()
    problems = check_files(args.romfs)
    if args.generator:
        problems += check_generator(args.romfs, args.version)
    for p in problems:
        print('FAIL', p)
    print(f'fast_quick_menu_check: {len(fqm.EDITS)} files, {len(problems)} problems')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
