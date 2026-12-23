"""Read and write TotK TexToGo textures (romfs/TexToGo/*.txtg).

A .txtg file is a 0x50-byte header ("6PK0", version 0x11), a table of surfaces (one u32 index entry per surface,
then one (u32 compressed size, u32 flags) pair per surface) and one zstd frame per surface. Each frame holds the
surface in the Tegra block-linear layout. Header fields used here:

    0x08 u16 width, 0x0A u16 height, 0x0C u16 array layers, 0x0E u8 mip count,
    0x3C u16 format code (high byte = family: 0x1 ASTC, 0x2/0x3 BC1, 0x5 BC3, 0x6 BC4, 0x7 BC5, 0x9 BC7,
         0xA RGBA8, 0xB RG8, 0xC R8),
    0x44 u32 ASTC footprint: 0x7F00 | (block width - 1) << 4 | (block height - 1).

Every other header byte is kept from the source file when a texture is rewritten.

Pixels: BC4 and BC5 are coded here; ASTC goes through ARM's astcenc (Apache-2.0), found by --astcenc, the
ASTCENC environment variable, next to this script in astcenc/ (the release ships it there) or on PATH, through
uncompressed TGA (in) and DDS (out) files. BC1, BC3 and BC7 are decoded through Pillow.

    python tools/txtg.py info <file.txtg>
    python tools/txtg.py decode <file.txtg> <out.png>
    python tools/txtg.py check <file.txtg>     decode, re-encode the same blocks and compare the surfaces
"""
from __future__ import annotations

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

try:  # Python 3.14 stdlib (the installer's python); zstandard elsewhere
    from compression import zstd as _zstd

    def _zstd_decompress(data: bytes) -> bytes:
        return _zstd.decompress(data)

    def _zstd_compress(data: bytes, level: int) -> bytes:
        return _zstd.compress(data, level)
except ImportError:  # pragma: no cover - depends on the interpreter
    import zstandard as _zstd

    def _zstd_decompress(data: bytes) -> bytes:
        return _zstd.ZstdDecompressor().decompress(data)

    def _zstd_compress(data: bytes, level: int) -> bytes:
        return _zstd.ZstdCompressor(level=level, write_content_size=True).compress(data)


HEADER_SIZE = 0x50
VERSION = 0x11
MAGIC = b"6PK0"


@dataclass(frozen=True)
class Block:
    w: int
    h: int
    size: int  # bytes per block


def format_block(code: int, setting2: int) -> tuple[str, Block]:
    """The pixel family and block of a format code; ASTC takes its footprint from header field 0x44."""
    fam = code >> 8
    if fam == 0x1:
        if setting2 & 0xFFFFFF00 == 0x7F00:
            return "astc", Block(((setting2 >> 4) & 0xF) + 1, (setting2 & 0xF) + 1, 16)
        return "astc", {0x01: Block(8, 5, 16), 0x09: Block(4, 4, 16)}.get(code & 0xFF, Block(8, 8, 16))
    table = {0x2: ("bc1", Block(4, 4, 8)), 0x3: ("bc1", Block(4, 4, 8)), 0x5: ("bc3", Block(4, 4, 16)),
             0x6: ("bc4", Block(4, 4, 8)), 0x7: ("bc5", Block(4, 4, 16)), 0x9: ("bc7", Block(4, 4, 16)),
             0xA: ("rgba8", Block(1, 1, 4)), 0xB: ("rg8", Block(1, 1, 2)), 0xC: ("r8", Block(1, 1, 1))}
    if fam not in table:
        raise ValueError(f"unknown txtg format code 0x{code:04X}")
    return table[fam]


# ---- Tegra block-linear layout -----------------------------------------------------------------------------------

