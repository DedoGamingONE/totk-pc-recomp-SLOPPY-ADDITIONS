"""Readers for the companion map: the player's RomFS (romfs.bin + index.json), SARC archives, MSBT messages and
BYML documents. The same readers as tools/compendium-patcher/lib/build_markers.py, kept as a copy so the companion
does not import from tools/."""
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
# Clean-room readers for TotK RomFS, SARC, MSBT, BYML, and MurmurHash3-32
# ---------------------------------------------------------------------------

class Romfs:
    """Read-only accessor for a TotK Recomp romfs folder (romfs.bin + index.json)."""

    def __init__(self, folder):
        self.folder = Path(folder)
        index = json.loads((self.folder / 'index.json').read_text(encoding='utf-8'))
        self.files = {entry['path']: (entry['offset'], entry['size']) for entry in index['files']}
        self._dict_by_name = None
        self._dict_by_id = None
        self._fp = (self.folder / 'romfs.bin').open('rb')

    def close(self):
        if self._fp is not None:
            self._fp.close()
            self._fp = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def raw(self, path: str) -> bytes:
        offset, length = self.files[path]
        self._fp.seek(offset)
        return self._fp.read(length)

    def find(self, prefix: str, suffix: str = '') -> list[str]:
        return sorted(p for p in self.files if p.startswith(prefix) and p.endswith(suffix))

    def _load_dicts(self):
        if self._dict_by_name is None:
            pack = sarc(_zstd_decompress(self.raw('Pack/ZsDic.pack.zs')))
            self._dict_by_name = {name: _zstd_make_dict(blob) for name, blob in pack.items()}
            self._dict_by_id = {}
            for blob, zd in zip(pack.values(), self._dict_by_name.values()):
                if len(blob) >= 8 and blob[:4] == b'\x37\xa4\x30\xec':
                    did = struct.unpack_from('<I', blob, 4)[0]
                    self._dict_by_id[did] = zd

    def decompress_bytes(self, data: bytes, path_hint: str = '') -> bytes:
        self._load_dicts()
        # Match dictionary directly by Zstd frame header dictionary ID when available.
        if _stdlib_zstd is not None:
            did = _stdlib_zstd.get_frame_info(data).dictionary_id
            if did:
                zd = self._dict_by_id.get(did)
                if zd is not None:
                    return _zstd_decompress(data, zd)
            else:
                return _zstd_decompress(data, None)
        # Fallback order when using the third-party zstandard package.
        hint_key = (
            'pack.zsdic' if path_hint.endswith('.pack.zs')
            else 'bcett.byml.zsdic' if path_hint.endswith('.bcett.byml.zs')
            else 'zs.zsdic'
        )
        zerrs = _zstd_error_types()
        for dic in (self._dict_by_name.get(hint_key), None, *self._dict_by_name.values()):
            try:
                return _zstd_decompress(data, dic)
            except zerrs:
                continue
        raise ValueError(f'failed to decompress Zstd frame for {path_hint or "<memory>"}')

    def read(self, path: str) -> bytes:
        raw = self.raw(path)
        return self.decompress_bytes(raw, path) if path.endswith('.zs') else raw


def sarc(data: bytes) -> dict[str, bytes]:
    """Unpack a Nintendo SARC archive into ``{member_path: member_bytes}``."""
    if len(data) < 0x14 or data[:4] != b'SARC':
        raise ValueError('not a SARC archive')
    endian = '<' if data[6:8] == b'\xff\xfe' else '>'
    hdr_len = struct.unpack_from(endian + 'H', data, 4)[0]
    data_base = struct.unpack_from(endian + 'I', data, 12)[0]
    if data[hdr_len:hdr_len + 4] != b'SFAT':
        raise ValueError('missing SFAT section in SARC')
    sfat_len, node_count = struct.unpack_from(endian + 'HH', data, hdr_len + 4)
    node_pos = hdr_len + sfat_len
    nodes = [struct.unpack_from(endian + 'IIII', data, node_pos + 16 * i) for i in range(node_count)]
    sfnt_pos = node_pos + 16 * node_count
    if data[sfnt_pos:sfnt_pos + 4] != b'SFNT':
        raise ValueError('missing SFNT section in SARC')
    sfnt_len = struct.unpack_from(endian + 'H', data, sfnt_pos + 4)[0]
    str_base = sfnt_pos + sfnt_len
    members: dict[str, bytes] = {}
    for name_hash, flags_and_off, lo, hi in nodes:
        if flags_and_off & 0x01000000:
            name_start = str_base + (flags_and_off & 0xFFFFFF) * 4
            name_end = data.index(b'\x00', name_start)
            name = data[name_start:name_end].decode('utf-8')
        else:
            name = f'{name_hash:08x}'
        members[name] = data[data_base + lo:data_base + hi]
    return members


