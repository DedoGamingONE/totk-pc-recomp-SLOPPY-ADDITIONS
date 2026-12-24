"""Fit the shading of Zelda's ZGW face to the port's lighting with cel shading off, in the player's own ZGW models.

ZGW's face mesh (shapes named ZGW_Face_*) stores normals bent toward the viewer, so that cel shading draws the face
flat as in anime: around the nose, cheeks, eyes, mouth and chin they lean 30 to 40 degrees away from the mesh's real
shape (her body's lean about 1 degree). Without cel shading the face then looks flat. This tool turns each stored
normal part of the way (--share, 0 to 1) toward the mesh's own normal: the area-weighted average of the faces around
the vertex, with vertices at the same position (UV seams) welded. The tangent and bitangent are turned by the same
rotation, so the normal map keeps its handedness on both mirrored halves. Vertices whose stored normal points away
from the mesh's (the mouth's inside and the lip edges, about 10 %) are left as ZGW made them.

It also mends the face's ambient-occlusion layout (u1): ZGW lays it out as a mirror image, left on right, except for a
few vertices on her left side, most of them in the eyelid crease, which sit up to 8 texels off. The crease in
ZeldaV3_Head_AO is symmetric, so it bends above her left eye. Those vertices get the mirror of their right-side
partner's u1.

Only floats inside the face's vertex buffer change, in place: the file keeps its layout and its decompressed size, so
the game's resource size table still fits. Models without a ZGW face are not written.

File format. A .bfres.mc is an MCPK header (magic, version bytes 1 1 0 0, a u32 of flags whose low four bits give a
shift and whose upper bits the decompressed size, rounded up to 4 KiB, >> shift) followed by one zstd frame without
its four magic bytes, as TkSharp's BfresMcCodec (MIT) reads and writes it. Inside, a BFRES v10: header +0xB0 points to
the buffer section {u32, u32 size, u64 offset}; the offset starts the data every vertex and index buffer offset counts
from. An FSHP block: +0x08 name, +0x10 its FVTX, +0x18 its meshes (level of detail 0 first: +0x20 u32 index buffer
offset, +0x24 primitive type, 3 = triangles, +0x28 index format, 1 = u16, 2 = u32, +0x2C index count, +0x30 first
vertex). An FVTX block: +0x08 the attributes (0x10 each: u64 name, u16 format at +8, u16 offset at +0xC, u16 buffer at
+0xE), +0x38 the strides (0x10 each, u32), +0x48 u32 buffer 0's offset, +0x4C u8 attribute count, +0x50 u32 vertex
count. A name is a u16 length and its characters. Formats used: 0x1805 three floats, 0x1705 two floats.

    python tools/zgw_face.py --zgw "<mods>/ZGW" --out <folder> [--share 0.65]
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

try:
    from compression import zstd as _zstd    # Python 3.14

    def _unzstd(data: bytes) -> bytes:
        return _zstd.decompress(data)

    def _zstd_plain(data: bytes) -> bytes:
        P = _zstd.CompressionParameter
        return _zstd.compress(data, options={P.compression_level: 20, P.content_size_flag: 0, P.checksum_flag: 0,
                                             P.dict_id_flag: 0})
except ImportError:                          # older Pythons with the zstandard package
    import zstandard as _zstd

    def _unzstd(data: bytes) -> bytes:
        return _zstd.ZstdDecompressor().decompressobj().decompress(data)

    def _zstd_plain(data: bytes) -> bytes:
        return _zstd.ZstdCompressor(level=20, write_content_size=False, write_checksum=False,
                                    write_dict_id=False).compress(data)

ZSTD_MAGIC = b"\x28\xb5\x2f\xfd"
FACE = "ZGW_Face"
F32X3, F32X2 = 0x1805, 0x1705
SHARE = 0.60      # picked by the user from fixed-light shots at noon and in evening light (2026-12-19)
WELD = 1e-5       # metres: vertices this close count as one point
UV_FIX = 0.01     # u1 farther than this from the mirror is laid out apart on purpose (an island near the mouth: 0.017)


def mc_decompress(data: bytes) -> bytes:
    if data[:4] != b"MCPK":
        raise ValueError("not an MCPK file")
    return _unzstd(ZSTD_MAGIC + data[12:])


def mc_compress(raw: bytes) -> bytes:
    z = _zstd_plain(raw)
    if z[:4] != ZSTD_MAGIC:
        raise ValueError("zstd frame without its magic")
    size = len(raw) + (-len(raw)) % 0x1000
    return b"MCPK" + bytes([1, 1, 0, 0]) + struct.pack("<I", ((size >> 12) << 5) | 12) + z[4:]


class Bfres:
    def __init__(self, raw: bytes):
        if raw[:4] != b"FRES":
            raise ValueError("not a BFRES")
        self.raw = raw
        self.pool = self.u64(self.u64(0xB0) + 8)

    def u8(self, o): return self.raw[o]
    def u16(self, o): return struct.unpack_from("<H", self.raw, o)[0]
    def u32(self, o): return struct.unpack_from("<I", self.raw, o)[0]
    def u64(self, o): return struct.unpack_from("<Q", self.raw, o)[0]

    def name(self, ptr: int) -> str:
        if not 0 < ptr < len(self.raw) - 2:
            return ""
        n = self.u16(ptr)
        return self.raw[ptr + 2:ptr + 2 + n].decode("ascii", "replace")

    def shapes(self):
        """(name, FSHP offset) of every shape, found by its magic and checked through its FVTX pointer."""
        o = self.raw.find(b"FSHP")
        while o >= 0:
            fv = self.u64(o + 0x10)
            if 0 < fv < len(self.raw) - 0x54 and self.raw[fv:fv + 4] == b"FVTX":
                yield self.name(self.u64(o + 8)), o
            o = self.raw.find(b"FSHP", o + 4)


class Face:
    """One ZGW face shape: its vertex buffer as floats and its triangles."""

    def __init__(self, b: Bfres, fshp: int):
        fv = b.u64(fshp + 0x10)
        self.nv = b.u32(fv + 0x50)
        attrs = {}
        for i in range(b.u8(fv + 0x4C)):
            e = b.u64(fv + 8) + 0x10 * i
            attrs[b.name(b.u64(e))] = (b.u16(e + 8), b.u16(e + 0xC), b.u16(e + 0xE))
        need = {"_p0": F32X3, "_n0": F32X3, "_t0": F32X3, "_b0": F32X3}
        for k, fmt in need.items():
            if k not in attrs or attrs[k][0] != fmt or attrs[k][2] != 0:
                raise ValueError(f"{k} missing or not as expected")
        self.off = {k: attrs[k][1] for k in need}
        if attrs.get("_u1", (0, 0, 1))[0::2] == (F32X2, 0):   # the occlusion layout; the slime faces have none
            self.off["_u1"] = attrs["_u1"][1]
        if attrs.get("_u0", (0, 0, 1))[0::2] == (F32X2, 0):   # the colour layout (tools/zgw_matmaps.py)
            self.off["_u0"] = attrs["_u0"][1]
        self.stride = b.u32(b.u64(fv + 0x38))
        if self.stride % 4 or any(v % 4 for v in self.off.values()):
            raise ValueError("unaligned vertex layout")
        self.base = b.pool + b.u32(fv + 0x48)
        end = self.base + self.stride * self.nv
        if end > len(b.raw):
            raise ValueError("vertex buffer past the end")
        self.v = np.frombuffer(b.raw[self.base:end], "<f4").reshape(self.nv, self.stride // 4).astype(np.float64)
        mesh = b.u64(fshp + 0x18)
        prim, fmt, count = b.u32(mesh + 0x24), b.u32(mesh + 0x28), b.u32(mesh + 0x2C)
        if prim != 3 or fmt not in (1, 2) or count % 3:
            raise ValueError(f"mesh primitive {prim} format {fmt} count {count}")
        dt = "<u2" if fmt == 1 else "<u4"
        start = b.pool + b.u32(mesh + 0x20)
        idx = np.frombuffer(b.raw[start:start + count * (2 if fmt == 1 else 4)], dt).astype(np.int64)
        idx = idx + b.u32(mesh + 0x30)
        if len(idx) != count or idx.max() >= self.nv:
            raise ValueError("index buffer out of range")
        self.tris = idx.reshape(-1, 3)

    def col(self, k: str, n: int) -> slice:
        o = self.off[k] // 4
        return slice(o, o + n)


def _unit(a: np.ndarray) -> np.ndarray:
    return a / (np.linalg.norm(a, axis=1, keepdims=True) + 1e-12)


def refit(face: Face, share: float) -> tuple[np.ndarray, dict]:
    """The face's vertex floats with the normals turned by share and the u1 layout mended."""
    v = face.v.copy()
    p = v[:, face.col("_p0", 3)]
    n = _unit(v[:, face.col("_n0", 3)])
    t, bt = v[:, face.col("_t0", 3)], v[:, face.col("_b0", 3)]
    # welded, area-weighted geometric normals
    key = np.round(p / WELD).astype(np.int64)
    _, weld = np.unique(key, axis=0, return_inverse=True)
    weld = weld.ravel()
    tri = face.tris
    fn = np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]])
    acc = np.zeros((weld.max() + 1, 3))
    for c in range(3):
        np.add.at(acc, weld[tri[:, c]], fn)
    g = _unit(acc[weld])
    used = np.zeros(face.nv, bool)
    used[tri.ravel()] = True
    d = (n * g).sum(1)
    if used.any() and np.median(d[used]) < 0:   # the triangles wound the other way
        g, d = -g, -d
    turn = used & (d > 0)
    if share > 0:
        n2 = _unit((1 - share) * n + share * g)
        k = np.cross(n, n2)
        c = (n * n2).sum(1, keepdims=True)

        def rot(x):   # Rodrigues' rotation taking n to n2, with the unnormalised axis k = n x n2
            return x * c + np.cross(k, x) + k * (k * x).sum(1, keepdims=True) / (1 + c)

        v[turn, face.col("_n0", 3)] = n2[turn]
        v[turn, face.col("_t0", 3)] = rot(t)[turn]
        v[turn, face.col("_b0", 3)] = rot(bt)[turn]
    fixed = 0
    if "_u1" in face.off:
        # u1: each vertex on her left (x > 0) takes the mirror of its right-side partner's layout. A point on a UV
        # seam has several vertices; the partner is the one whose mirrored u1 lies nearest, and nothing changes
        # when even that one is farther than UV_FIX (another island) or already within 1e-4.
        at: dict[tuple, list[int]] = {}
        for i, kk in enumerate(map(tuple, key)):
            at.setdefault(kk, []).append(i)
        u1 = v[:, face.col("_u1", 2)]
        mkey = np.round(p * [-1, 1, 1] / WELD).astype(np.int64)
        for i in np.where(used & (p[:, 0] > WELD))[0]:
            cands = at.get(tuple(mkey[i]))
            if not cands:
                continue
            mir = u1[cands] * [-1, 1] + [1, 0]
            err = np.abs(mir - u1[i]).max(1)
            j = int(err.argmin())
            if 1e-4 < err[j] < UV_FIX:
                v[i, face.col("_u1", 2)] = mir[j]
                fixed += 1
    return v, {"turned": int(turn.sum()), "kept": int((used & ~turn).sum()), "uv": fixed}


