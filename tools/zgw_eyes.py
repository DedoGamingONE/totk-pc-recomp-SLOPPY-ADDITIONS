"""ZGW's eye maps for Zelda redrawn at 4x with clean shape edges, from the player's own ZGW files.

ZGW ships each eye colour (ZeldaV3_Eyeball_L_Alb.0..20, the same for R) as a 128x128 map: a flat background, a round
iris and a pupil, which is round in most, a slit in one, with a heart over it in another. In the Pause-Menu close-up
an iris covers about 50 texels and shows its pixel steps. A plain upscale only blurs those steps, so the shapes are
redrawn instead:

- the iris disk and a round pupil are measured as circles: along 360 rays from the centre, the radius where the colour
  changes most (sub-pixel), fitted by least squares, and drawn analytically with a one-pixel anti-aliased edge;
- a pupil that is no circle but an ellipse (the slit) is fitted as one (a direct least-squares ellipse fit on the same
  edge points); any other shape, and a flat shape over the pupil (the heart), is measured along 720 rays as the radius
  where the colour crosses half-way from the shape's colour to its surroundings, median-smoothed over neighbouring
  rays; both are filled at 16 samples per pixel;
- the colour inside each shape is ZGW's own: extended past the shape's edge and upscaled with Lanczos, so the iris
  keeps its gradients and fibres and no colour bleeds across an edge.

A map whose background is not one flat colour (the sunburst variant) gets the Lanczos upscale only. Nothing here holds
ZGW pixels: every measurement is made on the player's file.
"""
from __future__ import annotations

import numpy as np

import imgops

SCALE = 4


def _lum(c: np.ndarray) -> np.ndarray:
    return c[..., 0] * 0.299 + c[..., 1] * 0.587 + c[..., 2] * 0.114


def _sample(field: np.ndarray, x: np.ndarray, y: np.ndarray) -> np.ndarray:
    """Bilinear samples of field at (x, y), clamped to its edges."""
    h, w = field.shape
    x = np.clip(x, 0, w - 1.001)
    y = np.clip(y, 0, h - 1.001)
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    fx, fy = x - x0, y - y0
    f = field
    return (f[y0, x0] * (1 - fx) * (1 - fy) + f[y0, x0 + 1] * fx * (1 - fy) + f[y0 + 1, x0] * (1 - fx) * fy +
            f[y0 + 1, x0 + 1] * fx * fy)


def _rays(cx: float, cy: float, r0: float, r1: float, n: int, step: float):
    rs = np.arange(r0, r1, step)
    th = np.linspace(0, 2 * np.pi, n, endpoint=False)
    return th, rs, cx + np.cos(th)[:, None] * rs[None], cy + np.sin(th)[:, None] * rs[None]


def _edge_radii(field, cx, cy, r0, r1, rising=True, n=360):
    """Per ray, the radius in [r0, r1] where field changes most in the given direction, and that change."""
    th, rs, x, y = _rays(cx, cy, r0, r1, n, 0.125)
    d = np.diff(_sample(field, x, y), axis=1) * (1 if rising else -1)
    k = d.argmax(1)
    return th, rs[k] + 0.0625, d[np.arange(n), k]


def _crossing_radii(field, cx, cy, rmax, level, n=720, win=3):
    """Per ray, the first radius where field rises past level (interpolated), median-smoothed over 2 * win + 1 rays."""
    th, rs, x, y = _rays(cx, cy, 0.3, rmax, n, 1 / 16)
    v = _sample(field, x, y)
    above = v > level
    k = np.where(above.any(1), above.argmax(1), len(rs) - 1)
    k0 = np.maximum(k - 1, 0)
    v0, v1 = v[np.arange(n), k0], v[np.arange(n), k]
    t = np.clip((level - v0) / np.maximum(v1 - v0, 1e-6), 0, 1)
    r = rs[k0] + t * (rs[k] - rs[k0])
    pad = np.r_[r[-win:], r, r[:win]]
    return th, np.array([np.median(pad[i:i + 2 * win + 1]) for i in range(n)])