def _strip_msbt_controls(raw: bytes, endian: str = '<') -> str:
    """Decode UTF-16 MSBT text while skipping 0x000E/0x000F inline control tags."""
    units = struct.unpack_from(f'{endian}{len(raw) // 2}H', raw, 0)
    chars: list[str] = []
    idx = 0
    total = len(units)
    while idx < total:
        code = units[idx]
        if code == 0:
            break
        if code == 0x000E:
            payload_bytes = units[idx + 3] if idx + 3 < total else 0
            idx += 4 + payload_bytes // 2
            continue
        if code == 0x000F:
            idx += 3
            continue
        chars.append(chr(code))
        idx += 1
    return ''.join(chars)


def msbt(data: bytes) -> dict[str, str]:
    """Parse a Nintendo MSBT (``MsgStdBn``) file into ``{label: plain_text}``."""
    if len(data) < 0x20 or data[:8] != b'MsgStdBn':
        raise ValueError('not an MSBT file')
    endian = '<' if data[8:10] == b'\xff\xfe' else '>'
    section_count = struct.unpack_from(endian + 'H', data, 0x0E)[0]
    pos = 0x20
    label_to_idx: dict[str, int] = {}
    entries: list[str] = []
    for _ in range(section_count):
        tag = data[pos:pos + 4]
        sec_size = struct.unpack_from(endian + 'I', data, pos + 4)[0]
        body = pos + 16
        if tag == b'LBL1':
            bucket_count = struct.unpack_from(endian + 'I', data, body)[0]
            for b in range(bucket_count):
                cnt, rel_off = struct.unpack_from(endian + 'II', data, body + 4 + 8 * b)
                cur = body + rel_off
                for _ in range(cnt):
                    slen = data[cur]
                    label = data[cur + 1:cur + 1 + slen].decode('utf-8')
                    msg_idx = struct.unpack_from(endian + 'I', data, cur + 1 + slen)[0]
                    label_to_idx[label] = msg_idx
                    cur += 5 + slen
        elif tag == b'TXT2':
            msg_count = struct.unpack_from(endian + 'I', data, body)[0]
            offs = list(struct.unpack_from(f'{endian}{msg_count}I', data, body + 4))
            offs.append(sec_size)
            entries = [_strip_msbt_controls(data[body + offs[i]:body + offs[i + 1]], endian) for i in range(msg_count)]
        pos = ((body + sec_size) + 15) & ~15
    return {lbl: entries[i] for lbl, i in label_to_idx.items() if i < len(entries)}


def byml(data: bytes):
    """Decode a Nintendo BYML (v2-v7) binary document into Python primitives."""
    if len(data) < 16 or data[:2] not in (b'YB', b'BY'):
        raise ValueError('not a BYML document')
    endian = '<' if data[:2] == b'YB' else '>'
    byteorder = 'little' if endian == '<' else 'big'
    _, key_table_off, str_table_off, root_off = struct.unpack_from(endian + 'HIII', data, 2)

    def read_u24(at: int) -> int:
        return int.from_bytes(data[at:at + 3], byteorder)

    def load_string_table(table_off: int) -> list[str]:
        if not table_off:
            return []
        cnt = read_u24(table_off + 1)
        rel_offs = struct.unpack_from(f'{endian}{cnt}I', data, table_off + 4)
        out = []
        for rel in rel_offs:
            start = table_off + rel
            end = data.index(b'\x00', start)
            out.append(data[start:end].decode('utf-8'))
        return out

    key_table = load_string_table(key_table_off)
    str_table = load_string_table(str_table_off)

    def decode_scalar(vtype: int, raw: int):
        if vtype == 0xA0:
            return str_table[raw]
        if vtype == 0xD0:
            return bool(raw)
        if vtype == 0xD1:
            return raw - 0x100000000 if raw >= 0x80000000 else raw
        if vtype == 0xD2:
            return struct.unpack(endian + 'f', struct.pack(endian + 'I', raw))[0]
        if vtype == 0xD3:
            return raw
        if vtype == 0xD4:
            return struct.unpack_from(endian + 'q', data, raw)[0]
        if vtype == 0xD5:
            return struct.unpack_from(endian + 'Q', data, raw)[0]
        if vtype == 0xD6:
            return struct.unpack_from(endian + 'd', data, raw)[0]
        if vtype == 0xFF:
            return None
        if vtype in (0xC0, 0xC1, 0x20, 0x21):
            return decode_node(raw)
        return raw

    def decode_node(off: int):
        ntype = data[off]
        count = read_u24(off + 1)
        if ntype == 0xC0:
            types = data[off + 4:off + 4 + count]
            vals_off = off + 4 + ((count + 3) & ~3)
            raws = struct.unpack_from(f'{endian}{count}I', data, vals_off)
            return [decode_scalar(types[i], raws[i]) for i in range(count)]
        if ntype == 0xC1:
            result = {}
            cur = off + 4
            for _ in range(count):
                kidx = read_u24(cur)
                vtype = data[cur + 3]
                raw = struct.unpack_from(endian + 'I', data, cur + 4)[0]
                result[key_table[kidx]] = decode_scalar(vtype, raw)
                cur += 8
            return result
        raise ValueError(f'unsupported BYML container node 0x{ntype:02x}')

    return decode_node(root_off) if root_off else None