def patch_model(data: bytes, share: float) -> tuple[bytes | None, list[str]]:
    """The .bfres.mc with its ZGW face shapes refitted, or None when it has none. Also one note per face."""
    raw = bytearray(mc_decompress(data))
    b = Bfres(bytes(raw))
    notes = []
    for name, o in b.shapes():
        if not name.startswith(FACE):
            continue
        try:
            face = Face(b, o)
        except ValueError as e:
            notes.append(f"{name}: {e}, left as ZGW has it")
            continue
        v, st = refit(face, share)
        raw[face.base:face.base + face.stride * face.nv] = v.astype("<f4").tobytes()
        notes.append(f"{name}: {st['turned']} normals turned, {st['kept']} kept, {st['uv']} crease UVs mended")
    if not notes or all("left as" in s for s in notes):
        return None, notes
    return mc_compress(bytes(raw)), notes


FACE_INDEX = ".zgw-faces.json"


def _face_recipe(share: float) -> str:
    tool = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
    return hashlib.sha256(json.dumps([share, tool, np.__version__, sys.version]).encode()).hexdigest()


def write_faces(src: Path, out: Path, share: float, log=print, jobs: int = 1, previous: Path | None = None) -> int:
    """Every model in src (a romfs/Model folder) with a ZGW face, refitted into out. Returns how many."""
    models = sorted(src.glob("*.bfres.mc"))
    recipe = _face_recipe(share) if previous is not None else None
    prev_entries = {}
    if previous is not None:
        try:
            saved = json.loads((previous / FACE_INDEX).read_text(encoding="utf-8"))
            if isinstance(saved, dict) and saved.get("recipe") == recipe and isinstance(saved.get("models"), dict):
                prev_entries = saved["models"]
        except (OSError, ValueError):
            pass

    count = 0
    reused = 0
    index = {}
    todo = []
    for f in models:
        data = f.read_bytes()
        src_sha = hashlib.sha256(data).hexdigest() if previous is not None else None
        entry = prev_entries.get(f.name)
        if previous is not None and isinstance(entry, list) and len(entry) == 2 and entry[0] == src_sha:
            if entry[1] is None:
                index[f.name] = [src_sha, None]
                continue
            try:
                cached = (previous / "romfs" / "Model" / f.name).read_bytes()
            except OSError:
                cached = None
            if cached is not None and hashlib.sha256(cached).hexdigest() == entry[1]:
                out.mkdir(parents=True, exist_ok=True)
                (out / f.name).write_bytes(cached)
                index[f.name] = [src_sha, entry[1]]
                count += 1
                reused += 1
                continue
        todo.append((f, data, src_sha))

    def process(item):
        f, data, src_sha = item
        if FACE.encode() not in mc_decompress(data):
            return f.name, src_sha, None, []
        new, notes = patch_model(data, share)
        return f.name, src_sha, new, notes

    if todo:
        if jobs > 1 and len(todo) > 1:
            with ThreadPoolExecutor(jobs) as ex:
                results = list(ex.map(process, todo))
        else:
            results = [process(item) for item in todo]
        for name, src_sha, new, notes in results:
            for s in notes:
                log(f"  {name}: {s}")
            if new is not None:
                out.mkdir(parents=True, exist_ok=True)
                (out / name).write_bytes(new)
                count += 1
                if previous is not None:
                    index[name] = [src_sha, hashlib.sha256(new).hexdigest()]
            elif previous is not None:
                index[name] = [src_sha, None]

    if previous is not None:
        if reused:
            log(f"  reused {reused} face models")
        patch_root = out.parents[1]
        patch_root.mkdir(parents=True, exist_ok=True)
        (patch_root / FACE_INDEX).write_text(
            json.dumps({"recipe": recipe, "models": index}, sort_keys=True), encoding="utf-8")
    return count


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--zgw", required=True, help="the ZGW mod folder (holding romfs/Model)")
    ap.add_argument("--out", required=True, help="the mod folder to write (romfs/Model inside it)")
    ap.add_argument("--share", type=float, default=SHARE, help=f"how far the normals turn, 0 to 1 (default {SHARE})")
    a = ap.parse_args(argv)
    if not 0 <= a.share <= 1:
        ap.error("--share is 0 to 1")
    n = write_faces(Path(a.zgw) / "romfs" / "Model", Path(a.out) / "romfs" / "Model", a.share)
    print(f"{n} face models written")
    return 0


if __name__ == "__main__":
    sys.exit(main())
