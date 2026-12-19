"""Small numpy image operations for tools that run in the installer's bundled Python (numpy, no OpenCV).

Borders: blurs and filters reflect the image at its edges (cv2's BORDER_REFLECT_101 for blurs, replicate for the
median), so results stay close to OpenCV's where a tool was tuned with it.
"""
from __future__ import annotations

import numpy as np


def _conv1d(a: np.ndarray, k: np.ndarray, axis: int) -> np.ndarray:
    r = len(k) // 2
    pad = [(0, 0)] * a.ndim
    pad[axis] = (r, r)
    p = np.pad(a, pad, mode="reflect")
    n = p.shape[axis] + len(k) - 1
    f = np.fft.rfft(p, n, axis=axis) * np.fft.rfft(k, n).reshape([-1 if i == axis else 1 for i in range(a.ndim)])
    out = np.fft.irfft(f, n, axis=axis)
    sl = [slice(None)] * a.ndim
    sl[axis] = slice(2 * r, 2 * r + a.shape[axis])
    return out[tuple(sl)]


def gaussian(a: np.ndarray, sigma: float) -> np.ndarray:
    """Gaussian blur over the first two axes (float32)."""
    a = np.asarray(a, np.float32)
    if sigma <= 0:
        return a
    r = max(1, int(np.ceil(4 * sigma)))
    r = min(r, min(a.shape[:2]) - 1)
    x = np.arange(-r, r + 1, dtype=np.float64)
    k = np.exp(-x * x / (2 * sigma * sigma))
    k /= k.sum()
    return _conv1d(_conv1d(a, k, 0), k, 1).astype(np.float32)


def box_sum(m: np.ndarray, r: int) -> np.ndarray:
    """Sum over a (2r+1)^2 window, zero outside the image (integral image)."""
    p = np.pad(m.astype(np.int64), r + 1)
    c = p.cumsum(0).cumsum(1)
    h, w = m.shape
    s = 2 * r + 1
    return c[s:s + h, s:s + w] - c[0:h, s:s + w] - c[s:s + h, 0:w] + c[0:h, 0:w]


def erode_box(m: np.ndarray, size: int) -> np.ndarray:
    """Binary erosion by a size x size square (outside the image counts as set, as cv2's default border)."""
    r = size // 2
    p = np.pad(m.astype(np.uint8), r, mode="edge")
    return (box_sum(p, r)[r:-r, r:-r] == size * size).astype(np.uint8)


def dilate_disk(m: np.ndarray, r: int) -> np.ndarray:
    """Binary dilation by a disk of radius r."""
    y, x = np.mgrid[-r:r + 1, -r:r + 1]
    disk = ((x * x + y * y) <= r * r + r).astype(np.float32)
    h, w = m.shape
    H, W = h + 2 * r, w + 2 * r
    f = np.fft.irfft2(np.fft.rfft2(m.astype(np.float32), (H, W)) * np.fft.rfft2(disk, (H, W)), (H, W))
    return (f[r:r + h, r:r + w] > 0.5).astype(np.uint8)


def median(a: np.ndarray, size: int) -> np.ndarray:
    """Median over a size x size window of a 2-D uint8 image, edges replicated. Memory grows with size^2: meant for
    crops."""
    r = size // 2
    p = np.pad(a, r, mode="edge")
    h, w = a.shape
    win = np.lib.stride_tricks.sliding_window_view(p, (size, size))[:h, :w]
    return np.median(win.reshape(h, w, -1), axis=2).astype(np.uint8)


def label(m: np.ndarray) -> tuple[np.ndarray, int]:
    """8-connected components of a binary image: (labels 1..n, n)."""
    h, w = m.shape
    lab = np.where(m > 0, np.arange(1, h * w + 1, dtype=np.int64).reshape(h, w), 0)
    on = m > 0
    while True:
        p = np.pad(lab, 1)
        nb = lab.copy()
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                if dy or dx:
                    np.maximum(nb, p[1 + dy:1 + dy + h, 1 + dx:1 + dx + w], out=nb)
        nb = np.where(on, nb, 0)
        if np.array_equal(nb, lab):
            break
        lab = nb
    ids, inv = np.unique(lab, return_inverse=True)
    inv = inv.reshape(h, w)
    if ids[0] == 0:
        return inv, len(ids) - 1
    return inv + 1, len(ids)


