"""Decode level 02 MainField tiles with the port's CPU ASTC decoder. No game process or GPU."""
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


@functools.lru_cache(maxsize=8)
def offsets(count, height):
    # Each 16-byte ASTC block occupies one quarter of a 64-byte GOB row.
    stride = (count + 3) // 4
    return tuple(((y // (8 * height) * stride + x // 4) * height + y // 8 % height) * 512
                 + x % 4 // 2 * 256 + y % 8 // 2 * 64 + x % 2 * 32 + y % 2 * 16
                 for y in range(count) for x in range(count))


def texture(data):
    def u64(at):
        return struct.unpack_from('<Q', data, at)[0]

    if data[:4] != b'BNTX':
        raise ValueError('Expected a BNTX map tile.')
    info = u64(u64(0x28))
    fmt, _, w, h, _, _, block = struct.unpack_from('<7I', data, info + 0x1c)
    if data[info:info+4] != b'BRTI' or fmt != 0x3406 or w != h or w != 300:
        raise ValueError('Unsupported map texture format.')
    start = u64(u64(info + 0x70))
    indices = offsets((w + 7) // 8, 1 << (block & 7))
    if start + max(indices) + 16 > len(data):
        raise ValueError('Incomplete map tile.')
    return b''.join(data[start+i:start+i+16] for i in indices)


def png(blocks):
    rgba = ctypes.create_string_buffer(300 * 300 * 4)
    decoder()(blocks, 300, 300, 8, 8, True, rgba)
    rows = b''.join(b'\0' + rgba[i:i+1200] for i in range(0, len(rgba), 1200))

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 300, 300, 8, 6, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(rows, 2)) + chunk(b'IEND', b''))