def _fit_circle(th, r, strength, cx, cy):
    """Least-squares circle through the stronger edge points (outliers dropped); also the median distance of all
    points from it, which tells a circle from another shape."""
    x, y = cx + np.cos(th) * r, cy + np.sin(th) * r
    keep = strength >= np.percentile(strength, 40)
    for _ in range(4):
        a = np.c_[2 * x[keep], 2 * y[keep], np.ones(keep.sum())]
        (ox, oy, e), *_ = np.linalg.lstsq(a, x[keep] ** 2 + y[keep] ** 2, rcond=None)
        rad = np.sqrt(e + ox * ox + oy * oy)
        res = np.abs(np.hypot(x - ox, y - oy) - rad)
        keep = keep & (res < max(0.75, np.percentile(res[keep], 80)))
    return ox, oy, rad, float(np.median(res))


def _fit_ellipse(x, y):
    """The conic a x^2 + b xy + c y^2 + d x + e y + f = 0 that is an ellipse through the points, least squares (the
    direct fit of Fitzgibbon, Pilu and Fisher in Halir and Flusser's stable form), and the median distance of the
    points from it (first-order); None when no ellipse fits."""
    d1 = np.c_[x * x, x * y, y * y]
    d2 = np.c_[x, y, np.ones_like(x)]
    s1, s2, s3 = d1.T @ d1, d1.T @ d2, d2.T @ d2
    t = -np.linalg.solve(s3, s2.T)
    m = s1 + s2 @ t
    m = np.array([m[2] / 2, -m[1], m[0] / 2])
    _, vec = np.linalg.eig(m)
    vec = np.real(vec)
    cond = 4 * vec[0] * vec[2] - vec[1] ** 2
    if not (cond > 0).any():
        return None, np.inf
    a1 = vec[:, np.argmax(cond > 0)]
    conic = np.r_[a1, t @ a1]
    a, b, c, d, e, f = conic
    val = a * x * x + b * x * y + c * y * y + d * x + e * y + f
    gx, gy = 2 * a * x + b * y + d, b * x + 2 * c * y + e
    return conic, float(np.median(np.abs(val) / np.maximum(np.hypot(gx, gy), 1e-9)))


def _conic_alpha(conic, cx, cy, h, w):
    """The inside of the ellipse conic (the side holding (cx, cy)), at 4 x 4 samples per output pixel."""
    a, b, c, d, e, f = conic
    sign = np.sign(a * cx * cx + b * cx * cy + c * cy * cy + d * cx + e * cy + f)
    x, y = _grid(h, w, 4)
    inside = (sign * (a * x * x + b * x * y + c * y * y + d * x + e * y + f) > 0).astype(np.float32)
    return inside.reshape(h * SCALE, 4, w * SCALE, 4).mean((1, 3))


def _grid(h: int, w: int, sub: int = 1):
    """Texel coordinates of the 4x map's pixel centres (sub x sub samples each)."""
    n = SCALE * sub
    ys, xs = np.mgrid[0:h * n, 0:w * n]
    return (xs + 0.5) / n - 0.5, (ys + 0.5) / n - 0.5


def _circle_alpha(cx, cy, rad, h, w):
    x, y = _grid(h, w)
    return np.clip(0.5 - (np.hypot(x - cx, y - cy) - rad) * SCALE, 0, 1).astype(np.float32)


def _star_alpha(th, r, cx, cy, h, w):
    """The shape whose edge lies at radius r(th) from (cx, cy), at 4 x 4 samples per output pixel."""
    x, y = _grid(h, w, 4)
    ang = np.mod(np.arctan2(y - cy, x - cx), 2 * np.pi)
    edge = np.interp(ang, np.r_[th, 2 * np.pi], np.r_[r, r[0]])
    inside = (np.hypot(x - cx, y - cy) < edge).astype(np.float32)
    return inside.reshape(h * SCALE, 4, w * SCALE, 4).mean((1, 3))


