"""Material maps for Zelda's ZGW skin: how glossy each part of her skin is, and which parts are thin.

The renderer's material layer (runtime/vk_matlayer.c) takes a map per texture: red is the material kind (6 skin, 7 thin
skin: light passes through it when the sun is behind it), green the skin's roughness from 0.73 (0) to 0.34 (255), and
blue 255 to say that green is in these fine steps (runtime/vk_matlayer.h, fine skin), laid out like the texture. This tool draws the two maps for ZGW's skin, face
(ZeldaV3_Head_Alb.*) and body (ZeldaV3_RaulSkin_Alb.*), and a list naming the content id of each skin tone's texture, so
one map serves every tone but the first (runtime/matl_list.c, map lists; ids() says why not .0):

- face: gloss by region, on one scale with the body (skin 12.5): the forehead, nose and lips oilier and the lips
  moistest, the cheeks and ears a little matte. Thin: the ears and the wings of the nose.
- body: gloss by region on the same scale, the skin's own smoothness (ZeldaV3_RaulSkin_Spm) added as fine detail only,
  the nails glossy (22). Thin: the hands, for the fingers.

The areas blend into each other over her surface, not over the texture: the texture is cut into islands (her forehead and
her brow are two), and a blend inside each island leaves a step where they meet, which the sun draws as a line across the
forehead. So every texel gets its place on her body from the player's own ZGW models, the areas are blurred in space
(surface(), Volume), and both sides of a cut read the same value. Without the models the blend stays in the texture.

The regions are polygons on a 1024 grid over ZGW's UV layout, drawn for this port (the region masks of the Zelda look
work, chosen in game with the user); no ZGW pixels are stored here. The body detail comes from the player's own
ZeldaV3_RaulSkin_Spm. The ids come from the textures the maps are for (tools/matl_index.py), so the maps apply only
while those textures are loaded.

    python tools/zgw_matmaps.py --tex <the patch's romfs/TexToGo> [--tex <ZGW's romfs/TexToGo>] --out <folder>
    (writes zgw-face.tga, zgw-body.tga and zgw-skin.maps)

tools/zgw_skin.py calls make() for the patch it writes, into the patch's material-maps/.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import imgops  # noqa: E402
import matl_index  # noqa: E402
import txtg  # noqa: E402
import zgw_face  # noqa: E402

N = 1024
SKIN, THIN = 6, 7
BASE = 12.5   # the skin's gloss away from the regions (roughness 0.62)
# Gloss per region. Face: 20 forehead, 40 nose, 60 cheeks, 80 upper lip, 100 lower lip, 120 chin, 140 around the eyes,
# 160 under the eyes, 180 ears, 200 neck. Body: 20 collarbones, 40 chest, 60 nipples, 80 belly, 100 back,
# 120 shoulders, 140 arms, 160 hands, 180 legs, 200 feet, 220 buttocks.
FACE_GLOSS = {20: 14.0, 40: 14.5, 60: 11.5, 80: 17.0, 100: 18.0, 120: 13.0, 140: 12.5, 160: 12.0, 180: 11.5,
              200: 12.5}
BODY_GLOSS = {20: 13.5, 40: 13.0, 60: 14.5, 80: 12.5, 100: 12.5, 120: 13.0, 140: 12.0, 160: 12.0, 180: 12.0,
              200: 11.5, 220: 13.0}
# How soft the borders are: (areas, blur in metres on her skin, blur in texels without the models). The first entry, ()
# for every area not named later, is the ground; each later one lies over it with its own softness. The lips and the
# nipples have a real edge, the nose keeps its shape, everything else runs into its neighbour.
FACE_SOFT = [((), 0.008, 12.0), ((40,), 0.005, 8.0), ((80, 100), 0.0015, 4.0)]
BODY_SOFT = [((), 0.020, 12.0), ((60,), 0.0025, 2.0)]
FACE_MODELS = ('Armor_999.Armor_999_Head.bfres.mc',)   # the bare head
BODY_MODELS = ('Armor_DefaultNude.Armor_DefaultNude_RaulSkin_Upper.bfres.mc',
               'Armor_DefaultNude.Armor_DefaultNude_Lower.bfres.mc')
FACE_SHAPE, BODY_SHAPE = 'ZGW_Face', 'ZGW_Body_v'   # not ZGW_BodyNail*: hands and feet of a texture of their own
BODY_THIN = (160,)
NAILS = 22.0
FACE, BODY, SPM = 'ZeldaV3_Head_Alb', 'ZeldaV3_RaulSkin_Alb', 'ZeldaV3_RaulSkin_Spm'


def fill(polys: list[list[float]], n: int = N) -> np.ndarray:
    """The texels whose centres lie inside the polygons (even-odd: a polygon inside another cuts a hole)."""
    inside = np.zeros((n, n), bool)
    ys = np.arange(n) + 0.5
    for p in polys:
        pts = np.asarray(p, np.float64).reshape(-1, 2)
        x0, y0 = pts[:, 0], pts[:, 1]
        x1, y1 = np.roll(x0, -1), np.roll(y0, -1)
        cross = np.zeros((n, n + 1), np.int32)
        for ax, ay, bx, by in zip(x0, y0, x1, y1):
            if ay == by:
                continue
            lo, hi = min(ay, by), max(ay, by)
            rows = np.nonzero((ys >= lo) & (ys < hi))[0]
            if not len(rows):
                continue
            xs = ax + (ys[rows] - ay) * (bx - ax) / (by - ay)
            cols = np.clip(np.ceil(xs - 0.5), 0, n).astype(np.int64)
            np.add.at(cross, (rows, cols), 1)
        inside ^= (np.cumsum(cross, axis=1)[:, :n] & 1).astype(bool)
    return inside


class Surface:
    """Where the texture lies on her body: on, the texels a triangle covers; at[on], their places in metres; area[on], how
    much skin each one covers (a texel's share of its triangle)."""

    def __init__(self, on: np.ndarray, at: np.ndarray, area: np.ndarray):
        self.on, self.at, self.area = on, at, area


def surface(models: list[Path], shapes: str, n: int = N) -> Surface | None:
    """The Surface of the shapes named shapes* in models (every file must be there), or None."""
    on, at, area = np.zeros((n, n), bool), np.zeros((n, n, 3), np.float32), np.zeros((n, n), np.float32)
    try:
        for path in models:
            b = zgw_face.Bfres(zgw_face.mc_decompress(path.read_bytes()))
            for name, o in b.shapes():
                if name.startswith(shapes):
                    mesh = zgw_face.Face(b, o)
                    draw_places(mesh.v[:, mesh.col('_p0', 3)], mesh.v[:, mesh.col('_u0', 2)] * n, mesh.tris, on, at, area)
    except (OSError, ValueError, KeyError):
        return None
    # Her two halves share the face's texels and mirror each other everywhere, but a texel holds one place: fold them
    # onto one side, or an island drawn from her left would not meet its neighbour drawn from her right.
    at[..., 0] = np.abs(at[..., 0])
    return Surface(on, at, area) if on.any() else None


def draw_places(p: np.ndarray, uv: np.ndarray, tris: np.ndarray, on: np.ndarray, at: np.ndarray,
                area: np.ndarray) -> None:
    """Fill on, at and area from the triangles, drawn in the texture at the texels whose centres they hold."""
    n = on.shape[0]
    for ia, ib, ic in tris:
        a, b, c = uv[ia], uv[ib], uv[ic]
        det = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
        if abs(det) < 1e-9:
            continue
        x0, y0 = (max(int(np.ceil(min(a[k], b[k], c[k]) - 0.5)), 0) for k in (0, 1))
        x1, y1 = (min(int(np.floor(max(a[k], b[k], c[k]) - 0.5)), n - 1) for k in (0, 1))
        if x1 < x0 or y1 < y0:
            continue
        x, y = np.arange(x0, x1 + 1) + 0.5 - a[0], (np.arange(y0, y1 + 1) + 0.5 - a[1])[:, None]
        wb = (x * (c[1] - a[1]) - y * (c[0] - a[0])) / det
        wc = (y * (b[0] - a[0]) - x * (b[1] - a[1])) / det
        hit = (wb >= -1e-6) & (wc >= -1e-6) & (wb + wc <= 1 + 1e-6)
        if not hit.any():
            continue
        box = np.s_[y0:y1 + 1, x0:x1 + 1]
        on[box] |= hit
        at[box][hit] = p[ia] + wb[hit][:, None] * (p[ib] - p[ia]) + wc[hit][:, None] * (p[ic] - p[ia])
        area[box][hit] = np.linalg.norm(np.cross(p[ib] - p[ia], p[ic] - p[ia])) / abs(det)


class Volume:
    """A blur in space: values on her skin are dropped into a grid of cells, blurred there and read back at any place, so
    two texels at one place on her body read one value, whichever islands they are on. cell: 0.4 of the blur."""

    def __init__(self, places: np.ndarray, sigma: float):
        self.cell, self.pad = sigma * 0.4, 12
        self.low = places.min(0) - self.pad * self.cell
        self.dim = np.ceil((places.max(0) - self.low) / self.cell).astype(int) + self.pad + 1

    def corners(self, places: np.ndarray) -> list[tuple[np.ndarray, np.ndarray]]:
        """The eight cells around each place and their shares (trilinear); the places must lie inside the grid."""
        q = (places - self.low) / self.cell
        i = np.floor(q).astype(np.int64)
        f = (q - i).astype(np.float32)
        step = np.array([self.dim[1] * self.dim[2], self.dim[2], 1])
        base = i @ step
        out = []
        for k in range(8):
            o = [k & 1, k >> 1 & 1, k >> 2 & 1]
            out.append((base + int(np.dot(o, step)),
                        np.prod([f[:, a] if o[a] else 1 - f[:, a] for a in range(3)], axis=0)))
        return out

    def inside(self, places: np.ndarray) -> np.ndarray:
        q = (places - self.low) / self.cell
        return ((q >= 0) & (q < self.dim - 1)).all(1)

    def blurred(self, corners: list, values: np.ndarray) -> np.ndarray:
        """The grid with values dropped in at their corners and blurred."""
        size = int(self.dim.prod())
        g = sum(np.bincount(cell, values * share, size) for cell, share in corners)
        g = g.reshape(self.dim).astype(np.float32)
        k = np.exp(-(np.arange(9) * 0.4) ** 2 / 2)
        for axis in range(3):
            src = np.moveaxis(g, axis, 0)
            dst = src * k[0]
            for i in range(1, 9):   # 3.2 blurs far; zero beyond the grid
                dst[i:] += src[:-i] * k[i]
                dst[:-i] += src[i:] * k[i]
            g = np.moveaxis(dst, 0, axis)
        return g

    @staticmethod
    def read(grid: np.ndarray, corners: list) -> np.ndarray:
        flat = grid.ravel()
        return sum(flat[cell] * share for cell, share in corners)


def spread(a: np.ndarray, on: np.ndarray, skin: np.ndarray, sigma: float, texels: float,
           surf: Surface | None) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """a blurred over the texels in on alone: the mean around each texel, how much of on lies around it, and how much
    of skin does. On her body with surf (0 where on is out of reach), else in the texture."""
    if surf is None:
        m = on.astype(np.float32)
        w = imgops.gaussian(m, texels)
        return imgops.gaussian(a * m, texels) / np.maximum(w, 1e-6), w, imgops.gaussian(skin.astype(np.float32), texels)
    mean, w, near = (np.zeros((N, N), np.float32) for _ in range(3))
    on = on & surf.on
    if on.any():
        vol = Volume(surf.at[on], sigma)   # as large as on and its reach, not as her whole body
        read = surf.on.copy()
        read[surf.on] = vol.inside(surf.at[surf.on])
        at = vol.corners(surf.at[read])    # skin past the grid cannot reach on, nor on it
        area = np.where(read, surf.area, 0)
        v = vol.read(vol.blurred(at, (area * on)[read]), at)
        w[read], mean[read] = v, vol.read(vol.blurred(at, (area * on * a)[read]), at) / np.maximum(v, 1e-20)
        near[read] = vol.read(vol.blurred(at, (area * skin)[read]), at)
    return mean, w, near


def areas(regions: dict, surf: Surface | None) -> np.ndarray:
    """The area of every texel (0: none). The polygons stop up to 3 texels short of an island's edge (down the middle of
    her face, where the halves meet), so on her body each area grows over the unclaimed texels beside it."""
    lab = np.zeros((N, N), np.int32)
    for level, polys in regions.items():
        lab[fill(polys)] = level
    if surf:
        for _ in range(3):
            for axis, step in ((0, 1), (0, -1), (1, 1), (1, -1)):
                lab = np.where((lab == 0) & surf.on, np.roll(lab, step, axis), lab)
    return lab


def gloss_of(regions: dict, gloss: dict, soft: list, surf: Surface | None) -> np.ndarray:
    """The areas' gloss with soft borders (FACE_SOFT), carried a little past the islands' edges for the texture filter.
    Skin of no area (the scalp, the neck, the mouth's inside) counts as BASE."""
    lab = areas(regions, surf)
    skin = surf.on if surf else lab > 0
    value = np.full((N, N), BASE, np.float32)
    for level, v in gloss.items():
        value[lab == level] = v
    named = [level for levels, _, _ in soft for level in levels]
    out = np.full((N, N), BASE, np.float32)
    for levels, sigma, texels in soft:
        on = np.isin(lab, levels) if levels else skin & ~np.isin(lab, named)
        g, w, near = spread(value, on, skin, sigma, texels, surf)
        if levels:   # as thick as its share of the skin around; the ground is everywhere it reaches
            out += (g - out) * np.clip(w / np.maximum(near, 1e-20), 0, 1)
        else:
            out = np.where(w > 0, g, BASE).astype(np.float32)
    if surf is None:
        return out
    # an area the models do not draw (her right hand is a model of its own) keeps its one value
    off = (lab > 0) & (imgops.gaussian(surf.on.astype(np.float32), 2.0) < 1e-3)
    return carry(np.where(off, value, out), surf.on | off)


def carry(a: np.ndarray, on: np.ndarray) -> np.ndarray:
    """a with the texels outside on filled from the nearest ones inside, about 60 texels far, then BASE."""
    out, done = np.where(on, a, BASE), on.copy()
    for sigma in (1.0, 4.0, 16.0):
        w = imgops.gaussian(done.astype(np.float32), sigma)
        new = ~done & (w > 1e-3)
        out[new] = (imgops.gaussian(np.where(done, out, 0), sigma) / np.maximum(w, 1e-6))[new]
        done |= new
    return out.astype(np.float32)


def pixels(gloss: np.ndarray, thin: np.ndarray) -> np.ndarray:
    px = np.zeros((N, N, 4), np.uint8)
    px[..., 0] = np.where(thin, round(THIN * 255 / 31), round(SKIN * 255 / 31))
    rough = 0.95 - 0.83 * (gloss - 1.0) / 30.0   # the gloss values in this file are on a scale of 1 to 31
    px[..., 1] = np.rint(np.clip((0.73 - rough) / 0.39, 0, 1) * 255).astype(np.uint8)
    px[..., 2] = 255
    px[..., 3] = 255
    return px


def face_map(surf: Surface | None = None) -> np.ndarray:
    return pixels(gloss_of(FACE_REGIONS, FACE_GLOSS, FACE_SOFT, surf), fill(FACE_THIN))


def body_map(spm: np.ndarray | None, surf: Surface | None = None) -> np.ndarray:
    """spm: the body's smoothness, N x N, 0..1, or None without it."""
    g = gloss_of(BODY_REGIONS, BODY_GLOSS, BODY_SOFT, surf)
    if spm is not None:
        g += np.clip((spm - imgops.gaussian(spm, 24.0)) * 6.0, -1.5, 1.5)   # fine detail only, no broad shift
        g[spm > 0.9] = NAILS
    thin = np.zeros((N, N), bool)
    for level in BODY_THIN:
        thin |= fill(BODY_REGIONS[level])
    return pixels(g, thin)


def read_spm(path: Path) -> np.ndarray | None:
    """The smoothness map at N x N, from the mip of that size (or the smallest larger one, halved down)."""
    try:
        t = txtg.Txtg.parse(path.read_bytes())
    except (OSError, ValueError):
        return None
    mip = max((m for m in range(t.mips) if min(t.mip_size(m)) >= N), default=None)
    if mip is None:
        return None
    a = np.asarray(txtg.decode(t, mip), np.float32)
    a = a[..., 0] if a.ndim == 3 else a
    while a.shape[0] > N:
        a = imgops.half(a)
    return a[:N, :N] / 255.0 if a.shape == (N, N) else None


def first(texs: list[Path], name: str) -> Path | None:
    return next((t / name for t in texs if (t / name).is_file()), None)


def models(texs: list[Path], names: tuple[str, ...]) -> list[Path]:
    """The model files called names, beside the texture folders (romfs/Model), or [] when one is missing."""
    got = [next((t.parent / 'Model' / n for t in texs if (t.parent / 'Model' / n).is_file()), None) for n in names]
    return [] if None in got else got


def ids(texs: list[Path], stem: str) -> list[tuple[int, str]]:
    """(content id, file name) of every <stem>.<n>.txtg but .0, each from the first folder that has it. The game draws
    the Zonai arm with ZeldaV3_RaulSkin_Alb.0 and the eyelashes with ZeldaV3_Head_Alb.0 whatever the skin tone (seen in
    game on 1.2.1: listed, the arm's pattern took the skin's mark and its hand the thin skin's), and a map follows the
    texture, not the draw; so tone 0 goes without maps."""
    names = sorted({f.name for t in texs for f in t.glob(f'{stem}.*.txtg')} - {f'{stem}.0.txtg'})
    out = []
    for name in names:
        got = matl_index.content_id(first(texs, name).read_bytes())
        if got:
            out.append((got[0], name))
    return out


def make(texs: list[Path], out: Path) -> int:
    """Write the maps and their list into out for the skin textures in texs (TexToGo folders, the one the game loads
    first first: a patch's own, then the mod's); the number of textures listed."""
    face, body = ids(texs, FACE), ids(texs, BODY)
    if not face and not body:
        return 0
    out.mkdir(parents=True, exist_ok=True)
    lines = ['# Material maps for ZGW\'s skin, one per layout, listed for every skin tone (tools/zgw_matmaps.py).']
    if face:
        txtg._write_tga(out / 'zgw-face.tga', face_map(surface(models(texs, FACE_MODELS), FACE_SHAPE)))
        lines += [f'{i:016x} zgw-face.tga   # {name}' for i, name in face]
    if body:
        spm = first(texs, f'{SPM}.txtg')
        txtg._write_tga(out / 'zgw-body.tga', body_map(read_spm(spm) if spm else None,
                                                          surface(models(texs, BODY_MODELS), BODY_SHAPE)))
        lines += [f'{i:016x} zgw-body.tga   # {name}' for i, name in body]
    (out / 'zgw-skin.maps').write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
    return len(face) + len(body)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--tex', type=Path, required=True, action='append',
                    help='a TexToGo folder with the ZGW skin textures; repeat it, the one loaded first first')
    ap.add_argument('--out', type=Path, required=True, help='the folder to write the maps and their list into')
    a = ap.parse_args(argv)
    n = make(a.tex, a.out)
    print(f'zgw_matmaps: {n} textures listed' if n else 'zgw_matmaps: no ZGW skin textures found')
    return 0 if n else 1


