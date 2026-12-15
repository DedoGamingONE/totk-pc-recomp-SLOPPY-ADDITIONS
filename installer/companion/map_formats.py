"""Readers for the companion map, shared with tools/compendium-patcher/lib/build_markers.py.

RomFS, SARC, MSBT, BYML readers and the TotK map/quest/outfit extraction logic are adapted
from totk-progress (https://github.com/phatnguyen-v1/totk-progress, commit c839387),
licensed under the MIT License:

  MIT License
  Copyright (c) 2026 phatnguyen-v1
  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:
  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.
"""
import json
import struct
from pathlib import Path


try:
    from compression import zstd as _stdlib_zstd
except ImportError:
    _stdlib_zstd = None

try:
    import zstandard as _pkg_zstd
except ImportError:
    _pkg_zstd = None


def _zstd_make_dict(raw: bytes):
    if _stdlib_zstd is not None:
        return _stdlib_zstd.ZstdDict(raw)
    if _pkg_zstd is not None:
        return _pkg_zstd.ZstdCompressionDict(raw)
    raise RuntimeError('Python 3.14 (compression.zstd) or the zstandard package is required.')


def _zstd_decompress(data: bytes, dic=None) -> bytes:
    if _stdlib_zstd is not None:
        return _stdlib_zstd.decompress(data, zstd_dict=dic) if dic is not None else _stdlib_zstd.decompress(data)
    if _pkg_zstd is not None:
        dz = _pkg_zstd.ZstdDecompressor(dict_data=dic) if dic is not None else _pkg_zstd.ZstdDecompressor()
        return dz.decompress(data, max_output_size=1 << 28)
    raise RuntimeError('Python 3.14 (compression.zstd) or the zstandard package is required.')


def _zstd_error_types():
    errs = []
    if _stdlib_zstd is not None:
        errs.append(_stdlib_zstd.ZstdError)
    if _pkg_zstd is not None:
        errs.append(_pkg_zstd.ZstdError)
    return tuple(errs) or (ValueError,)


# ---------------------------------------------------------------------------
# Minimal readers for TotK RomFS, SARC, MSBT, BYML (from totk-progress, MIT)
# ---------------------------------------------------------------------------

class Romfs:
    """TotK Recomp keeps the romfs as one romfs.bin plus index.json (path, offset, size)."""

    def __init__(self, folder):
        self.folder = Path(folder)
        index = json.loads((self.folder / 'index.json').read_text(encoding='utf-8'))
        self.files = {f['path']: (f['offset'], f['size']) for f in index['files']}
        self._dicts = None
        self._bin = open(self.folder / 'romfs.bin', 'rb')

    def close(self):
        if self._bin is not None:
            self._bin.close()
            self._bin = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def raw(self, path: str) -> bytes:
        off, size = self.files[path]
        self._bin.seek(off)
        return self._bin.read(size)

    def find(self, prefix: str, suffix: str = '') -> list[str]:
        return sorted(p for p in self.files if p.startswith(prefix) and p.endswith(suffix))

    def dicts(self):
        if self._dicts is None:
            pack = sarc(_zstd_decompress(self.raw('Pack/ZsDic.pack.zs')))
            self._dicts = {n: _zstd_make_dict(d) for n, d in pack.items()}
        return self._dicts

    def decompress_bytes(self, data: bytes, path_hint: str = '') -> bytes:
        if path_hint.endswith('.pack.zs'):
            d = self.dicts().get('pack.zsdic')
        elif path_hint.endswith('.bcett.byml.zs'):
            d = self.dicts().get('bcett.byml.zsdic')
        else:
            d = self.dicts().get('zs.zsdic')
        zerrs = _zstd_error_types()
        for dic in (d, None):
            try:
                return _zstd_decompress(data, dic)
            except zerrs:
                continue
        raise ValueError(f'cannot decompress {path_hint or "<bytes>"}')

    def read(self, path: str) -> bytes:
        data = self.raw(path)
        if not path.endswith('.zs'):
            return data
        return self.decompress_bytes(data, path)


def sarc(data: bytes) -> dict[str, bytes]:
    """{name: bytes} of a SARC archive."""
    if data[:4] != b'SARC':
        raise ValueError('not a SARC archive')
    bom = data[6:8]
    e = '<' if bom == b'\xff\xfe' else '>'
    data_start = struct.unpack_from(e + 'I', data, 0x0C)[0]
    sfat = 0x14
    count = struct.unpack_from(e + 'H', data, sfat + 6)[0]
    nodes = [struct.unpack_from(e + 'IIII', data, sfat + 12 + i * 16) for i in range(count)]
    sfnt = sfat + 12 + count * 16
    names_start = sfnt + 8
    out = {}
    for _hash, attr, start, end in nodes:
        if attr & 0x01000000:
            name_off = (attr & 0xFFFF) * 4
            name = data[names_start + name_off:data.index(b'\0', names_start + name_off)].decode('utf-8')
        else:
            name = f'{_hash:08x}'
        out[name] = data[data_start + start:data_start + end]
    return out