def _down(a: np.ndarray, h: int, w: int) -> np.ndarray:
    return a.reshape(h, a.shape[0] // h, w, a.shape[1] // w).mean((1, 3))


def _fill_holes(m: np.ndarray) -> np.ndarray:
    lab, n = imgops.label(~m)
    edge = set(np.unique(np.r_[lab[0], lab[-1], lab[:, 0], lab[:, -1]]))
    return m | ~np.isin(lab, list(edge))


def _biggest(m: np.ndarray, near: tuple[float, float] | None = None) -> np.ndarray:
    lab, n = imgops.label(m)
    if n == 0:
        return m
    if near is not None:
        hit = lab[int(round(near[1])), int(round(near[0]))]
        if hit:
            return lab == hit
    counts = np.bincount(lab.ravel())
    counts[0] = 0
    return lab == counts.argmax()


def _extend(rgb: np.ndarray, known: np.ndarray) -> np.ndarray:
    """rgb with the pixels outside known replaced by the known colours around them (widening Gaussian means)."""
    k = known.astype(np.float32)
    num = imgops.gaussian(rgb * k[..., None], 1.5)
    den = imgops.gaussian(k, 1.5)[..., None]
    for s in (3, 6, 12, 24, 48):
        thin = den < 0.02
        if not thin.any():
            break
        num = np.where(thin, imgops.gaussian(rgb * k[..., None], s), num)
        den = np.where(thin, imgops.gaussian(k, s)[..., None], den)
    return np.where(known[..., None], rgb, num / np.maximum(den, 1e-6))


def _up(rgb: np.ndarray) -> np.ndarray:
    h, w = rgb.shape[:2]
    return imgops.resize_up(rgb, w * SCALE, h * SCALE, "lanczos")


def redraw(img: np.ndarray) -> tuple[np.ndarray, str]:
    """An eye map (h x w x 3 or 4, uint8) at 4x, and what was drawn. Alpha, which ZGW leaves opaque apart from a few
    compression specks, comes out opaque."""
    rgb = img[..., :3].astype(np.float32)
    h, w = rgb.shape[:2]
    out_alpha = np.full((h * SCALE, w * SCALE, 1), 255, np.float32)
    border = np.concatenate([rgb[0], rgb[-1], rgb[:, 0], rgb[:, -1]])
    bg = np.median(border, 0)
    if np.median(np.linalg.norm(border - bg, axis=-1)) >= 6:
        up = np.clip(_up(rgb) + 0.5, 0, 255)
        return np.concatenate([up, out_alpha], 2).astype(np.uint8), "background not flat: upscaled only"
    yy, xx = np.mgrid[0:h, 0:w]
    dbg = np.linalg.norm(rgb - bg, axis=-1)
    disk = _fill_holes(_biggest(dbg > 24))
    ys, xs = np.nonzero(disk)
    cx, cy, r0 = xs.mean(), ys.mean(), np.sqrt(disk.sum() / np.pi)
    th, r, s = _edge_radii(dbg, cx, cy, 0.8 * r0, 1.2 * r0, rising=False)
    cx, cy, rad, _ = _fit_circle(th, r, s, cx, cy)
    rr = np.hypot(xx - cx, yy - cy)
    a_disk = _circle_alpha(cx, cy, rad, h, w)[..., None]
    iris_known = rr < rad - 1.5
    did = [f"iris r={rad:.2f}"]

    lum = _lum(rgb)
    ring = (rr > 0.6 * rad) & (rr < 0.9 * rad)
    iris_col = np.median(rgb[ring], 0)
    inner = rr < 0.55 * rad
    pc = np.median(rgb[inner & (lum <= np.percentile(lum[inner], 10))], 0)
    dp = np.linalg.norm(rgb - pc, axis=-1)

    # a flat shape over the pupil: a compact, flat patch far from both the pupil and the iris colour
    over = None
    far = (rr < 0.8 * rad) & (dp > 100) & (np.linalg.norm(rgb - iris_col, axis=-1) > 100)
    if far.sum() > 150:
        comp = _biggest(far)
        mean = imgops.gaussian(rgb, 0.8)
        var = np.linalg.norm(imgops.gaussian(rgb * rgb, 0.8) - mean * mean, axis=-1)
        core = imgops.erode_box(comp, 5)
        if comp.sum() > 150 and core.sum() > 0.4 * comp.sum() and np.median(var[imgops.erode_box(comp, 3)]) < 20:
            oc = np.median(rgb[comp], 0)
            do = np.linalg.norm(rgb - oc, axis=-1)
            around = imgops.dilate_disk(comp, 3) & ~imgops.dilate_disk(comp, 1)
            oy, ox = np.argwhere(core).mean(0)
            th_o, r_o = _crossing_radii(do, ox, oy, np.sqrt(comp.sum() / np.pi) * 2.0, 0.5 * np.median(do[around]))
            a_o = _star_alpha(th_o, r_o, ox, oy, h, w)
            over = (a_o, _down(a_o, h, w))
            did.append("overlay shape")
    # what the overlay covers, with a texel more: ZGW's soft edge around it holds its colour
    hidden = imgops.dilate_disk(over[1] > 0.02, 1).astype(bool) if over else np.zeros((h, w), bool)

    # the pupil: a circle when the edge points fit one, else the shape they draw
    pupil = None
    th, r, s = _edge_radii(dp, cx, cy, 0.1 * rad, 0.85 * rad)
    ex, ey = cx + np.cos(th) * r, cy + np.sin(th) * r
    ok = ~hidden[np.clip(np.round(ey).astype(int), 0, h - 1), np.clip(np.round(ex).astype(int), 0, w - 1)]
    if ok.sum() > 90 and np.median(s[ok]) > 4:
        px, py, pr, res = _fit_circle(th[ok], r[ok], s[ok], cx, cy)
        strong = ok & (s >= np.percentile(s[ok], 30))
        conic, eres = (None, np.inf) if res < 0.6 else _fit_ellipse(ex[strong], ey[strong])
        if res < 0.6:
            pupil = _circle_alpha(px, py, pr, h, w)
            did.append(f"pupil r={pr:.2f}")
        elif conic is not None and eres < 0.6:
            pupil = _conic_alpha(conic, cx, cy, h, w)
            did.append("pupil ellipse")
        else:
            outer = np.median(dp[(rr > 0.6 * rad) & (rr < 0.8 * rad)])
            core = _biggest(dp < 0.25 * outer, near=(cx, cy))
            qy, qx = np.argwhere(core).mean(0)
            th_p, r_p = _crossing_radii(dp, qx, qy, 0.7 * rad, 0.5 * outer, win=5)
            pupil = _star_alpha(th_p, r_p, qx, qy, h, w)
            did.append("pupil shape")
    out = _up(_extend(rgb, rr > rad + 1.5)) * (1 - a_disk)
    if pupil is not None:
        p_low = _down(pupil, h, w)
        iris_known &= ~imgops.dilate_disk(p_low > 0.02, 1).astype(bool)   # past the pupil's soft edge too
        # and pupil colour the drawn shape leaves out next to it (the slit's pointed ends beyond its ellipse)
        outer = np.median(dp[(rr > 0.6 * rad) & (rr < 0.8 * rad)])
        near = imgops.dilate_disk(p_low > 0.02, 4).astype(bool)
        iris_known &= ~imgops.dilate_disk(near & (dp < 0.35 * outer), 1).astype(bool)
        p_known = (p_low > 0.98) & ~hidden
    iris_known &= ~hidden
    out = out + _up(_extend(rgb, iris_known)) * a_disk
    if pupil is not None:
        fill = _up(_extend(rgb, p_known)) if p_known.sum() > 4 else np.broadcast_to(pc, out.shape)
        out = out * (1 - pupil[..., None]) + fill * pupil[..., None]
    if over:
        out = out * (1 - over[0][..., None]) + _up(_extend(rgb, over[1] > 0.98)) * over[0][..., None]
    out = np.clip(out + 0.5, 0, 255)
    return np.concatenate([out, out_alpha], 2).astype(np.uint8), ", ".join(did)
