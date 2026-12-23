"""Remove the reddish bands a 4K texture pack has in its ground colours (romfs/TexToGo/MaterialAlb.txtg).

MaterialAlb.txtg holds every ground tile of the game (snow, sand, rock, grass) as one layer each. The HDPacks 4K pack's
upscaled copy has a faint band along one edge of nearly every layer, a few levels short of green. A tile repeats every
few metres, so the bands join into long parallel reddish lines across open ground, clearest on snow. The game's own
file has none.

The game's own file is the reference: a layer's average colour offset to it, row by row and then column by column, is
taken out of the pack's layer. A band is such an offset; the detail the pack added is not, and neither is an even
colour change of the whole layer, which stays (the median offset is left in). The smaller mip levels are made again
from the corrected image, and every surface is encoded in the pack's own ASTC block size.

A file is corrected only when it carries the bands (is_banded): another mod's ground keeps its look.

    python tools/ground_bands.py --romfs <install folder>/romfs --file <pack>/romfs/TexToGo/MaterialAlb.txtg --out <file>

Exit code 0: written. 3: this file needs no correction, nothing written. Anything else: failed, nothing written.
"""
from __future__ import annotations

import argparse
import json
import os
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import txtg  # noqa: E402

GAME_FILE = 'TexToGo/MaterialAlb.txtg'
NOT_BANDED = 3
CHECK_SIDE = 256       # the mip level the bands are looked for in: small enough to be quick, a band is still 38 rows
BAND_SHARE = 0.15      # the band's part of the tile's height
BAND_LEVELS = 1.5      # red minus green against the rest of the tile; the pack has 4.7 (median), the game's file is 0
ZSTD_LEVEL = 6


def game_file(romfs: Path, path: str) -> bytes:
    """A file of the extracted game (romfs.bin and its index.json)."""
    for entry in json.loads((romfs / 'index.json').read_text(encoding='utf-8'))['files']:
        if entry['path'] == path:
            with open(romfs / 'romfs.bin', 'rb') as f:
                f.seek(entry['offset'])
                return f.read(entry['size'])
    raise ValueError(f'the game files have no {path}')


def enlarge(img: np.ndarray, side: int) -> np.ndarray:
    k = side // img.shape[0]
    return img.repeat(k, 0).repeat(k, 1) if k > 1 else img


def halve(img: np.ndarray) -> np.ndarray:
    h, w = img.shape[:2]
    return img.reshape(max(1, h // 2), min(h, 2), max(1, w // 2), min(w, 2), -1).mean((1, 3))


def band_level(img: np.ndarray, ref: np.ndarray) -> float:
    """How much redder (red minus green, in levels) the top of img is than the rest of it, both against ref."""
    d = img[..., :3].astype(np.float32).mean(1) - ref[..., :3].astype(np.float32).mean(1)
    rg = d[:, 0] - d[:, 1]
    return float(rg[:max(1, round(len(rg) * BAND_SHARE))].mean() - np.median(rg))


def is_banded(levels: list[float]) -> bool:
    return sum(v > BAND_LEVELS for v in levels) * 2 >= len(levels) > 0


def correct(img: np.ndarray, ref: np.ndarray) -> np.ndarray:
    """img (h, w, 4) as float32 with its row and column colour offsets to ref taken out; alpha stays."""
    out = img.astype(np.float32)
    ref = ref[..., :3].astype(np.float32)
    for axis in (1, 0):
        d = (out[..., :3] - ref).mean(axis)
        d -= np.median(d, 0)
        out[..., :3] -= d[:, None] if axis == 1 else d[None]
    return np.clip(out, 0, 255)


def comparable(pack: txtg.Txtg, game: txtg.Txtg) -> str | None:
    """Why the two files cannot be compared layer by layer, or None."""
    if pack.kind[0] != 'astc' or game.kind[0] != 'astc':
        return 'not an ASTC texture'
    if pack.layers != game.layers:
        return f'{pack.layers} layers, the game has {game.layers}'
    if pack.width != pack.height or game.width != game.height or pack.width % game.width:
        return f'{pack.width}x{pack.height} is no whole multiple of the game\'s {game.width}x{game.height}'
    return None


def run(game: txtg.Txtg, pack: txtg.Txtg, astcenc: str, jobs: int, say=print) -> bool:
    """Correct pack in place. False when it needs none."""
    why = comparable(pack, game)
    if why:
        say(f'ground_bands: left as it is: {why}')
        return False
    surfaces = {(s.layer, s.mip): s for s in pack.surfaces}
    blk = pack.kind[1]
    # Two threads an encoder: a layer's large image is mostly encoding, the rest of its work is one thread.
    workers = max(1, jobs // 2)

    def image(t, layer, mip):
        w, h = t.mip_size(mip)
        return txtg.astc_decode(t.blocks(layer, mip), w, h, t.kind[1], srgb=False, astcenc=astcenc, threads=2)

    def level(t, side):   # the mip level of t whose side is at least side, the smallest such
        m = 0
        while m + 1 < t.mips and t.mip_size(m + 1)[0] >= side:
            m += 1
        return m

    side = min(CHECK_SIDE, game.width)
    pm, gm = level(pack, side), level(game, side)

    def check(layer):
        p, g = image(pack, layer, pm), image(game, layer, gm)
        side = max(len(p), len(g))
        return band_level(enlarge(p, side), enlarge(g, side))

    def fix(layer):
        a = correct(image(pack, layer, 0), enlarge(image(game, layer, 0), pack.width))
        for mip in range(pack.mips):
            w, h = pack.mip_size(mip)
            data = txtg.astc_encode(np.rint(a).astype(np.uint8), blk, srgb=False,
                                    quality='-fast' if mip < 2 else '-medium', astcenc=astcenc, threads=2)
            surfaces[layer, mip].swizzled = txtg.swizzle(data, w, h, pack.height, blk)
            if mip + 1 < pack.mips:
                a = halve(a)

    with ThreadPoolExecutor(workers) as pool:
        levels = list(pool.map(check, range(pack.layers)))
        say(f'ground_bands: {sum(v > BAND_LEVELS for v in levels)} of {len(levels)} ground tiles have the band '
            f'(median {np.median(levels):.2f} levels)')
        if not is_banded(levels):
            return False
        for done, _ in enumerate(pool.map(fix, range(pack.layers)), 1):
            if done % 20 == 0 or done == pack.layers:
                say(f'ground_bands: {done} of {pack.layers} tiles corrected')
    return True


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--romfs', type=Path, required=True, help="the install folder's romfs (romfs.bin, index.json)")
    ap.add_argument('--file', type=Path, required=True, help="the pack's MaterialAlb.txtg")
    ap.add_argument('--out', type=Path, required=True, help='the corrected file to write')
    ap.add_argument('--astcenc')
    ap.add_argument('--jobs', type=int, default=min(12, os.cpu_count() or 2))
    a = ap.parse_args(argv)
    game, pack = txtg.Txtg.parse(game_file(a.romfs, GAME_FILE)), txtg.Txtg.parse(a.file.read_bytes())
    if not run(game, pack, txtg.find_astcenc(a.astcenc), a.jobs, lambda s: print(s, flush=True)):
        return NOT_BANDED
    a.out.parent.mkdir(parents=True, exist_ok=True)
    part = a.out.with_name(a.out.name + '.part')
    part.write_bytes(pack.serialize(ZSTD_LEVEL))
    os.replace(part, a.out)
    print(f'ground_bands: wrote {a.out} ({a.out.stat().st_size} bytes)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