def _weights(n_in: int, n_out: int, kernel, support: float) -> np.ndarray:
    scale = n_in / n_out
    x = (np.arange(n_out) + 0.5) * scale - 0.5
    lo = np.floor(x - support + 1).astype(int)
    taps = int(2 * support)
    idx = lo[:, None] + np.arange(taps)[None, :]
    wts = kernel(x[:, None] - idx)
    wts /= wts.sum(1, keepdims=True)
    W = np.zeros((n_out, n_in), np.float32)
    np.add.at(W, (np.repeat(np.arange(n_out), taps), np.clip(idx, 0, n_in - 1).ravel()), wts.ravel())
    return W


def _cubic(x, a=-0.75):
    x = np.abs(x)
    return np.where(x <= 1, (a + 2) * x ** 3 - (a + 3) * x ** 2 + 1,
                    np.where(x < 2, a * x ** 3 - 5 * a * x ** 2 + 8 * a * x - 4 * a, 0))


def _lanczos3(x):
    return np.where(np.abs(x) < 3, np.sinc(x) * np.sinc(x / 3), 0)


def resize_up(a: np.ndarray, w: int, h: int, kind: str = "cubic") -> np.ndarray:
    """Enlarge (or keep) a 2-D or 3-D float image with a cubic or Lanczos-3 filter."""
    kern, sup = (_cubic, 2.0) if kind == "cubic" else (_lanczos3, 3.0)
    Wy = _weights(a.shape[0], h, kern, sup)
    Wx = _weights(a.shape[1], w, kern, sup)
    a = np.asarray(a, np.float32)
    if a.ndim == 2:
        return Wy @ a @ Wx.T
    return np.stack([Wy @ a[..., c] @ Wx.T for c in range(a.shape[2])], 2)