def _clean_msbt_text(raw: bytes) -> str:
    """UTF-16LE text with control tags (0x0E group type size data, 0x0F close) removed."""
    out = []
    i = 0
    n = len(raw) // 2
    chars = struct.unpack(f'<{n}H', raw[:n * 2])
    while i < n:
        c = chars[i]
        if c == 0:
            break
        if c == 0x0E:
            size = chars[i + 3] if i + 3 < n else 0
            i += 4 + size // 2
            continue
        if c == 0x0F:
            i += 3
            continue
        out.append(chr(c))
        i += 1
    return ''.join(out)


def msbt(data: bytes) -> dict[str, str]:
    """{label: text} of an MSBT message file."""
    if data[:8] != b'MsgStdBn':
        raise ValueError('not an MSBT file')
    e = '<' if data[8:10] == b'\xff\xfe' else '>'
    sections = struct.unpack_from(e + 'H', data, 0x0E)[0]
    off = 0x20
    labels, texts = {}, []
    for _ in range(sections):
        magic = data[off:off + 4]
        size = struct.unpack_from(e + 'I', data, off + 4)[0]
        body = off + 16
        if magic == b'LBL1':
            groups = struct.unpack_from(e + 'I', data, body)[0]
            for g in range(groups):
                cnt, loff = struct.unpack_from(e + 'II', data, body + 4 + g * 8)
                p = body + loff
                for _ in range(cnt):
                    ln = data[p]
                    name = data[p + 1:p + 1 + ln].decode('utf-8')
                    idx = struct.unpack_from(e + 'I', data, p + 1 + ln)[0]
                    labels[name] = idx
                    p += 1 + ln + 4
        elif magic == b'TXT2':
            cnt = struct.unpack_from(e + 'I', data, body)[0]
            offs = [struct.unpack_from(e + 'I', data, body + 4 + i * 4)[0] for i in range(cnt)] + [size]
            texts = [_clean_msbt_text(data[body + offs[i]:body + offs[i + 1]]) for i in range(cnt)]
        off = body + size
        off = (off + 15) & ~15
    return {name: texts[idx] for name, idx in labels.items() if idx < len(texts)}


def byml(data: bytes):
    """Parse a BYML (v2-v7) document into Python objects."""
    e = '<' if data[:2] == b'YB' else '>'
    _ver, key_off, str_off, root_off = struct.unpack_from(e + 'HIII', data, 2)

    def strtab(off):
        if not off:
            return []
        cnt = int.from_bytes(data[off + 1:off + 4], 'little' if e == '<' else 'big')
        offs = struct.unpack_from(e + f'{cnt}I', data, off + 4)
        return [data[off + o:data.index(b'\0', off + o)].decode('utf-8') for o in offs]

    keys, strings = strtab(key_off), strtab(str_off)

    def value(t, raw):
        if t == 0xA0:
            return strings[raw]
        if t == 0xD0:
            return bool(raw)
        if t == 0xD1:
            return struct.unpack(e + 'i', struct.pack(e + 'I', raw))[0]
        if t == 0xD2:
            return struct.unpack(e + 'f', struct.pack(e + 'I', raw))[0]
        if t == 0xD3:
            return raw
        if t in (0xD4, 0xD5, 0xD6):
            return struct.unpack_from(e + {0xD4: 'q', 0xD5: 'Q', 0xD6: 'd'}[t], data, raw)[0]
        if t == 0xFF:
            return None
        if t in (0xC0, 0xC1, 0x20, 0x21):
            return node(raw)
        return raw

    def node(off):
        t = data[off]
        cnt = int.from_bytes(data[off + 1:off + 4], 'little' if e == '<' else 'big')
        if t == 0xC0:
            types = data[off + 4:off + 4 + cnt]
            vals = off + 4 + ((cnt + 3) & ~3)
            return [value(types[i], struct.unpack_from(e + 'I', data, vals + i * 4)[0]) for i in range(cnt)]
        if t == 0xC1:
            out = {}
            for i in range(cnt):
                p = off + 4 + i * 8
                k = int.from_bytes(data[p:p + 3], 'little' if e == '<' else 'big')
                vt = data[p + 3]
                out[keys[k]] = value(vt, struct.unpack_from(e + 'I', data, p + 4)[0])
            return out
        raise ValueError(f'unsupported BYML node 0x{t:02x}')

    return node(root_off) if root_off else None
