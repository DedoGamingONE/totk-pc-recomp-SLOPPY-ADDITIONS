"""List the content id of every TexToGo texture in one or more romfs folders.

The renderer names a loaded texture by a content id that is the same in every run (runtime/vk_texture.c
content_id_of): FNV-1a 64 over the first 4096 bytes of the first mip that fits 64x64, as that mip lies in the
texture's storage, then the mip's width, height and the number of bytes hashed. A .txtg file holds each mip in that
same block-linear layout, so the id follows from the file alone. Files with the same sampled bytes and mip
dimensions share an id. Keep one row per name so every such match can be found.

    python tools/matl_index.py <romfs or TexToGo folder>... [-o build/matl-index.tsv]

Use Python 3.14 or Python 3.12+ with zstandard. Pass folders in increasing priority order. A later file hides an earlier
one of the same name even if the override has no usable mip. Numbered parts keep their suffix. The output
(id, file name without .txtg, width, height, format) is derived from game files and belongs under build/.
"""
from __future__ import annotations

import argparse
import io
import struct
import sys
from pathlib import Path
from typing import BinaryIO

if sys.version_info >= (3, 14):
    from compression import zstd
else:
    import zstandard as zstd

HEADER_SIZE = 0x50
MAX_MIP = 64 * 64 * 16  # even at 16 bytes per pixel
FNV_BASIS = 0xCBF29CE484222325
FNV_PRIME = 0x100000001B3
MASK = (1 << 64) - 1


def _surface(frame: bytes) -> bytes:
    """Decode one bounded frame, including frames that omit their decompressed size."""
    if sys.version_info >= (3, 14):
        decoder = zstd.ZstdDecompressor()
        data = decoder.decompress(frame, max_length=MAX_MIP + 1)
        if not decoder.eof or len(data) > MAX_MIP:
            raise ValueError("incomplete or oversized mip")
        return data
    # zstandard consults max_output_size only if the size is absent from the frame header.
    if zstd.frame_content_size(frame) > MAX_MIP:
        raise ValueError("oversized mip")
    return zstd.ZstdDecompressor().decompress(frame, max_output_size=MAX_MIP)


def _surface_full(frame: bytes, limit: int = 32 * 1024 * 1024) -> bytes:
    """Decode a complete single-mip frame so stride-sampled hashing matches vk_texture.c content_id_of."""
    if sys.version_info >= (3, 14):
        decoder = zstd.ZstdDecompressor()
        data = decoder.decompress(frame, max_length=limit + 1)
        if not decoder.eof or len(data) > limit:
            raise ValueError("incomplete or oversized single-mip surface")
        return data
    if zstd.frame_content_size(frame) > limit:
        raise ValueError("oversized single-mip surface")
    return zstd.ZstdDecompressor().decompress(frame, max_output_size=limit)


def content_id(data: bytes) -> tuple[int, int, int, int] | None:
    """Return (id, width, height, format code), or None if the texture has no suitable mip."""
    return _read_id(io.BytesIO(data))


def _read_id(src: BinaryIO) -> tuple[int, int, int, int] | None:
    # Read only the header, surface table and chosen frame. A pack can have gigabytes of larger mips.
    header = src.read(HEADER_SIZE)
    if len(header) != HEADER_SIZE or struct.unpack_from("<HH4s", header) != (HEADER_SIZE, 0x11, b"6PK0"):
        return None
    width, height, layers, mips = struct.unpack_from("<3HB", header, 8)
    code = struct.unpack_from("<H", header, 0x3C)[0]
    if not width or not height or not layers or not 1 <= mips <= 16:
        return None
    lv = 0
    while lv + 1 < mips and (max(1, width >> lv) > 64 or max(1, height >> lv) > 64):
        lv += 1
    w, h = max(1, width >> lv), max(1, height >> lv)
    if mips >= 2 and (w > 64 or h > 64):
        return None
    n = layers * mips
    table = src.read(12 * n)
    if len(table) != 12 * n:
        return None
    # runtime/texpack_scale.c txtg_scale describes the two tables. Match layer 0 by its entry,
    # ignoring the high flag byte, so the order of the surfaces doesn't affect the result.
    cur = HEADER_SIZE + len(table)
    offset = size = 0
    for i in range(n):
        entry = struct.unpack_from("<I", table, 4 * i)[0]
        length = struct.unpack_from("<i", table, 4 * n + 8 * i)[0]
        if length <= 0:
            return None
        if entry & 0xFFFFFF == lv << 16:
            if offset:
                return None
            offset, size = cur, length
        cur += length
    max_frame = 2 * MAX_MIP if mips >= 2 else 16 * 1024 * 1024
    if not offset or size > max_frame or cur > src.seek(0, io.SEEK_END):
        return None
    src.seek(offset)
    frame = src.read(size)
    surface = _surface(frame)[:4096] if mips >= 2 else _surface_full(frame)
    if not surface:
        return None
    total = len(surface)
    n_hashed = min(total, 4096)
    hsh = FNV_BASIS
    if mips == 1 and total > 4096:
        for s in range(64):
            base = (s * (total - 64)) // 63
            for b in surface[base:base + 64]:
                hsh = (hsh ^ b) * FNV_PRIME & MASK
    else:
        for b in surface[:n_hashed]:
            hsh = (hsh ^ b) * FNV_PRIME & MASK
    for v in (w, h, n_hashed):
        hsh = (hsh ^ v) * FNV_PRIME & MASK
    return hsh or 1, width, height, code


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("folders", nargs="+", type=Path, help="romfs or TexToGo folders, highest priority last")
    ap.add_argument("-o", "--out", type=Path, default=Path("build/matl-index.tsv"),
                    help="output TSV (default: %(default)s)")
    a = ap.parse_args(argv)
    files: dict[str, Path] = {}
    for folder in a.folders:
        src = folder / "TexToGo" if (folder / "TexToGo").is_dir() else folder
        if not src.is_dir():
            ap.error(f"not a directory: {src}")
        for f in sorted(src.glob("*.txtg", case_sensitive=False)):
            files[f.stem.casefold()] = f
    if not files:
        ap.error("no .txtg files in the supplied folders")
    rows: dict[str, tuple[int, int, int, int]] = {}
    for f in files.values():
        try:
            with f.open("rb") as stream:
                r = _read_id(stream)
        except (OSError, ValueError, zstd.ZstdError) as e:
            print(f"{f.name}: {e}", file=sys.stderr)
            continue
        if r:
            rows[f.stem] = r
    a.out.parent.mkdir(parents=True, exist_ok=True)
    with open(a.out, "w", encoding="utf-8", newline="\n") as o:
        for name, (cid, w, h, code) in sorted(rows.items()):
            o.write(f"{cid:016x}\t{name}\t{w}\t{h}\t{code:#06x}\n")
    print(f"{len(rows)} textures, {len(files) - len(rows)} without an id -> {a.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
