"""Decode MainField map tiles (levels 02, 01 and 00) with the port's CPU ASTC decoder. No game process or GPU."""
import atexit
import ctypes
import functools
import os
import struct
import subprocess
import tempfile
import threading
import zlib
from pathlib import Path

from .. import layout

_build = threading.Lock()


@functools.lru_cache(maxsize=1)
def decoder():
    kit = layout.find()
    with _build:
        work = tempfile.TemporaryDirectory(prefix='companion-map-')
        dll = Path(work.name) / ('map.dll' if os.name == 'nt' else 'map.so')
        inc = (kit.deps or Path('/usr')) / 'include'
        cmd = [str(kit.clang), '-O2', '-shared', '-I', str(inc), '-I', str(inc / 'vma')]
        if os.name != 'nt':
            cmd += ['-fPIC']
            if kit.sysroot:
                cmd += ['--sysroot=' + str(kit.sysroot), '-fuse-ld=lld']
        cmd += [str(kit.runtime / 'tex_astc.c'), '-o', str(dll)]
        try:
            subprocess.run(cmd, check=True, capture_output=True, timeout=60,
                           creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            lib = ctypes.CDLL(str(dll))
            decode = lib.astc_decode_ldr
            decode.argtypes = [ctypes.c_char_p, *([ctypes.c_uint32] * 4), ctypes.c_bool, ctypes.c_void_p]
            decode.restype = None
        except (OSError, AttributeError, subprocess.SubprocessError) as e:
            work.cleanup()
            raise ValueError('The map decoder needs Clang and the runtime files from the setup kit.') from e

        def cleanup():
            if os.name == 'nt':
                import _ctypes
                _ctypes.FreeLibrary(lib._handle)
            work.cleanup()

        atexit.register(cleanup)
        return decode


# Map texture edge length per level and the ASTC block size its nn::gfx format uses (the high byte of the format:
# 0x34 is 8x8, 0x3a is 12x12; the low byte 06 is the sRGB variant). Level 02 is the overview, 01 and 00 the closer
# views, each one 1000-unit map cell.
SIZES = {300: 0x34, 840: 0x34, 3000: 0x3a}
BLOCKS = {0x34: 8, 0x3a: 12}


@functools.lru_cache(maxsize=8)
def offsets(count, height):
    """Byte offset of each 16-byte ASTC block, row by row, in a square block-linear texture of count x count blocks
    whose block of GOBs is height GOBs tall. A GOB is 64 bytes (four blocks) wide and eight block rows tall."""
    stride = (count + 3) // 4
    return tuple(((y // (8 * height) * stride + x // 4) * height + y // 8 % height) * 512
                 + x % 4 // 2 * 256 + y % 8 // 2 * 64 + x % 2 * 32 + y % 2 * 16
                 for y in range(count) for x in range(count))


def texture(data, size=300):
    """The ASTC blocks of one square map tile of the given edge, row by row."""
    def u64(at):
        return struct.unpack_from('<Q', data, at)[0]

    if data[:4] != b'BNTX' or size not in SIZES:
        raise ValueError('Expected a BNTX map tile.')
    info = u64(u64(0x28))
    fmt, _, w, h, _, _, block = struct.unpack_from('<7I', data, info + 0x1c)
    if data[info:info+4] != b'BRTI' or fmt != SIZES.get(size, 0) << 8 | 6 or w != h or w != size:
        raise ValueError('Unsupported map texture format.')
    start = u64(u64(info + 0x70))
    edge = BLOCKS[fmt >> 8]
    indices = offsets((w + edge - 1) // edge, 1 << (block & 7))
    if start + max(indices) + 16 > len(data):
        raise ValueError('Incomplete map tile.')
    return b''.join(data[start+i:start+i+16] for i in indices)


def rgba(blocks, size=300):
    """Decode one tile's blocks (from texture) to RGBA rows."""
    out = ctypes.create_string_buffer(size * size * 4)
    edge = BLOCKS[SIZES[size]]
    decoder()(blocks, size, size, edge, edge, True, out)
    return out.raw


def encode(pixels, width, height):
    """A PNG of RGBA rows."""
    stride = width * 4
    rows = b''.join(b'\0' + pixels[i:i+stride] for i in range(0, len(pixels), stride))

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(rows, 2)) + chunk(b'IEND', b''))


def crop(pixels, size, x, y, edge):
    """The edge x edge square at (x, y) of a size x size RGBA image."""
    stride = size * 4
    return b''.join(pixels[(y + j) * stride + x * 4:(y + j) * stride + (x + edge) * 4] for j in range(edge))


def picture(data):
    """(RGBA rows, edge) of a square map picture in ASTC 4x4 (format 0x2d06), the temple floor maps."""
    def u64(at):
        return struct.unpack_from('<Q', data, at)[0]

    if data[:4] != b'BNTX':
        raise ValueError('Expected a BNTX map picture.')
    info = u64(u64(0x28))
    fmt, _, w, h, _, _, block = struct.unpack_from('<7I', data, info + 0x1c)
    if data[info:info+4] != b'BRTI' or fmt != 0x2d06 or w != h or not 0 < w <= 4096:
        raise ValueError('Unsupported map picture format.')
    start = u64(u64(info + 0x70))
    indices = offsets((w + 3) // 4, 1 << (block & 7))
    if start + max(indices) + 16 > len(data):
        raise ValueError('Incomplete map picture.')
    out = ctypes.create_string_buffer(w * w * 4)
    decoder()(b''.join(data[start+i:start+i+16] for i in indices), w, w, 4, 4, True, out)
    return out.raw, w


def png(blocks):
    return encode(rgba(blocks), 300, 300)