# Regions: polygons (x, y pairs, 1024 grid over ZGW's UV layout). Regenerate them with care: the gloss values above were
# chosen in game against these exact regions.
FACE_REGIONS = {
    20: [
        [180.1, 200.1, 110.6, 287.6, 70.1, 356.1, 37.6, 429.6, 9.1, 508.9, 43.6, 517.4, 91.9, 517.4, 162.9, 514.9,
         197.6, 535.4, 243.9, 521.4, 305.4, 542.4, 286.9, 500.1, 308.9, 424.6, 269.4, 389.1, 233.9, 363.9, 262.4, 267.1,
         190.6, 335.1, 223.6, 233.1, 151.9, 310.4],
    ],
    40: [
        [139.9, 836.1, 102.6, 853.4, 118.9, 855.9],
        [135.9, 721.1, 125.9, 725.6, 83.9, 734.6, 66.1, 734.6, 62.1, 781.9, 55.6, 824.6, 56.6, 838.4, 140.4, 828.9,
         154.4, 824.4, 141.1, 835.1, 147.6, 852.9, 148.9, 853.9, 171.4, 827.9, 156.1, 824.1, 151.4, 802.6, 139.9, 763.9,
         142.9, 733.1],
        [887.6, 481.6, 881.6, 520.6, 882.6, 629.4, 911.9, 629.4, 973.6, 655.4, 1015.9, 667.4, 1002.4, 630.1, 956.9,
         553.4, 925.9, 492.6],
        [368.1, 117.6, 367.1, 190.9, 368.6, 306.4, 361.6, 338.4, 399.4, 349.9, 488.1, 392.9, 518.4, 396.9, 533.4, 353.1,
         509.6, 345.6, 509.4, 344.6, 533.4, 293.6, 468.4, 252.9, 512.4, 211.9, 481.4, 202.4, 498.9, 155.6, 468.4, 160.4,
         493.4, 109.6, 440.9, 115.6],
    ],
    60: [
        [351.4, 700.6, 308.4, 753.6, 302.1, 717.6, 266.4, 765.6, 259.4, 729.1, 200.4, 752.6, 162.1, 764.6, 166.6, 802.9,
         171.1, 826.4, 172.1, 827.9, 210.1, 832.1, 219.6, 863.6, 219.6, 881.9, 238.6, 865.9, 272.4, 869.4, 313.1, 829.9,
         313.6, 832.4, 308.6, 871.4, 351.9, 870.4, 361.4, 825.1, 317.9, 830.1, 313.9, 829.6, 362.4, 788.6, 312.4, 794.4,
         361.4, 745.9],
        [981.9, 387.1, 976.6, 397.6, 976.6, 407.9, 987.9, 407.4, 988.4, 398.6],
        [123.9, 66.9, 126.9, 31.6, 53.6, 35.1, 101.6, 89.9],
    ],
    80: [
        [209.9, 832.1, 171.6, 827.6, 148.9, 854.1, 147.4, 852.9, 140.9, 835.6, 118.9, 856.1, 102.4, 853.1, 107.9, 869.4,
         122.6, 862.9, 148.6, 854.4, 179.4, 850.9],
        [78.4, 113.1, 42.6, 160.6, 20.6, 201.6, 13.6, 230.4, 33.9, 235.4, 33.4, 205.6, 57.9, 176.4, 75.9, 149.9],
        [53.1, 35.1, 78.9, 112.4, 101.4, 89.6],
    ],
    100: [
        [981.6, 386.6, 988.1, 398.4, 997.9, 394.9],
        [297.9, 163.6, 259.4, 134.1, 229.4, 112.9, 198.4, 67.1, 167.9, 31.1, 127.1, 31.1, 124.1, 66.9, 78.6, 112.6,
         76.1, 149.9, 58.1, 176.4, 33.6, 205.6, 34.1, 235.9, 73.9, 239.9, 78.4, 207.6, 86.9, 184.1, 99.9, 155.1, 115.9,
         128.4, 125.6, 101.9, 126.6, 103.1, 129.6, 136.9, 143.9, 124.9, 127.1, 100.9, 155.6, 115.4, 168.9, 117.9, 206.4,
         140.4, 232.6, 163.1, 255.6, 194.4],
    ],
    120: [
        [271.9, 869.6, 238.6, 866.1, 219.6, 882.1, 215.6, 901.9, 210.1, 919.9, 196.6, 941.9, 180.6, 962.1, 195.1, 975.4,
         208.6, 951.4, 219.9, 955.9, 237.6, 934.9, 245.6, 939.4, 247.9, 937.4, 258.9, 921.1, 238.4, 910.4, 239.4,
         889.6],
        [313.4, 830.1, 272.6, 869.9, 308.4, 871.4],
        [944.1, 406.1, 944.1, 417.9, 951.4, 415.9, 956.4, 423.9, 957.9, 413.6, 952.1, 407.1, 950.6, 414.6],
        [969.1, 393.6, 966.1, 402.4, 959.1, 407.9, 965.4, 407.9, 964.1, 410.9, 970.9, 415.4, 972.9, 405.1],
        [167.6, 30.6, 198.6, 67.1, 229.6, 112.9, 259.4, 133.9, 298.1, 163.9, 324.9, 125.6, 353.4, 89.4, 308.9, 59.1,
         256.4, 38.1, 210.4, 33.1],
    ],
    140: [
        [330.4, 612.6, 282.6, 634.6, 258.1, 649.6, 260.1, 665.9, 287.4, 656.4, 346.9, 668.9],
        [198.6, 535.6, 248.6, 556.4, 305.4, 542.9, 243.9, 521.6],
        [678.1, 433.6, 670.6, 442.4, 684.4, 451.4],
        [679.1, 433.1, 691.9, 450.4, 691.9, 429.1],
        [707.1, 428.1, 715.9, 444.4, 717.4, 432.6, 711.9, 429.1],
        [692.6, 428.6, 705.9, 450.4, 705.9, 427.6, 698.6, 427.1],
        [869.4, 355.1, 786.1, 317.1, 745.4, 295.6, 687.4, 287.1, 636.1, 293.6, 596.1, 313.1, 565.1, 348.1, 541.1, 409.1,
         538.6, 477.9, 564.4, 486.9, 572.4, 479.4, 602.4, 442.1, 626.6, 420.9, 676.6, 406.4, 707.9, 405.4, 729.4, 406.9,
         750.1, 409.9, 781.4, 409.4, 815.4, 433.9, 839.4, 456.9, 873.9, 411.9],
        [445.6, 56.1, 494.1, 109.1, 468.1, 160.9, 499.1, 155.6, 481.6, 202.4, 512.6, 211.9, 468.6, 252.9, 533.6, 293.6,
         509.6, 344.6, 514.1, 346.9, 533.4, 352.9, 555.4, 305.6, 581.1, 284.9, 611.6, 272.4, 647.6, 261.9, 693.4, 255.9,
         740.9, 266.4, 773.1, 277.9, 841.4, 284.4, 902.9, 275.4, 1009.9, 243.4, 992.4, 182.9, 993.4, 96.6, 870.1, 102.1,
         768.1, 50.1, 692.9, 6.6, 612.1, 20.1, 545.6, 33.6],
    ],
    160: [
        [346.9, 669.1, 287.1, 656.6, 260.1, 666.1, 256.9, 704.6, 212.4, 725.1, 194.9, 729.1, 175.6, 730.1, 162.1, 728.1,
         144.4, 719.1, 135.6, 720.6, 143.1, 733.1, 140.1, 763.9, 162.9, 764.4, 200.4, 752.4, 259.4, 728.9, 266.4, 765.4,
         302.1, 717.4, 303.1, 718.1, 308.4, 753.4, 351.4, 700.4],
        [717.9, 432.6, 716.6, 443.4, 715.6, 444.6, 706.1, 427.6, 705.9, 450.6, 692.4, 428.6, 691.9, 450.6, 678.9, 433.1,
         684.6, 451.9, 693.9, 451.9, 699.9, 453.9, 707.4, 451.4, 718.9, 443.4],
        [873.9, 412.1, 839.4, 457.1, 815.4, 434.1, 781.4, 409.6, 774.1, 438.4, 763.9, 447.6, 748.6, 449.6, 727.6, 456.6,
         702.4, 467.6, 671.4, 452.1, 638.6, 460.1, 603.6, 441.1, 572.6, 479.4, 564.4, 487.1, 538.6, 478.1, 547.1, 538.9,
         571.9, 537.4, 616.6, 570.4, 662.1, 585.4, 709.4, 585.4, 750.4, 574.9, 794.1, 548.4, 866.9, 510.9],
    ],
    180: [
        [723.4, 602.1, 694.1, 613.1, 551.1, 697.1, 568.1, 718.4, 585.1, 734.1, 598.1, 749.1, 635.6, 804.4, 659.1, 825.4,
         700.4, 750.9, 725.9, 673.4, 731.4, 628.6],
        [572.4, 596.1, 505.1, 614.1, 509.9, 620.9, 534.1, 613.6, 527.1, 647.4, 551.1, 627.9, 552.1, 628.1, 543.6, 660.6,
         551.6, 665.4, 573.4, 633.9, 582.4, 616.4, 585.4, 605.1],
    ],
    200: [
        [272.1, 869.6, 239.6, 889.6, 238.6, 910.4, 259.1, 921.1, 248.1, 937.4, 245.6, 939.6, 237.6, 935.1, 219.9, 956.1,
         208.6, 951.6, 195.6, 975.9, 218.6, 987.9, 249.1, 996.4, 328.4, 1006.4, 339.9, 971.6, 357.4, 943.1, 377.4,
         914.4, 392.4, 885.6, 351.9, 870.6, 299.6, 871.6],
        [765.9, 818.1, 748.6, 814.1, 741.1, 843.4],
    ],
}