def half(a: np.ndarray) -> np.ndarray:
    """Halve each side (a side of 1 stays 1) by averaging."""
    a = np.asarray(a, np.float32)
    if a.shape[0] > 1:
        a = 0.5 * (a[0::2][: a.shape[0] // 2] + a[1::2][: a.shape[0] // 2])
    if a.shape[1] > 1:
        a = 0.5 * (a[:, 0::2][:, : a.shape[1] // 2] + a[:, 1::2][:, : a.shape[1] // 2])
    return a


def _neighbours(a: np.ndarray) -> list[np.ndarray]:
    """The 3x3 neighbourhood of every pixel as nine shifted copies, edges replicated."""
    p = np.pad(a, ((1, 1), (1, 1)) + ((0, 0),) * (a.ndim - 2), mode="edge")
    h, w = a.shape[:2]
    return [p[1 + dy:1 + dy + h, 1 + dx:1 + dx + w] for dy in (-1, 0, 1) for dx in (-1, 0, 1)]


_LUMA = np.array([0.299, 0.587, 0.114], np.float32)


def _extreme(lum: np.ndarray, col: np.ndarray, n: int, pick) -> tuple[np.ndarray, np.ndarray]:
    """n passes of a 3x3 minimum (pick=np.argmin) or maximum of lum, carrying the colour of the pixel that holds it,
    so the result is a colour that exists in the image rather than a mix of per-channel extremes."""
    for _ in range(n):
        L = np.stack(_neighbours(lum), 0)
        C = np.stack(_neighbours(col), 0)
        i = pick(L, 0)
        lum = np.take_along_axis(L, i[None], 0)[0]
        col = np.take_along_axis(C, i[None, ..., None], 0)[0]
    return lum, col


def thin_lines(src: np.ndarray, edge: float) -> np.ndarray:
    """Texels on a line at most two texels wide that differs from its surroundings by more than `edge`: the darkness
    a 3x3 closing removes, or the brightness a 3x3 opening removes, grown by one texel so the whole line is covered.
    Such a line has no flat inside for a crisp edge to bound; it is a stroke, and sharpening its two sides separately
    breaks it into blobs and specks. Returns a float32 0/1 mask of the source's size."""
    lum = src[..., :3] @ _LUMA if src.shape[2] >= 3 else src[..., 0]
    hi = np.max(np.stack(_neighbours(lum), 0), 0)
    lo = np.min(np.stack(_neighbours(lum), 0), 0)
    closing = np.min(np.stack(_neighbours(hi), 0), 0)
    opening = np.max(np.stack(_neighbours(lo), 0), 0)
    m = ((closing - lum) > edge) | ((lum - opening) > edge)
    return np.max(np.stack(_neighbours(m.astype(np.float32)), 0), 0)


def upscale_crisp(img: np.ndarray, scale: int, edge: float = 24.0, strokes: bool = False) -> np.ndarray:
    """Enlarge a painted RGB(A) image by an integer scale, keeping hard colour edges about one output pixel wide.

    Lanczos alone draws every edge of the source as a ramp `scale` pixels wide, so a flat shape's outline looks blurred
    at the new size. Near the source's hard edges (neighbouring texels more than `edge` levels apart; ZGW's soft
    shading changes by under 20 per texel, its outlines by 25 to 60) each output pixel is put back between the darkest
    and the lightest colour within about one source texel. Where it falls between them is read from a Gaussian-smoothed
    luminance, so the edge follows a smooth curve instead of the source's texel staircase, then steepened and eased
    with a smoothstep. Both colours are colours of the image (taken whole, not per channel), so no new hue appears at
    a corner where three colours meet. Every output pixel stays inside its source texel's 3x3 range: no ringing or
    halo. With strokes=True, lines at most two texels wide (thin_lines) keep the plain Lanczos enlargement, so a thin
    painted stroke stays one smooth tapering line. Returns float32 of shape (h*scale, w*scale, c)."""
    src = np.asarray(img, np.float32)
    if src.ndim == 2:
        src = src[..., None]
    h, w = src.shape[:2]
    H, W = h * scale, w * scale
    up = resize_up(src, W, H, "lanczos")
    gx = np.abs(np.diff(src, axis=1, append=src[:, -1:])).max(-1)
    gy = np.abs(np.diff(src, axis=0, append=src[-1:])).max(-1)
    near = np.clip(resize_up((np.maximum(gx, gy) > edge).astype(np.float32), W, H, "cubic"), 0, 1)
    lum = up[..., :3] @ _LUMA if up.shape[2] >= 3 else up[..., 0]
    soft = gaussian(lum, 0.8 * scale)
    l_lo, c_lo = _extreme(lum, up, scale + 1, np.argmin)
    l_hi, c_hi = _extreme(lum, up, scale + 1, np.argmax)
    s = 0.5 * scale
    l_lo, l_hi, c_lo, c_hi = gaussian(l_lo, s), gaussian(l_hi, s), gaussian(c_lo, s), gaussian(c_hi, s)
    rng = l_hi - l_lo
    t = np.clip((soft - l_lo) / np.maximum(rng, 1e-3), 0, 1)
    t = np.clip((t - 0.5) * (2.0 * scale) + 0.5, 0, 1)
    t = t * t * (3 - 2 * t)
    sharp = c_lo + t[..., None] * (c_hi - c_lo)
    # weight: near a hard source edge, and only where the local range is itself an edge rather than noise
    wgt = near * np.clip((rng - edge) / edge, 0, 1)
    if strokes:
        wgt = wgt * (1 - np.clip(resize_up(thin_lines(src, edge), W, H, "cubic"), 0, 1))
    wgt = wgt[..., None]
    out = up * (1 - wgt) + sharp * wgt
    nb = _neighbours(src)
    smin = np.repeat(np.repeat(np.min(nb, 0), scale, 0), scale, 1)
    smax = np.repeat(np.repeat(np.max(nb, 0), scale, 0), scale, 1)
    return np.clip(out, smin, smax)
