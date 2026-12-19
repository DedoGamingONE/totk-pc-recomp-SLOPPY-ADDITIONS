"""Build tests/scenery_check.c with runtime/scenery.c and run it on the player's decoded environment packs.

The packs come from the player's game with the zstd frame removed (for example by `tkvsc export --decompress`) and stay
under build/; none is in the repository:
  Pack/EnvPalette.pack.zs, Pack/CavePalette.pack.zs, Pack/Bootup.Nin_NX_NVN.pack.zs, Pack/Actor/Player.pack.zs
Each pack is run with every setting that touches it moved off 100; each run must change values, and only the bytes of
the changed values (tests/scenery_check.c). The patched packs are written next to the inputs as <name>.scenery, for
a decoded diff against the original.

Sky biomes runs too when the decoded area maps lie next to the Bootup pack as Sky.beco and Ground.beco
(Ecosystem/FieldMapArea/*.beco.zs with the zstd frame removed); the rebuilt pack is written as <name>.sky.

Usage: scenery_check.py PACK [...]
"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests' / 'diff'))
from common import MSYS_BIN, compiler  # noqa: E402

# The settings to try on each pack, by the pack's file name.
RUNS = {
    'EnvPalette': ['bloom=0', 'bloom=200', 'day_light=150', 'night_light=30'],
    'CavePalette': ['cave_fog=0', 'cave_fog=200', 'cave_light=40', 'bloom=0'],
    'Bootup': ['cloud_density=200', 'cloud_opacity=0', 'cloud_size=200', 'cloud_speed=300', 'cloud_high=1',
               'sky_fog=200', 'indoor_fog=0', 'bloom=0'],
    'Player': ['glow=200', 'glow_reach=200', 'glow=50,glow_reach=300'],
}


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    work = ROOT / 'build' / 'test' / 'scenery'
    work.mkdir(parents=True, exist_ok=True)
    exe = work / ('scenery_check.exe' if os.name == 'nt' else 'scenery_check')
    env = dict(os.environ)
    if os.name == 'nt' and MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    subprocess.check_call([compiler(), '-O1', '-Wall', '-Wextra', '-DSCENERY_NO_RUNTIME', '-I', str(ROOT / 'runtime'),
                           str(ROOT / 'tests' / 'scenery_check.c'), str(ROOT / 'runtime' / 'scenery.c'), '-o',
                           str(exe)], env=env)
    bad = 0
    for path in map(Path, sys.argv[1:]):
        runs = next((r for key, r in RUNS.items() if path.name.startswith(key)), None)
        if runs is None:
            print(f'{path.name}: not an environment pack this check knows')
            bad += 1
            continue
        for spec in runs:
            r = subprocess.run([str(exe), str(path), str(path) + '.scenery', spec], env=env, capture_output=True,
                               text=True)
            last = (r.stdout.strip().splitlines() or [r.stderr.strip()])[-1]
            print(f'{path.name} {spec}: {last}' + ('' if r.returncode == 0 else '  FAILED'))
            bad += r.returncode != 0
        maps = [path.parent / 'Sky.beco', path.parent / 'Ground.beco']
        if path.name.startswith('Bootup') and all(m.exists() for m in maps):
            r = subprocess.run([str(exe), '--sky-biomes', str(path), *map(str, maps), str(path) + '.sky'], env=env,
                               capture_output=True, text=True)
            last = (r.stdout.strip().splitlines() or [r.stderr.strip()])[-1]
            print(f'{path.name} sky_biomes=1: {last}' + ('' if r.returncode == 0 else '  FAILED'))
            bad += r.returncode != 0
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