BODY_REGIONS = {
    20: [
        [730.9, 85.6, 728.6, 86.1, 711.1, 114.6, 723.6, 125.4, 736.9, 105.4, 742.4, 91.6, 739.9, 89.6],
        [293.1, 85.6, 284.1, 89.6, 281.6, 91.6, 287.1, 105.4, 300.4, 125.4, 312.9, 114.6, 295.4, 86.1],
        [438.1, 63.1, 438.1, 79.9, 435.6, 104.4, 428.6, 134.9, 466.6, 144.9, 478.4, 144.9, 492.1, 142.4, 502.4, 142.4,
         511.6, 140.9, 521.6, 142.4, 531.9, 142.4, 545.6, 144.9, 557.4, 144.9, 595.4, 134.9, 588.4, 104.4, 585.9, 79.9,
         585.9, 63.1, 580.4, 65.1, 571.6, 64.1, 570.6, 74.1, 571.1, 103.9, 559.4, 106.1, 531.6, 104.6, 515.4, 98.1,
         506.6, 98.6, 498.4, 102.6, 489.4, 105.1, 464.6, 106.1, 453.1, 104.1, 453.4, 74.1, 452.4, 64.1, 443.6, 65.1],
    ],
    40: [
        [612.4, 151.9, 611.9, 147.6, 598.6, 148.1],
        [411.6, 151.9, 424.9, 148.1, 412.1, 147.6],
        [428.6, 135.1, 428.6, 146.4, 433.6, 144.9, 445.4, 145.4, 452.4, 146.9, 456.6, 151.1, 450.1, 176.1, 447.6, 189.1,
         448.1, 198.9, 453.4, 198.4, 468.6, 200.6, 466.1, 213.4, 463.1, 220.9, 471.6, 222.9, 479.9, 222.9, 486.4, 221.4,
         495.4, 216.4, 497.4, 212.6, 505.6, 205.6, 505.6, 208.9, 503.1, 212.6, 500.6, 220.9, 493.9, 226.1, 479.4, 233.6,
         457.1, 235.1, 434.1, 232.1, 432.6, 235.1, 435.1, 257.4, 439.1, 273.1, 438.6, 275.4, 585.4, 275.4, 584.9, 272.6,
         588.9, 257.4, 591.9, 235.9, 589.4, 232.1, 566.9, 235.1, 544.6, 233.6, 531.6, 227.1, 523.4, 220.9, 518.4, 208.4,
         518.4, 205.1, 523.9, 209.4, 528.6, 215.9, 533.6, 219.9, 544.1, 222.9, 552.4, 222.9, 560.4, 220.9, 555.4, 200.6,
         572.1, 198.4, 575.9, 198.9, 576.4, 188.6, 573.9, 179.9, 572.4, 167.6, 567.4, 151.1, 571.6, 147.4, 578.1, 145.4,
         590.4, 144.9, 595.4, 146.4, 595.4, 135.1, 557.4, 145.1, 545.6, 145.1, 531.9, 142.6, 521.6, 142.6, 512.4, 141.1,
         502.4, 142.6, 492.1, 142.6, 478.4, 145.1, 466.6, 145.1],
        [554.1, 181.9, 559.9, 182.4, 563.6, 187.1, 562.6, 194.4, 556.9, 198.6, 551.1, 197.1, 547.4, 192.4, 549.4,
         185.6],
        [465.1, 181.9, 471.9, 182.9, 474.6, 185.6, 476.6, 190.6, 476.1, 193.9, 472.9, 197.1, 468.9, 198.6, 464.6, 197.6,
         460.4, 191.9, 460.4, 187.1],
    ],
    60: [
        [554.1, 182.1, 549.6, 185.6, 547.6, 192.4, 551.1, 196.9, 556.9, 198.4, 562.4, 194.4, 563.4, 187.1, 559.9,
         182.6],
        [465.1, 182.1, 460.6, 187.1, 460.6, 191.9, 464.6, 197.4, 468.9, 198.4, 472.9, 196.9, 475.9, 193.9, 476.4, 190.6,
         474.4, 185.6, 471.9, 183.1],
    ],
    80: [
        [809.9, 552.6, 795.6, 556.1, 782.1, 563.6, 762.1, 579.1, 744.6, 596.6, 731.6, 611.9, 721.1, 621.6, 722.1, 632.4,
         725.1, 641.9, 758.4, 633.4, 747.6, 600.9, 818.4, 585.4, 811.9, 564.4],
        [214.1, 552.6, 211.6, 565.9, 205.6, 585.4, 276.4, 600.9, 265.6, 633.4, 298.9, 641.9, 301.9, 631.4, 302.9, 621.6,
         292.4, 611.9, 279.4, 596.6, 261.9, 579.1, 241.9, 563.6, 228.4, 556.1],
        [816.6, 463.1, 824.6, 472.1, 825.6, 476.4, 840.6, 486.9, 849.4, 491.4, 852.1, 494.6, 853.6, 499.9, 859.4, 499.9,
         862.9, 498.4, 860.9, 492.6, 856.9, 488.6, 850.9, 485.6, 844.1, 484.6, 837.1, 481.6],
        [207.4, 463.1, 186.9, 481.6, 179.9, 484.6, 173.1, 485.6, 167.1, 488.6, 163.1, 492.6, 161.1, 498.4, 165.6, 500.4,
         168.9, 499.9, 172.9, 493.1, 177.1, 489.4, 183.4, 486.9, 198.4, 476.4, 199.4, 472.1],
        [804.6, 441.1, 805.6, 442.1, 804.6, 442.9, 808.1, 444.9, 830.9, 448.4, 832.6, 450.9, 835.9, 451.4, 843.1, 459.4,
         844.9, 457.9, 844.9, 452.1, 843.4, 448.6, 840.4, 445.1, 835.9, 442.6, 830.9, 441.1, 805.6, 442.1],
        [179.1, 457.9, 180.9, 459.4, 186.1, 453.4, 189.9, 453.4, 190.4, 450.6, 193.6, 448.4, 215.4, 444.9, 219.4, 442.9,
         219.4, 441.1, 218.4, 442.1, 193.1, 441.1, 188.1, 442.6, 183.6, 445.1, 180.6, 448.6, 179.1, 452.1],
        [650.9, 223.1, 605.1, 226.6, 589.9, 230.1, 579.1, 230.6, 576.9, 225.6, 573.4, 222.1, 568.4, 220.6, 560.6, 220.6,
         552.4, 223.1, 544.1, 223.1, 533.6, 220.1, 518.6, 205.1, 518.6, 208.4, 523.6, 220.9, 531.6, 226.9, 544.6, 233.4,
         566.9, 234.9, 576.6, 232.9, 589.6, 232.1, 592.1, 235.9, 589.1, 257.4, 585.6, 269.6, 585.4, 275.6, 438.6, 275.6,
         432.4, 235.1, 433.9, 232.1, 443.4, 232.4, 457.1, 234.9, 479.4, 233.4, 488.9, 228.9, 500.4, 220.9, 502.9, 212.6,
         505.4, 208.9, 505.4, 205.6, 497.6, 212.6, 495.4, 216.6, 488.9, 220.6, 479.9, 223.1, 471.6, 223.1, 464.4, 221.1,
         455.6, 220.6, 450.6, 222.1, 447.1, 225.6, 444.9, 230.6, 434.1, 230.1, 418.9, 226.6, 373.1, 223.1, 376.1, 234.4,
         383.6, 250.6, 387.1, 263.6, 385.6, 283.9, 382.6, 299.6, 381.6, 316.4, 379.6, 326.9, 401.4, 327.9, 416.1, 326.1,
         416.6, 340.4, 415.1, 363.4, 416.6, 372.1, 418.1, 398.9, 429.6, 396.9, 441.9, 397.9, 457.4, 402.4, 471.4, 409.9,
         478.1, 415.6, 482.6, 422.6, 485.1, 430.1, 486.1, 445.9, 488.9, 443.4, 491.6, 450.9, 489.9, 439.4, 490.1, 429.9,
         492.4, 429.9, 494.1, 432.1, 498.6, 442.4, 500.1, 443.4, 503.9, 442.4, 505.4, 436.6, 508.1, 433.4, 510.1, 433.6,
         510.1, 437.4, 510.6, 435.9, 512.4, 436.9, 512.4, 432.1, 513.4, 431.4, 513.6, 433.9, 514.9, 432.9, 517.6, 435.6,
         519.1, 441.9, 521.6, 443.9, 526.4, 441.4, 528.4, 434.6, 530.9, 430.6, 533.9, 429.9, 534.1, 439.4, 532.4, 450.9,
         535.1, 441.4, 537.9, 445.9, 538.9, 430.1, 541.4, 422.6, 545.9, 415.6, 552.6, 409.9, 566.6, 402.4, 582.1, 397.9,
         594.4, 396.9, 605.9, 398.9, 608.4, 368.4, 607.9, 326.1, 622.6, 327.9, 644.4, 326.9, 638.4, 283.9, 636.9, 263.1,
         640.4, 250.6, 647.9, 234.4],
        [568.1, 150.1, 567.6, 153.4, 572.6, 167.6, 574.1, 179.9, 576.6, 188.6, 576.1, 198.9, 586.1, 197.9, 600.4, 198.4,
         611.1, 203.9, 621.4, 204.9, 635.9, 201.4, 645.4, 194.4, 644.4, 185.6, 636.4, 177.1, 616.9, 161.4, 612.9, 156.4,
         612.4, 152.1, 598.4, 148.1, 595.1, 149.1, 595.4, 146.6, 590.4, 145.1, 578.1, 145.6, 572.6, 147.1],
        [455.9, 150.1, 450.9, 146.6, 433.6, 145.1, 428.6, 146.6, 428.9, 149.1, 425.1, 148.1, 411.6, 152.1, 411.1, 156.4,
         407.1, 161.4, 387.6, 177.1, 379.1, 185.6, 378.6, 194.4, 387.1, 200.9, 393.6, 203.4, 403.1, 204.9, 412.9, 203.9,
         423.6, 198.4, 427.1, 197.9, 447.9, 198.9, 447.4, 189.1, 453.4, 160.6, 456.4, 153.9],
    ],
    100: [
        [979.4, 615.1, 976.6, 624.4, 978.1, 624.9, 979.9, 617.4],
        [44.6, 615.1, 44.1, 617.4, 45.9, 624.9, 47.4, 624.4],
        [863.4, 500.6, 852.1, 501.1, 852.6, 502.4, 848.1, 505.1, 846.1, 507.9, 852.9, 509.4, 855.1, 512.4, 857.4, 512.4,
         857.9, 511.1, 854.4, 510.9, 853.9, 507.1, 859.9, 505.4],
        [820.1, 481.1, 819.6, 483.4, 824.4, 482.4, 833.1, 487.1, 836.6, 491.6, 843.1, 505.4, 848.1, 501.9, 851.4, 501.4,
         849.4, 500.1, 847.6, 500.6, 842.9, 492.6, 829.4, 481.6, 822.4, 479.1],
        [203.9, 480.6, 201.9, 479.1, 197.6, 480.1, 188.1, 486.1, 177.6, 496.6, 177.1, 499.9, 175.4, 501.1, 160.6, 500.6,
         164.1, 505.4, 170.1, 508.1, 169.4, 511.1, 166.1, 511.9, 168.9, 512.4, 171.1, 509.4, 177.9, 507.9, 175.9, 505.1,
         172.4, 503.4, 171.9, 501.6, 176.4, 501.9, 180.9, 505.4, 187.4, 491.6, 190.9, 487.1, 199.6, 482.4, 204.4,
         483.4],
        [220.4, 445.1, 203.9, 454.1, 193.6, 458.1, 193.1, 459.9, 186.1, 466.4, 188.6, 467.9, 192.9, 467.9, 206.4, 461.4,
         211.9, 456.9, 218.1, 447.9, 219.1, 448.9, 221.4, 447.9],
        [802.6, 445.6, 802.6, 447.9, 804.6, 448.9, 805.9, 447.9, 812.6, 457.4, 822.6, 464.4, 831.1, 467.9, 835.4, 467.9,
         837.9, 466.4, 828.4, 457.1, 807.1, 447.6, 803.9, 444.6],
        [710.6, 115.1, 689.1, 148.9, 687.1, 149.6, 685.1, 148.1, 688.6, 153.1, 690.6, 159.1, 691.1, 168.4, 689.6, 174.1,
         689.6, 181.4, 691.1, 183.9, 664.4, 223.6, 651.1, 223.1, 648.1, 234.4, 638.6, 256.6, 637.1, 268.9, 642.1, 303.6,
         643.1, 320.9, 644.6, 326.9, 659.4, 324.4, 682.4, 317.9, 711.4, 305.4, 738.1, 344.1, 749.1, 362.6, 759.1, 382.1,
         775.1, 423.4, 777.9, 426.9, 782.1, 413.9, 783.9, 413.4, 787.1, 418.9, 789.9, 420.1, 772.4, 384.1, 755.4, 352.6,
         721.4, 302.6, 710.4, 288.4, 701.4, 272.4, 702.4, 262.6, 707.9, 246.6, 712.9, 237.1, 756.9, 170.1, 767.4, 157.6,
         734.6, 134.1],
        [313.4, 115.1, 289.4, 134.1, 256.6, 157.6, 267.1, 170.1, 311.1, 237.1, 316.1, 246.6, 321.6, 262.6, 322.6, 272.4,
         313.6, 288.4, 302.6, 302.6, 268.6, 352.6, 251.6, 384.1, 234.1, 420.1, 239.6, 413.4, 242.4, 413.4, 246.1, 427.4,
         248.9, 423.4, 262.9, 386.6, 271.9, 368.1, 285.9, 344.1, 312.6, 305.4, 347.6, 319.9, 372.1, 325.9, 379.4, 326.9,
         386.9, 268.9, 385.4, 256.6, 375.9, 234.4, 372.9, 223.1, 359.6, 223.6, 332.9, 183.9, 334.4, 181.4, 332.9, 168.9,
         333.4, 158.6, 335.4, 153.1, 338.9, 148.1, 336.9, 149.6, 334.9, 148.9],
    ],
    120: [
        [744.9, 997.9, 741.6, 997.6, 740.9, 996.4, 738.9, 980.6, 725.9, 927.1, 689.9, 934.1, 649.9, 938.6, 614.6, 939.1,
         571.6, 937.1, 570.6, 959.4, 572.6, 971.1, 572.6, 978.9, 570.6, 987.4, 609.1, 1008.9, 616.6, 1011.4, 632.6,
         1013.9, 702.9, 1014.4, 731.4, 1016.4, 735.4, 1015.4],
        [279.6, 998.9, 288.6, 1015.4, 292.6, 1016.4, 321.1, 1014.4, 391.4, 1013.9, 407.4, 1011.4, 414.9, 1008.9, 453.4,
         987.4, 451.4, 978.4, 451.9, 966.1, 453.4, 959.4, 452.4, 937.1, 409.4, 939.1, 374.1, 938.6, 334.1, 934.1, 298.1,
         927.1, 285.1, 980.6, 283.1, 996.4, 282.4, 997.6, 279.6, 997.6],
        [728.9, 85.1, 723.1, 84.1, 713.6, 98.4, 705.9, 107.6, 696.4, 115.1, 674.1, 128.6, 678.1, 137.9, 687.1, 149.4,
         688.9, 148.9, 694.4, 139.1, 709.9, 116.9],
        [295.1, 85.1, 314.1, 116.9, 329.6, 139.1, 335.1, 148.9, 336.9, 149.4, 339.4, 147.4, 346.4, 136.9, 349.9, 128.6,
         327.6, 115.1, 318.1, 107.6, 310.4, 98.4, 300.9, 84.1],
        [591.6, 61.1, 586.1, 63.1, 586.1, 79.9, 589.6, 110.4, 595.6, 134.6, 595.1, 148.9, 597.6, 147.9, 611.9, 147.4,
         612.4, 138.1, 603.1, 132.1, 595.9, 125.4, 593.9, 119.4, 591.4, 89.4],
        [432.4, 61.1, 432.6, 89.4, 430.1, 119.4, 428.1, 125.4, 420.9, 132.1, 412.1, 137.6, 413.1, 147.9, 426.4, 147.9,
         428.9, 148.9, 428.4, 134.6, 434.4, 110.4, 437.9, 79.9, 437.9, 63.1],
    ],
    140: [
        [684.9, 624.6, 677.6, 624.6, 668.9, 627.6, 642.6, 631.6, 630.4, 634.6, 615.1, 634.6, 607.4, 633.1, 601.9, 634.1,
         582.1, 634.1, 568.1, 632.1, 562.1, 629.6, 556.6, 655.9, 539.1, 719.6, 532.6, 755.1, 530.6, 797.4, 524.6, 829.1,
         519.1, 895.6, 519.1, 920.4, 522.6, 952.1, 522.6, 965.4, 519.1, 973.9, 534.9, 974.9, 548.9, 977.9, 560.4, 981.4,
         570.4, 987.4, 572.4, 978.9, 572.4, 971.1, 570.4, 959.4, 571.6, 936.9, 614.6, 938.9, 649.9, 938.4, 689.9, 933.9,
         725.9, 926.9, 739.1, 980.6, 741.1, 996.4, 743.4, 997.4, 745.4, 996.9, 752.4, 982.6, 763.1, 969.9, 773.6, 961.4,
         787.4, 954.9, 787.9, 946.1, 785.9, 939.1, 778.4, 922.1, 765.9, 899.9, 737.4, 821.4, 734.4, 806.4, 731.4, 764.6,
         725.9, 738.1, 717.9, 713.6, 693.4, 652.9],
        [339.1, 624.6, 330.6, 652.9, 306.1, 713.6, 298.1, 738.1, 292.6, 764.6, 289.6, 806.4, 286.6, 821.4, 258.1, 899.9,
         245.6, 922.1, 238.1, 939.1, 236.1, 946.1, 236.6, 954.9, 250.4, 961.4, 264.1, 973.1, 271.6, 982.6, 279.1, 997.9,
         282.9, 996.4, 284.9, 980.6, 298.1, 926.9, 334.1, 933.9, 374.1, 938.4, 409.4, 938.9, 452.4, 936.9, 453.6, 959.4,
         452.1, 966.1, 451.6, 978.4, 453.6, 987.4, 463.6, 981.4, 475.1, 977.9, 489.1, 974.9, 504.9, 973.9, 501.4, 965.4,
         501.9, 941.6, 504.9, 920.4, 504.9, 895.6, 499.4, 829.1, 493.4, 797.4, 491.4, 755.1, 484.9, 719.6, 467.4, 655.9,
         461.9, 629.6, 455.9, 632.1, 440.9, 634.1, 431.6, 633.6, 426.6, 634.6, 413.1, 633.6, 408.9, 634.6, 394.1, 634.6,
         365.4, 628.6, 355.6, 627.6, 346.4, 624.6],
        [674.4, 129.1, 654.4, 140.6, 644.4, 143.1, 629.1, 143.1, 620.6, 141.6, 613.4, 138.6, 612.1, 139.1, 611.6, 146.9,
         613.1, 156.4, 621.1, 165.4, 636.4, 176.9, 644.6, 185.6, 646.1, 193.4, 641.9, 198.1, 630.4, 203.6, 621.4, 205.1,
         611.1, 204.1, 600.4, 198.6, 572.1, 198.6, 555.6, 200.6, 560.6, 220.4, 568.4, 220.4, 573.4, 221.9, 577.1, 225.6,
         579.1, 230.4, 586.4, 230.4, 601.9, 227.9, 605.1, 226.4, 644.6, 222.9, 664.4, 223.4, 690.9, 183.9, 689.4, 181.4,
         689.4, 174.1, 690.9, 168.4, 689.9, 156.6, 680.9, 141.1, 677.9, 137.9],
        [349.6, 129.1, 346.6, 136.9, 334.1, 156.6, 333.1, 168.9, 334.6, 181.4, 333.1, 183.9, 359.6, 223.4, 379.4, 222.9,
         418.9, 226.4, 422.1, 227.9, 437.6, 230.4, 444.9, 230.4, 446.9, 225.6, 450.6, 221.9, 455.6, 220.4, 463.4, 220.4,
         468.4, 200.6, 453.4, 198.6, 433.6, 199.1, 427.1, 198.1, 423.6, 198.6, 412.9, 204.1, 403.1, 205.1, 393.6, 203.6,
         382.6, 198.6, 377.9, 193.4, 378.9, 185.6, 387.6, 176.9, 402.9, 165.4, 410.9, 156.4, 412.4, 147.4, 411.9, 138.1,
         409.9, 139.6, 398.4, 142.6, 379.6, 143.1, 369.6, 140.6],
    ],
    160: [
        [683.9, 609.6, 674.6, 611.1, 645.9, 620.6, 615.9, 624.1, 600.1, 622.6, 578.9, 615.6, 563.6, 614.6, 562.1, 629.4,
         568.1, 631.9, 582.1, 633.9, 601.9, 633.9, 607.4, 632.9, 615.1, 634.4, 630.4, 634.4, 642.6, 631.4, 668.9, 627.4,
         677.6, 624.4, 684.9, 624.4],
        [340.1, 609.6, 339.1, 624.4, 346.4, 624.4, 355.6, 627.4, 378.9, 630.9, 390.6, 633.9, 440.9, 633.9, 455.9, 631.9,
         461.9, 629.4, 460.4, 614.6, 445.1, 615.6, 423.9, 622.6, 408.1, 624.1, 378.1, 620.6, 349.4, 611.1],
        [30.6, 517.6, 26.1, 518.6, 22.1, 521.1, 20.1, 524.1, 16.6, 536.1, 16.6, 548.9, 18.6, 552.6, 17.6, 557.6, 18.6,
         569.9, 23.6, 584.9, 30.6, 586.9, 38.9, 586.9, 45.4, 584.9, 48.9, 582.4, 51.9, 569.4, 51.4, 552.6, 53.4, 548.9,
         53.9, 536.1, 51.4, 525.6, 48.9, 521.6, 41.4, 518.1],
        [79.6, 517.1, 73.1, 519.1, 70.6, 521.1, 68.6, 524.6, 66.1, 535.6, 66.6, 547.9, 69.1, 552.6, 69.1, 571.9, 73.1,
         584.9, 80.1, 587.4, 90.9, 587.4, 97.4, 584.4, 100.4, 570.4, 99.4, 552.1, 101.9, 547.9, 102.4, 536.6, 99.9,
         524.6, 96.9, 520.1, 89.9, 517.1],
        [39.9, 444.1, 28.6, 444.6, 21.1, 447.6, 18.6, 451.6, 16.1, 462.6, 17.1, 473.4, 19.6, 479.1, 18.1, 488.9, 18.6,
         498.4, 20.6, 506.9, 22.6, 511.4, 29.6, 513.4, 41.9, 513.4, 47.9, 511.4, 50.4, 506.9, 52.4, 497.4, 52.4, 484.1,
         50.9, 479.1, 53.4, 474.9, 54.4, 463.9, 52.4, 453.6, 49.4, 447.6],
        [77.6, 444.1, 69.1, 447.6, 66.6, 452.6, 65.1, 467.4, 66.1, 475.4, 68.6, 479.6, 67.6, 482.6, 67.6, 497.4, 71.6,
         510.9, 79.6, 513.4, 89.9, 513.4, 97.4, 510.9, 101.4, 495.9, 101.4, 482.1, 100.4, 478.6, 102.4, 474.9, 102.4,
         460.6, 99.9, 451.1, 97.4, 446.6, 88.9, 443.6],
        [101.4, 400.1, 93.9, 392.6, 83.9, 391.1, 65.6, 392.6, 59.4, 396.1, 51.9, 393.6, 34.6, 393.1, 19.1, 396.6, 16.1,
         411.6, 17.1, 434.4, 21.6, 436.4, 34.6, 437.9, 52.4, 436.9, 59.9, 434.4, 66.1, 437.9, 78.1, 439.4, 93.4, 438.4,
         98.9, 436.9, 101.9, 433.9, 103.9, 421.9, 103.4, 409.6],
        [872.1, 121.1, 869.6, 123.6, 867.6, 128.6, 867.1, 145.4, 868.1, 154.4, 867.1, 160.9, 864.4, 164.1, 858.9, 167.1,
         854.1, 167.6, 849.1, 166.1, 824.9, 153.1, 818.1, 152.6, 815.1, 155.6, 815.1, 158.9, 820.6, 167.4, 840.1, 186.6,
         842.1, 190.1, 843.1, 195.4, 838.4, 199.6, 811.6, 204.6, 804.6, 207.1, 799.1, 211.1, 799.1, 214.4, 805.6, 219.4,
         837.9, 226.4, 842.1, 230.1, 839.9, 233.6, 818.6, 242.6, 813.6, 247.6, 813.6, 250.4, 816.1, 252.9, 822.6, 254.9,
         817.1, 255.1, 814.1, 256.6, 812.6, 258.6, 813.1, 261.9, 820.6, 268.4, 831.9, 273.9, 836.6, 279.1, 837.1, 281.4,
         832.9, 286.1, 824.9, 290.1, 796.1, 297.1, 792.6, 301.1, 792.6, 304.4, 797.6, 308.9, 826.9, 310.9, 833.9, 312.9,
         838.6, 316.6, 837.6, 321.4, 831.9, 327.6, 810.6, 342.1, 802.6, 350.1, 800.6, 353.1, 801.6, 358.4, 803.1, 359.4,
         810.9, 358.9, 842.1, 345.4, 849.1, 343.4, 855.4, 343.4, 856.1, 344.9, 840.6, 379.1, 840.6, 387.9, 844.9, 389.9,
         853.9, 384.4, 867.9, 364.1, 875.6, 356.4, 883.6, 352.4, 889.4, 351.9, 892.9, 352.9, 897.1, 356.6, 897.1, 358.9,
         893.6, 365.6, 894.1, 390.4, 896.6, 394.4, 901.9, 395.4, 909.9, 389.4, 924.9, 367.1, 936.9, 353.4, 942.4, 343.9,
         944.9, 335.9, 945.9, 326.1, 941.9, 322.4, 938.4, 316.4, 934.4, 305.4, 931.4, 292.4, 929.4, 276.9, 929.4, 266.1,
         931.9, 254.6, 938.4, 243.6, 945.1, 237.4, 953.1, 233.4, 963.4, 233.1, 959.4, 224.4, 948.4, 185.9, 947.4, 176.9,
         947.9, 154.1, 946.4, 147.1, 944.4, 144.1, 940.4, 142.6, 937.6, 143.6, 929.6, 151.1, 919.9, 169.1, 915.9, 171.1,
         908.6, 170.6, 899.6, 165.6, 889.4, 155.4, 880.9, 128.1, 875.4, 121.1],
        [151.9, 121.1, 148.6, 121.1, 143.1, 128.1, 134.6, 155.4, 124.4, 165.6, 115.4, 170.6, 108.1, 171.1, 104.1, 169.1,
         94.4, 151.1, 86.4, 143.6, 83.6, 142.6, 79.6, 144.1, 77.6, 147.1, 76.1, 154.1, 76.6, 176.9, 75.6, 185.9, 64.6,
         224.4, 60.6, 233.1, 70.9, 233.4, 78.9, 237.4, 85.6, 243.6, 92.1, 254.6, 94.6, 266.1, 94.6, 276.9, 92.6, 292.4,
         89.6, 305.4, 85.6, 316.4, 82.1, 322.4, 78.1, 326.1, 79.1, 335.9, 81.6, 343.9, 87.1, 353.4, 99.1, 367.1, 114.1,
         389.4, 122.1, 395.4, 127.4, 394.4, 129.9, 390.4, 130.4, 365.6, 126.9, 358.9, 126.9, 356.6, 131.1, 352.9, 134.6,
         351.9, 140.4, 352.4, 148.4, 356.4, 156.1, 364.1, 170.1, 384.4, 179.1, 389.9, 183.4, 387.9, 183.4, 379.1, 167.9,
         344.9, 168.6, 343.4, 174.9, 343.4, 181.9, 345.4, 213.1, 358.9, 220.9, 359.4, 222.4, 358.4, 223.4, 353.1, 221.4,
         350.1, 213.4, 342.1, 192.1, 327.6, 186.4, 321.4, 185.4, 316.6, 190.1, 312.9, 197.1, 310.9, 226.4, 308.9, 231.4,
         304.4, 231.4, 301.1, 227.9, 297.1, 199.1, 290.1, 191.1, 286.1, 186.9, 281.4, 187.4, 279.1, 192.1, 273.9, 203.4,
         268.4, 210.9, 261.9, 211.4, 258.6, 209.9, 256.6, 206.9, 255.1, 201.4, 254.9, 207.9, 252.9, 210.4, 250.4, 210.4,
         247.6, 205.4, 242.6, 184.1, 233.6, 181.9, 230.1, 186.1, 226.4, 218.4, 219.4, 224.9, 214.4, 224.9, 211.1, 219.4,
         207.1, 212.4, 204.6, 185.6, 199.6, 180.9, 195.4, 181.9, 190.1, 183.9, 186.6, 203.4, 167.4, 208.9, 158.9, 208.9,
         155.6, 205.9, 152.6, 199.1, 153.1, 174.9, 166.1, 169.9, 167.6, 165.1, 167.1, 159.6, 164.1, 156.9, 160.9, 155.9,
         154.4, 156.9, 145.4, 156.4, 128.6, 154.4, 123.6],
    ],
    180: [
        [810.1, 552.6, 812.1, 564.4, 818.4, 585.6, 747.6, 601.1, 758.6, 633.4, 725.1, 642.1, 721.9, 632.4, 720.6, 622.1,
         718.9, 624.1, 710.6, 628.1, 714.6, 647.9, 727.1, 691.4, 747.6, 738.6, 759.6, 770.6, 768.6, 810.1, 775.6, 860.4,
         783.6, 886.4, 795.1, 913.1, 804.1, 938.1, 809.1, 959.1, 811.1, 977.4, 814.6, 993.9, 846.6, 987.9, 872.9, 987.4,
         891.1, 985.4, 927.4, 986.9, 925.9, 980.4, 926.9, 959.6, 944.4, 892.4, 948.9, 865.9, 949.9, 846.4, 949.4, 805.6,
         950.9, 795.1, 955.4, 781.6, 968.9, 753.9, 1005.9, 660.9, 1010.9, 644.9, 1016.4, 619.1, 994.6, 618.1, 979.6,
         615.1, 980.1, 617.4, 976.9, 635.1, 937.9, 624.6, 911.4, 620.1, 881.1, 619.1, 858.1, 620.6, 857.4, 608.6, 859.4,
         594.1, 861.9, 586.1, 869.4, 573.4, 869.9, 567.6, 868.9, 562.1, 858.4, 555.6, 847.9, 552.1, 838.9, 550.6, 824.6,
         550.6],
        [199.4, 550.6, 185.1, 550.6, 176.1, 552.1, 165.6, 555.6, 155.1, 562.1, 154.6, 572.9, 162.1, 586.1, 164.6, 594.6,
         166.6, 611.1, 165.9, 620.6, 142.9, 619.1, 112.6, 620.1, 86.1, 624.6, 47.1, 635.1, 43.9, 617.4, 44.4, 615.1,
         29.4, 618.1, 7.6, 619.1, 13.1, 644.9, 18.1, 660.9, 55.1, 753.9, 68.6, 781.6, 73.1, 795.1, 74.6, 805.6, 74.1,
         846.4, 75.1, 865.9, 79.6, 892.4, 97.1, 959.6, 98.1, 980.4, 96.6, 986.9, 132.9, 985.4, 151.1, 987.4, 177.4,
         987.9, 209.4, 993.9, 212.9, 977.4, 214.9, 959.1, 219.9, 938.1, 228.9, 913.1, 240.4, 886.4, 248.4, 860.4, 255.4,
         810.1, 264.4, 770.6, 276.4, 738.6, 296.9, 691.4, 309.4, 647.9, 313.4, 628.1, 305.1, 624.1, 303.4, 622.1, 301.6,
         633.9, 298.9, 642.1, 265.4, 633.4, 276.4, 601.1, 205.6, 585.6, 213.9, 554.9, 213.9, 552.6],
        [172.1, 501.6, 172.6, 503.4, 175.9, 504.9, 177.6, 507.4, 180.4, 505.9, 176.4, 502.1],
        [763.4, 476.6, 745.1, 476.1, 724.6, 477.6, 709.1, 476.1, 686.1, 471.6, 661.4, 461.1, 646.6, 458.1, 637.9, 454.6,
         623.1, 455.1, 618.1, 458.1, 613.1, 464.1, 610.6, 471.6, 609.1, 479.6, 609.6, 502.9, 613.6, 517.1, 614.6, 527.9,
         622.1, 549.1, 625.1, 564.1, 625.6, 579.4, 621.1, 600.6, 620.1, 614.4, 667.9, 608.4, 666.4, 577.1, 669.9, 560.1,
         672.9, 552.1, 677.9, 543.6, 686.6, 534.4, 691.6, 530.9, 704.6, 525.4, 719.6, 522.9, 756.9, 523.9, 760.4,
         492.6],
        [260.6, 476.6, 263.6, 492.6, 267.1, 523.9, 304.4, 522.9, 319.4, 525.4, 332.4, 530.9, 337.4, 534.4, 346.1, 543.6,
         351.1, 552.1, 354.1, 560.1, 357.6, 577.1, 356.1, 608.4, 403.9, 614.4, 402.9, 600.6, 398.4, 579.4, 398.9, 564.1,
         401.9, 549.1, 409.4, 527.9, 410.4, 517.1, 414.4, 502.9, 414.9, 479.6, 413.4, 471.6, 410.9, 464.1, 405.9, 458.1,
         400.9, 455.1, 386.1, 454.6, 377.4, 458.1, 362.6, 461.1, 337.9, 471.6, 314.9, 476.1, 299.4, 477.6, 278.9,
         476.1],
        [490.1, 430.1, 491.6, 449.9, 488.9, 443.6, 486.6, 445.6, 486.6, 449.9, 489.1, 458.4, 493.9, 453.4, 498.1, 455.4,
         508.9, 455.9, 510.1, 460.9, 513.4, 461.4, 515.1, 455.9, 525.9, 455.4, 530.1, 453.4, 531.9, 454.4, 532.6, 452.4,
         533.6, 453.4, 532.1, 455.4, 534.6, 458.4, 535.4, 457.9, 537.4, 445.1, 535.1, 441.6, 532.6, 450.1, 533.9, 430.1,
         531.1, 430.6, 528.6, 434.6, 527.6, 439.9, 522.9, 444.1, 518.9, 441.9, 517.4, 435.6, 514.9, 433.1, 513.6, 434.1,
         513.4, 431.6, 512.4, 437.1, 510.6, 436.1, 510.1, 437.6, 509.9, 433.6, 508.1, 433.6, 505.6, 436.6, 504.1, 442.4,
         502.9, 443.6, 500.1, 443.6, 498.4, 442.4, 492.4, 430.1],
        [755.1, 445.6, 766.6, 448.9, 779.9, 448.4, 786.4, 451.4, 791.1, 457.4, 790.1, 458.4, 794.9, 461.4, 801.6, 468.1,
         804.6, 474.6, 804.1, 483.9, 807.4, 483.9, 807.6, 484.9, 813.4, 483.9, 814.6, 485.1, 814.1, 486.4, 816.4, 486.9,
         822.1, 478.9, 829.4, 481.4, 843.1, 492.6, 847.6, 500.4, 849.4, 499.9, 849.6, 500.9, 851.6, 501.1, 845.6, 503.6,
         843.6, 505.6, 845.1, 507.4, 852.4, 502.4, 852.1, 500.9, 863.4, 500.4, 863.4, 498.1, 859.4, 500.1, 853.6, 500.1,
         853.4, 497.6, 849.4, 491.6, 840.6, 487.1, 824.4, 475.4, 824.4, 472.1, 809.9, 457.4, 804.9, 449.1, 802.4, 447.9,
         802.4, 445.6, 803.9, 444.4, 807.1, 447.4, 828.4, 456.9, 837.6, 465.9, 838.9, 465.9, 843.4, 460.4, 842.9, 458.6,
         840.6, 457.6, 835.9, 451.6, 832.6, 451.1, 830.9, 448.6, 808.1, 445.1, 804.6, 443.1, 805.4, 442.1, 798.4, 435.4,
         791.4, 422.6, 786.9, 418.9, 783.9, 413.6, 781.6, 415.1, 778.1, 426.9, 775.6, 428.1, 772.4, 432.1, 762.6,
         438.1],
        [242.4, 413.6, 239.6, 413.6, 237.1, 416.1, 226.6, 433.9, 219.6, 441.1, 219.4, 443.1, 215.4, 445.1, 193.6, 448.6,
         190.6, 450.6, 189.9, 453.6, 186.1, 453.6, 183.6, 457.4, 181.1, 458.6, 180.6, 460.4, 185.1, 465.9, 186.4, 465.9,
         192.9, 459.9, 193.6, 457.9, 203.9, 453.9, 220.4, 444.9, 221.6, 447.1, 219.1, 449.1, 218.6, 451.4, 211.6, 460.4,
         208.1, 462.6, 199.6, 472.1, 199.6, 475.4, 183.4, 487.1, 177.1, 489.6, 173.1, 493.1, 168.9, 500.1, 165.6, 500.6,
         160.6, 498.1, 160.6, 500.4, 176.4, 500.4, 177.4, 496.6, 188.1, 485.9, 199.1, 479.4, 201.9, 478.9, 203.9, 480.4,
         204.6, 483.4, 207.6, 486.9, 209.9, 486.4, 209.4, 485.1, 210.6, 483.9, 214.1, 484.9, 219.9, 483.9, 219.4, 474.6,
         222.4, 468.1, 229.1, 461.4, 233.9, 458.4, 232.9, 457.1, 237.1, 452.4, 244.1, 448.4, 252.9, 448.9, 263.4, 445.4,
         261.4, 438.6, 251.1, 432.6, 245.9, 427.4],
        [608.1, 326.1, 608.6, 368.4, 606.1, 399.4, 617.4, 402.4, 630.4, 407.9, 662.9, 429.9, 660.9, 420.9, 660.9, 401.6,
         659.4, 387.1, 654.4, 361.6, 649.4, 348.9, 644.9, 327.6, 622.6, 328.1],
        [415.9, 326.1, 401.4, 328.1, 379.1, 327.6, 374.6, 348.9, 368.1, 368.1, 365.1, 384.6, 363.1, 401.6, 363.1, 421.4,
         361.1, 429.9, 393.6, 407.9, 406.6, 402.4, 417.9, 399.4, 416.4, 372.1, 414.9, 363.4, 416.4, 340.4],
    ],
    200: [
        [553.9, 488.6, 543.1, 489.1, 535.1, 493.1, 530.1, 498.6, 527.1, 505.1, 526.1, 522.4, 528.1, 552.9, 523.6, 578.4,
         514.1, 598.1, 515.1, 601.9, 518.6, 604.4, 530.1, 600.9, 532.4, 601.4, 533.6, 603.6, 534.1, 613.9, 537.1, 617.4,
         540.4, 615.4, 545.4, 605.1, 547.1, 603.9, 551.1, 605.1, 553.1, 612.9, 556.6, 616.9, 561.4, 615.4, 561.9, 607.6,
         564.6, 600.9, 567.4, 601.4, 574.6, 607.4, 577.9, 607.4, 579.4, 605.4, 579.4, 602.6, 576.9, 597.4, 576.9, 592.1,
         579.1, 590.9, 585.9, 591.4, 587.9, 588.4, 581.4, 572.9, 576.4, 540.4, 575.4, 520.6, 570.9, 504.6, 563.4, 493.6,
         560.4, 491.1],
        [470.1, 488.6, 463.6, 491.1, 460.6, 493.6, 453.1, 504.6, 448.6, 520.6, 447.6, 540.4, 442.6, 572.9, 436.1, 588.4,
         438.1, 591.4, 444.9, 590.9, 447.1, 592.1, 447.1, 597.4, 444.6, 602.6, 444.6, 605.4, 446.1, 607.4, 449.4, 607.4,
         456.6, 601.4, 459.4, 600.9, 462.1, 607.6, 462.6, 615.4, 467.4, 616.9, 470.9, 612.9, 472.9, 605.1, 476.9, 603.9,
         478.6, 605.1, 483.6, 615.4, 486.9, 617.4, 489.9, 613.9, 490.4, 603.6, 491.6, 601.4, 493.9, 600.9, 505.4, 604.4,
         508.9, 601.9, 509.9, 598.1, 500.4, 578.4, 495.9, 552.9, 497.9, 522.4, 496.9, 505.1, 493.9, 498.6, 488.9, 493.1,
         480.9, 489.1],
        [765.4, 463.6, 759.9, 462.6, 747.1, 463.1, 712.4, 468.6, 692.1, 468.6, 685.1, 467.6, 675.6, 464.1, 666.6, 458.1,
         644.9, 439.6, 633.6, 432.1, 626.4, 423.4, 624.4, 417.1, 620.4, 410.1, 615.9, 407.1, 611.1, 408.1, 608.6, 411.1,
         606.1, 422.4, 603.4, 425.6, 599.6, 424.1, 591.9, 417.6, 588.1, 417.1, 585.6, 418.6, 585.6, 423.9, 590.6, 432.6,
         591.1, 436.9, 589.4, 440.1, 584.1, 440.1, 572.4, 434.1, 568.6, 434.1, 566.6, 437.6, 567.1, 440.4, 574.1, 450.6,
         575.6, 456.9, 574.9, 458.1, 570.4, 459.1, 560.9, 457.6, 556.6, 459.1, 555.6, 461.6, 556.1, 464.4, 565.4, 470.9,
         569.1, 475.6, 567.9, 478.6, 559.6, 481.1, 558.1, 482.6, 558.1, 484.9, 560.6, 488.4, 565.9, 488.4, 574.4, 490.9,
         582.1, 495.6, 592.6, 507.6, 609.6, 533.1, 615.1, 546.1, 616.1, 563.9, 609.1, 600.1, 608.6, 615.9, 619.9, 614.4,
         620.9, 600.6, 625.4, 579.4, 623.9, 557.6, 620.4, 544.1, 614.4, 527.9, 613.4, 517.1, 609.4, 502.9, 608.9, 479.6,
         610.4, 471.6, 612.9, 464.1, 618.1, 457.9, 623.1, 454.9, 637.9, 454.4, 646.6, 457.9, 661.4, 460.9, 675.1, 467.4,
         691.6, 472.9, 724.6, 477.4, 745.1, 475.9, 763.9, 476.4],
        [258.6, 463.6, 260.1, 476.4, 278.9, 475.9, 299.4, 477.4, 332.4, 472.9, 348.9, 467.4, 362.6, 460.9, 377.4, 457.9,
         386.1, 454.4, 400.9, 454.9, 405.9, 457.9, 411.1, 464.1, 413.6, 471.6, 415.1, 479.6, 414.6, 502.9, 410.6, 517.1,
         409.6, 527.9, 403.6, 544.1, 400.1, 557.6, 398.6, 579.4, 403.1, 600.6, 404.1, 614.4, 415.4, 615.9, 414.9, 600.1,
         407.9, 563.9, 408.9, 546.1, 412.4, 537.1, 419.9, 524.1, 431.4, 507.6, 441.9, 495.6, 449.6, 490.9, 458.1, 488.4,
         463.4, 488.4, 465.9, 484.9, 465.9, 482.6, 464.4, 481.1, 456.1, 478.6, 454.9, 475.6, 458.6, 470.9, 467.9, 464.4,
         468.4, 461.6, 467.4, 459.1, 464.4, 457.6, 453.6, 459.1, 449.1, 458.1, 448.4, 456.9, 449.9, 450.6, 456.9, 440.4,
         457.4, 437.6, 455.4, 434.1, 451.6, 434.1, 439.9, 440.1, 434.6, 440.1, 432.9, 436.9, 433.4, 432.6, 438.4, 423.9,
         438.4, 418.6, 435.9, 417.1, 432.1, 417.6, 424.4, 424.1, 420.6, 425.6, 417.9, 422.4, 415.4, 411.1, 412.9, 408.1,
         408.1, 407.1, 403.6, 410.1, 399.6, 417.1, 397.6, 423.4, 390.4, 432.1, 379.1, 439.6, 357.4, 458.1, 348.4, 464.1,
         338.9, 467.6, 331.9, 468.6, 311.6, 468.6, 276.9, 463.1, 264.1, 462.6],
    ],
    220: [
        [869.1, 562.6, 870.1, 567.6, 869.6, 573.4, 862.1, 586.1, 859.6, 594.1, 857.6, 608.6, 858.1, 620.4, 881.1, 618.9,
         911.4, 619.9, 937.9, 624.4, 976.9, 634.9, 977.9, 624.6, 976.4, 624.4, 978.9, 615.1, 949.1, 610.1, 924.6, 602.6,
         895.6, 584.1],
        [154.9, 562.6, 128.4, 584.1, 99.4, 602.6, 74.9, 610.1, 45.1, 615.1, 47.6, 624.4, 46.1, 624.6, 47.1, 634.9, 86.1,
         624.4, 112.6, 619.9, 142.9, 618.9, 165.9, 620.4, 166.4, 611.1, 164.4, 594.6, 161.9, 586.1, 154.4, 572.9],
        [644.6, 327.1, 648.1, 338.6, 649.6, 348.9, 654.6, 361.6, 660.6, 394.6, 661.1, 420.9, 663.6, 430.4, 683.1, 441.9,
         694.1, 446.4, 707.1, 449.9, 732.6, 452.4, 776.4, 451.4, 786.4, 455.4, 789.1, 457.9, 790.4, 456.9, 786.4, 451.6,
         779.9, 448.6, 766.6, 449.1, 754.9, 445.9, 762.6, 437.9, 772.4, 431.9, 776.9, 426.6, 760.9, 386.6, 751.9, 368.1,
         737.9, 344.1, 711.4, 305.6, 676.4, 320.1],
        [379.4, 327.1, 347.6, 320.1, 312.6, 305.6, 286.1, 344.1, 272.1, 368.1, 263.1, 386.6, 246.6, 427.6, 251.1, 432.4,
         261.6, 438.6, 263.6, 445.4, 252.9, 449.1, 244.1, 448.6, 237.1, 452.6, 233.6, 456.9, 234.9, 457.9, 237.6, 455.4,
         247.6, 451.4, 291.4, 452.4, 316.9, 449.9, 328.4, 446.9, 340.9, 441.9, 360.4, 430.4, 362.9, 421.4, 363.4, 394.6,
         367.9, 368.1, 374.4, 348.9, 375.9, 338.6],
    ],
}

FACE_THIN = [
    [730.4, 600.1, 585.1, 606.6, 584.9, 604.6, 572.1, 596.1, 524.9, 609.1, 505.1, 610.1, 440.1, 799.6, 480.1, 1000.4,
     650.4, 1000.4, 700.4, 800.9, 713.9, 708.6, 726.4, 670.9, 731.4, 630.9, 727.9, 618.4],
    [899.1, 524.1, 890.1, 527.6, 881.6, 534.6, 882.6, 621.9, 893.1, 629.4, 914.4, 629.9, 921.4, 625.9, 927.9, 619.9,
     936.4, 605.9, 941.4, 586.4, 940.9, 565.6, 937.4, 552.1, 932.9, 542.6, 923.4, 531.1, 911.4, 524.6],
]


if __name__ == '__main__':
    raise SystemExit(main())