def _div_up(a: int, b: int) -> int:
    return -(-a // b)


def _block_height_mip0(h_blocks: int) -> int:
    # Tegra X1 rule: thresholds on the height in blocks plus half again.
    t = h_blocks + h_blocks // 2
    return 16 if t >= 128 else 8 if t >= 64 else 4 if t >= 32 else 2 if t >= 16 else 1


def _pow2_at_least(v: int) -> int:
    r = 1
    while r < v:
        r <<= 1
    return r


def _sector_offsets(width: int, height: int, base_height: int, blk: Block) -> tuple[np.ndarray, int, int]:
    """Byte offset in the swizzled surface of every 16-byte piece of the linear surface (rows x pieces), the
    linear row length in bytes and the swizzled size."""
    wb, hb = max(1, _div_up(width, blk.w)), max(1, _div_up(height, blk.h))
    row_bytes = wb * blk.size
    bh = min(_block_height_mip0(max(1, _div_up(base_height, blk.h))),
             max(1, min(16, _pow2_at_least(_div_up(hb, 8)))))
    gobs_per_row = _div_up(row_bytes, 64)
    gob_column = 512 * bh
    block_row_bytes = gob_column * gobs_per_row
    y = np.arange(hb)[:, None]
    x = (np.arange(_div_up(row_bytes, 16)) * 16)[None, :]
    off = (y // (8 * bh) * block_row_bytes + x // 64 * gob_column + y % (8 * bh) // 8 * 512
           + (y % 8 >> 1) * 64 + (y % 8 & 1) * 16 + (x % 64 // 16 >> 1) * 256 + (x % 64 // 16 & 1) * 32)
    last = min(16, row_bytes - (x.shape[1] - 1) * 16)
    return off, row_bytes, int(off[-1, -1]) + last


def deswizzle(data: bytes, width: int, height: int, base_height: int, blk: Block) -> bytes:
    off, row_bytes, _ = _sector_offsets(width, height, base_height, blk)
    src = np.frombuffer(data, np.uint8)
    pad = np.zeros(off.max() + 16, np.uint8)
    pad[:min(len(src), len(pad))] = src[:len(pad)]
    idx = off[..., None] + np.arange(16)
    lin = pad[idx].reshape(off.shape[0], -1)[:, :row_bytes]
    return lin.tobytes()


def swizzle(linear: bytes, width: int, height: int, base_height: int, blk: Block, size: int = 0) -> bytes:
    off, row_bytes, need = _sector_offsets(width, height, base_height, blk)
    lin = np.frombuffer(linear, np.uint8).reshape(off.shape[0], row_bytes)
    full = np.zeros((off.shape[0], off.shape[1] * 16), np.uint8)
    full[:, :row_bytes] = lin
    out = np.zeros(max(size, off.max() + 16), np.uint8)
    out[(off[..., None] + np.arange(16)).reshape(-1)] = full.reshape(-1)
    return out[:max(size, need)].tobytes()


# ---- container ---------------------------------------------------------------------------------------------------

@dataclass
class Surface:
    layer: int
    mip: int
    entry: int
    flags: int
    swizzled: bytes


@dataclass
class Txtg:
    header: bytearray
    surfaces: list[Surface] = field(default_factory=list)

    @property
    def width(self) -> int:
        return struct.unpack_from("<H", self.header, 8)[0]

    @property
    def height(self) -> int:
        return struct.unpack_from("<H", self.header, 10)[0]

    @property
    def layers(self) -> int:
        return struct.unpack_from("<H", self.header, 12)[0]

    @property
    def mips(self) -> int:
        return self.header[14]

    @property
    def code(self) -> int:
        return struct.unpack_from("<H", self.header, 0x3C)[0]

    @property
    def kind(self) -> tuple[str, Block]:
        return format_block(self.code, struct.unpack_from("<I", self.header, 0x44)[0])

    def set_astc_4x4(self) -> None:
        """Mark the texture as ASTC 4x4 (code 0x0101, footprint 0x7F33). BC7 has the same 16-byte 4x4 block and
        block-linear layout, so a BC7 texture becomes ASTC by this header change plus new block data: astcenc
        writes ASTC, and nothing here writes BC7."""
        struct.pack_into("<H", self.header, 0x3C, 0x0101)
        struct.pack_into("<I", self.header, 0x44, 0x7F33)

    def mip_size(self, mip: int) -> tuple[int, int]:
        return max(1, self.width >> mip), max(1, self.height >> mip)

    def blocks(self, layer: int = 0, mip: int = 0) -> bytes:
        """The surface's blocks in linear (row-major) order."""
        s = next(s for s in self.surfaces if s.layer == layer and s.mip == mip)
        w, h = self.mip_size(mip)
        return deswizzle(s.swizzled, w, h, self.height, self.kind[1])

    @classmethod
    def parse(cls, data: bytes) -> "Txtg":
        if len(data) < HEADER_SIZE or data[4:8] != MAGIC:
            raise ValueError("not a txtg file")
        if struct.unpack_from("<H", data, 2)[0] != VERSION:
            raise ValueError("unsupported txtg version")
        t = cls(bytearray(data[:HEADER_SIZE]))
        n = t.layers * t.mips
        entries = struct.unpack_from(f"<{n}I", data, HEADER_SIZE)
        pairs = struct.unpack_from(f"<{2 * n}I", data, HEADER_SIZE + 4 * n)
        cur = HEADER_SIZE + 12 * n
        for i in range(n):
            size, flags = pairs[2 * i], pairs[2 * i + 1]
            frame = data[cur:cur + size]
            cur += size
            t.surfaces.append(Surface(entries[i] & 0xFFFF, entries[i] >> 16 & 0xFF, entries[i], flags,
                                      _zstd_decompress(frame)))
        return t

    def serialize(self, level: int = 19) -> bytes:
        frames = [_zstd_compress(s.swizzled, level) for s in self.surfaces]
        out = bytearray(self.header)
        out += struct.pack(f"<{len(frames)}I", *(s.entry for s in self.surfaces))
        for s, f in zip(self.surfaces, frames):
            out += struct.pack("<II", len(f), s.flags)
        for f in frames:
            out += f
        return bytes(out)

    def replace(self, blocks_by_mip: list[bytes], width: int | None = None, height: int | None = None) -> None:
        """Replace layer 0 with new linear block data, one entry per mip (a new size and mip count rewrite the
        header's size fields; the rest of the header stays)."""
        if width is not None:
            struct.pack_into("<HH", self.header, 8, width, height)
        self.header[14] = len(blocks_by_mip)
        template = self.surfaces[0]
        blk = self.kind[1]
        new = []
        for mip, data in enumerate(blocks_by_mip):
            w, h = self.mip_size(mip)
            entry = (template.entry & 0xFF000000) | mip << 16
            new.append(Surface(0, mip, entry, template.flags, swizzle(data, w, h, self.height, blk)))
        self.surfaces = new


# ---- pixels ------------------------------------------------------------------------------------------------------

def _blocks_to_image(blocks: np.ndarray, wb: int, hb: int, bw: int, bh: int) -> np.ndarray:
    # blocks: (hb*wb, bh, bw, ...) -> image (hb*bh, wb*bw, ...)
    s = blocks.reshape(hb, wb, bh, bw, *blocks.shape[3:])
    return s.swapaxes(1, 2).reshape(hb * bh, wb * bw, *blocks.shape[3:])


def _image_to_blocks(img: np.ndarray, bw: int, bh: int) -> np.ndarray:
    h, w = img.shape[:2]
    s = img.reshape(h // bh, bh, w // bw, bw, *img.shape[2:]).swapaxes(1, 2)
    return s.reshape(-1, bh, bw, *img.shape[2:])


def bc4_decode(data: bytes, width: int, height: int) -> np.ndarray:
    b = np.frombuffer(data, np.uint8).reshape(-1, 8)
    r0, r1 = b[:, 0].astype(np.int32), b[:, 1].astype(np.int32)
    bits = np.zeros(len(b), np.uint64)
    for i in range(6):
        bits |= b[:, 2 + i].astype(np.uint64) << np.uint64(8 * i)
    idx = ((bits[:, None] >> (np.arange(16, dtype=np.uint64) * np.uint64(3))) & np.uint64(7)).astype(np.int32)
    pal = np.zeros((len(b), 8), np.int32)
    pal[:, 0], pal[:, 1] = r0, r1
    hi = r0 > r1
    for k in range(1, 7):
        pal[:, k + 1] = np.where(hi, ((7 - k) * r0 + k * r1 + 3) // 7, 0)
    for k in range(1, 5):
        pal[~hi, k + 1] = (((5 - k) * r0 + k * r1 + 2) // 5)[~hi]
    pal[~hi, 6], pal[~hi, 7] = 0, 255
    px = np.take_along_axis(pal, idx, 1).astype(np.uint8).reshape(-1, 4, 4)
    wb, hb = _div_up(width, 4), _div_up(height, 4)
    return _blocks_to_image(px, wb, hb, 4, 4)[:height, :width]


def bc4_encode(img: np.ndarray) -> bytes:
    """Single-channel uint8 image -> BC4 blocks; endpoints are the block's max and min. Sides that are not
    multiples of 4 (small mip levels) are padded by repeating the last row and column."""
    h, w = img.shape[:2]
    img = np.pad(img, ((0, -h % 4), (0, -w % 4)), mode="edge")
    px = _image_to_blocks(img, 4, 4).reshape(-1, 16).astype(np.int32)
    hi, lo = px.max(1), px.min(1)
    span = np.maximum(hi - lo, 1)
    k = np.rint((hi[:, None] - px) * 7 / span[:, None]).astype(np.int32)   # 0 = hi .. 7 = lo
    code = np.where(k == 0, 0, np.where(k == 7, 1, k + 1))
    code[hi == lo] = 0
    bits = np.zeros(len(px), np.uint64)
    for i in range(16):
        bits |= code[:, i].astype(np.uint64) << np.uint64(3 * i)
    out = np.zeros((len(px), 8), np.uint8)
    out[:, 0], out[:, 1] = hi, lo
    for i in range(6):
        out[:, 2 + i] = ((bits >> np.uint64(8 * i)) & np.uint64(0xFF)).astype(np.uint8)
    return out.tobytes()


def bc5_decode(data: bytes, width: int, height: int) -> np.ndarray:
    b = np.frombuffer(data, np.uint8).reshape(-1, 16)
    r = bc4_decode(b[:, :8].tobytes(), width, height)
    g = bc4_decode(b[:, 8:].tobytes(), width, height)
    return np.stack([r, g], -1)


def bc5_encode(img: np.ndarray) -> bytes:
    r = np.frombuffer(bc4_encode(np.ascontiguousarray(img[..., 0])), np.uint8).reshape(-1, 8)
    g = np.frombuffer(bc4_encode(np.ascontiguousarray(img[..., 1])), np.uint8).reshape(-1, 8)
    return np.concatenate([r, g], 1).tobytes()


def bc7_decode(data: bytes, width: int, height: int, dxgi: int = 98) -> np.ndarray:
    """RGBA from BC7 blocks (or BC1/BC3 with dxgi 71/77), through Pillow's DDS reader (a DX10 header around the
    linear blocks)."""
    import io
    try:
        from PIL import Image
    except ImportError:
        raise RuntimeError("BC1, BC3 and BC7 textures need Pillow (pip install pillow)") from None
    hdr = struct.pack("<4sIIIIIII44sIIIIIIIIIIIII", b"DDS ", 124, 0x1007, height, width, len(data), 0, 1,
                      bytes(44), 32, 4, 0x30315844, 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0)
    dx10 = struct.pack("<IIIII", dxgi, 3, 0, 1, 0)   # the DXGI format, 2D texture, one item
    img = Image.open(io.BytesIO(hdr + dx10 + data))
    return np.asarray(img.convert("RGBA"))


def _starts(exe: str) -> bool:
    """Whether exe runs here: False for another system's program, a file without the execute permission and a build for
    a newer CPU."""
    try:
        return subprocess.run([exe, "-version"], capture_output=True).returncode == 0
    except OSError:
        return False


def find_astcenc(hint: str | None = None) -> str:
    """The first astcenc executable that starts: hint, $ASTCENC, the release's tools/astcenc/ (the AVX2 build when it
    runs on this CPU, else the SSE2 one), or PATH."""
    here = Path(__file__).parent / "astcenc"
    suffix = ".exe" if os.name == "nt" else ""
    for c in (hint, os.environ.get("ASTCENC"), here / f"astcenc-avx2{suffix}", here / f"astcenc-sse2{suffix}",
              shutil.which("astcenc-avx2"), shutil.which("astcenc-sse2"), shutil.which("astcenc")):
        if c and Path(c).is_file() and _starts(str(c)):
            return str(c)
    raise FileNotFoundError("no astcenc that runs on this system: pass --astcenc or set ASTCENC")


def _astc_file(blocks: bytes, width: int, height: int, blk: Block) -> bytes:
    hdr = struct.pack("<I3B", 0x5CA1AB13, blk.w, blk.h, 1)
    for v in (width, height, 1):
        hdr += struct.pack("<I", v)[:3]
    return hdr + blocks


def _write_tga(path: Path, img: np.ndarray) -> None:
    """Uncompressed 32-bit TGA, top row first (descriptor bit 5), the format astcenc reads without Pillow here."""
    h, w = img.shape[:2]
    if img.ndim != 3 or img.shape[2] not in (3, 4):
        raise ValueError("RGB or RGBA expected")
    rgba = img if img.shape[2] == 4 else np.dstack([img, np.full((h, w), 255, np.uint8)])
    hdr = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, w, h, 32, 0x28)
    path.write_bytes(hdr + np.ascontiguousarray(rgba[..., [2, 1, 0, 3]]).tobytes())


def _read_dds(path: Path) -> np.ndarray:
    """RGBA from an uncompressed DDS as astcenc writes a decoded LDR image: 8 to 32 bits a pixel, channels given by
    the header's bit masks, luminance (flag 0x20000) copied to R, G and B."""
    b = path.read_bytes()
    h, w = struct.unpack_from("<II", b, 12)
    flags, _, bits, rm, gm, bm, am = struct.unpack_from("<II5I", b, 80)
    c = bits // 8
    raw = np.frombuffer(b, np.uint8, w * h * c, 128).reshape(h, w, c).astype(np.uint32)
    px = np.zeros((h, w), np.uint32)
    for i in range(c):
        px |= raw[..., i] << np.uint32(8 * i)

    def chan(mask, default):
        if not mask:
            return np.full((h, w), default, np.uint8)
        shift = (mask & -mask).bit_length() - 1
        top = mask >> shift
        return ((px >> np.uint32(shift)) & np.uint32(top)).astype(np.uint32) * 255 // top
    r = chan(rm, 0)
    g, bl = (r, r) if flags & 0x20000 else (chan(gm, 0), chan(bm, 0))
    a = chan(am, 255) if flags & 0x1 else np.full((h, w), 255, np.uint8)
    return np.dstack([r, g, bl, a]).astype(np.uint8)


def _threads(n: int) -> list[str]:
    return ["-j", str(n)] if n else []


def astc_decode(blocks: bytes, width: int, height: int, blk: Block, srgb: bool = True,
                astcenc: str | None = None, threads: int = 0) -> np.ndarray:
    """threads: how many astcenc may use, 0 for one per core. A caller running several at once sets it and passes
    the path find_astcenc gave it, which is then not tried again for every image."""
    exe = astcenc if threads and astcenc else find_astcenc(astcenc)
    with tempfile.TemporaryDirectory() as d:
        src, dst = Path(d, "in.astc"), Path(d, "out.dds")
        src.write_bytes(_astc_file(blocks, width, height, blk))
        subprocess.run([exe, "-ds" if srgb else "-dl", str(src), str(dst), *_threads(threads)], check=True, capture_output=True)
        return _read_dds(dst)


def astc_encode(img: np.ndarray, blk: Block, srgb: bool = True, quality: str = "-exhaustive",
                astcenc: str | None = None, threads: int = 0) -> bytes:
    exe = astcenc if threads and astcenc else find_astcenc(astcenc)
    with tempfile.TemporaryDirectory() as d:
        src, dst = Path(d, "in.tga"), Path(d, "out.astc")
        _write_tga(src, img)
        subprocess.run([exe, "-cs" if srgb else "-cl", str(src), str(dst), f"{blk.w}x{blk.h}", quality,
                        "-silent", *_threads(threads)], check=True, capture_output=True)
        return dst.read_bytes()[16:]


def decode(t: Txtg, mip: int = 0, astcenc: str | None = None) -> np.ndarray:
    """The texture's top layer as an array: (h, w) for BC4/R8, (h, w, 2) for BC5/RG8, (h, w, 4) otherwise."""
    kind, blk = t.kind
    w, h = t.mip_size(mip)
    data = t.blocks(0, mip)
    if kind == "bc4":
        return bc4_decode(data, w, h)
    if kind == "bc5":
        return bc5_decode(data, w, h)
    if kind == "astc":
        return astc_decode(data, w, h, blk, astcenc=astcenc)
    if kind in ("bc1", "bc3", "bc7"):
        return bc7_decode(data, w, h, {"bc1": 71, "bc3": 77, "bc7": 98}[kind])
    if kind in ("rgba8", "rg8", "r8"):
        c = {"rgba8": 4, "rg8": 2, "r8": 1}[kind]
        a = np.frombuffer(data, np.uint8).reshape(h, w, c)
        return a[..., 0] if c == 1 else a
    raise NotImplementedError(f"{kind} decoding")


def encode(t: Txtg, img: np.ndarray, astcenc: str | None = None, quality: str = "-exhaustive") -> bytes:
    """Linear blocks for one surface of t's format from an image shaped as decode() returns it."""
    kind, blk = t.kind
    if kind == "bc4":
        return bc4_encode(img)
    if kind == "bc5":
        return bc5_encode(img)
    if kind == "astc":
        return astc_encode(np.ascontiguousarray(img), blk, quality=quality, astcenc=astcenc)
    raise NotImplementedError(f"{kind} encoding")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["info", "decode", "check"])
    ap.add_argument("file")
    ap.add_argument("out", nargs="?")
    ap.add_argument("--astcenc")
    a = ap.parse_args(argv)
    t = Txtg.parse(Path(a.file).read_bytes())
    kind, blk = t.kind
    if a.cmd == "info":
        print(f"{t.width}x{t.height} layers {t.layers} mips {t.mips} format 0x{t.code:04X} {kind} "
              f"{blk.w}x{blk.h} surfaces {len(t.surfaces)}")
        return 0
    if a.cmd == "decode":
        from PIL import Image
        Image.fromarray(decode(t, astcenc=a.astcenc)).save(a.out)
        return 0
    # check: the layout round trip must give back every swizzled surface byte for byte, and a rewritten file must
    # parse to the same surfaces.
    for s in t.surfaces:
        w, h = t.mip_size(s.mip)
        lin = deswizzle(s.swizzled, w, h, t.height, blk)
        if swizzle(lin, w, h, t.height, blk, len(s.swizzled)) != s.swizzled:
            print(f"layout round trip differs at layer {s.layer} mip {s.mip}")
            return 1
    again = Txtg.parse(t.serialize())
    if [s.swizzled for s in again.surfaces] != [s.swizzled for s in t.surfaces] or again.header != t.header:
        print("rewritten file differs")
        return 1
    print(f"ok: {len(t.surfaces)} surfaces, {kind} {t.width}x{t.height}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
