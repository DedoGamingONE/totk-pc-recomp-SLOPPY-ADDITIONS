"""The game files the co-op tools read and write: the RomFS (seen through mods), zstd with the game's dictionaries, and the
SARC, BYML and resource size table formats. Python 3.14 (compression.zstd), nothing else.

A BYML document is plain Python: dict, list, str, bytes, bool, None, int (signed 32 bits) and float (32 bits). The other
number types are UInt, Long, ULong and Double, so what is read is written back with the types it had.
"""
import json
import struct
import zlib
from pathlib import Path

try:
    from compression import zstd
except ImportError:   # an older Python: the tools' main() says so
    zstd = None


# ---- the RomFS

class RomFS:
    """An install's RomFS (romfs.bin with index.json) below any number of mod folders; the first folder with a file wins."""

    def __init__(self, root, over=()):
        root = Path(root)
        listing = json.loads((root / 'index.json').read_text(encoding='utf-8'))
        self.files = {f['path']: (f['offset'], f['size']) for f in listing['files']}
        self.image = (root / 'romfs.bin').open('rb')
        self.over = [Path(folder) for folder in over]
        self.dictionaries = {}
        for data in sarc_read(zstd.decompress(self.raw('Pack/ZsDic.pack.zs'))).values():
            if data[:4] == b'\x37\xa4\x30\xec':
                self.dictionaries[int.from_bytes(data[4:8], 'little')] = zstd.ZstdDict(data)

    def raw(self, path):
        for folder in self.over:
            if (folder / path).is_file():
                return (folder / path).read_bytes()
        if path not in self.files:
            raise FileNotFoundError(f'{path} is not in the RomFS')
        at, size = self.files[path]
        self.image.seek(at)
        return self.image.read(size)

    def __contains__(self, path):
        return path in self.files or any((folder / path).is_file() for folder in self.over)

    def read(self, path):
        """The file's contents, a .zs file's unpacked."""
        data = self.raw(path)
        return zstd.decompress(data, zstd_dict=self.dictionaries.get(frame_dictionary(data))) if path.endswith('.zs') else data

    def newest(self, start):
        """Of a table the game ships once per version (<start><number>.<rest>), the newest one's path."""
        def number(path):
            return max((int(part) for part in path[len(start):].split('.') if part.isdigit()), default=-1)
        return max((path for path in self.files if path.startswith(start)), key=number)

    def pack(self, data, like):
        """data packed as the game's own file `like` is: the same dictionary, named in the frame (the game refuses a frame
        that was made with a dictionary and does not say so)."""
        wanted = frame_dictionary(self.raw(like))
        P = zstd.CompressionParameter
        packer = zstd.ZstdCompressor(options={P.compression_level: 19, P.content_size_flag: 1, P.dict_id_flag: 1},
                                     zstd_dict=self.dictionaries[wanted] if wanted else None)
        out = packer.compress(data, mode=packer.FLUSH_FRAME)
        if frame_dictionary(out) != wanted:
            raise ValueError(f'{like}: packed with dictionary {frame_dictionary(out)} instead of {wanted}')
        return out


def frame_dictionary(frame):
    """The id of the dictionary a zstd frame asks for, 0 for none."""
    flags = frame[4]
    start = 5 if flags & 0x20 else 6
    return int.from_bytes(frame[start:start + (0, 1, 2, 4)[flags & 3]], 'little')


# ---- SARC archives

def sarc_read(data):
    """{member name: its bytes}"""
    if data[:4] != b'SARC' or data[6:8] != b'\xff\xfe':
        raise ValueError('not a little-endian SARC archive')
    head, _, _, start = struct.unpack_from('<HHII', data, 4)
    count = struct.unpack_from('<H', data, head + 6)[0]
    nodes = head + 12
    names = nodes + 16 * count + 8
    members = {}
    for _, name, first, end in struct.iter_unpack('<4I', data[nodes:nodes + 16 * count]):
        at = names + 4 * (name & 0xFFFFFF)
        members[data[at:data.index(0, at)].decode()] = data[start + first:start + end]
    return members


def sarc_write(members):
    def key(name):
        value = 0
        for byte in name.encode():
            value = (value * 0x65 + byte) & 0xFFFFFFFF
        return value
    names, nodes, body = b'', b'', b''
    for name in sorted(members, key=key):
        data = members[name]
        body += bytes(-len(body) % 8)
        nodes += struct.pack('<4I', key(name), 1 << 24 | len(names) // 4, len(body), len(body) + len(data))
        body += data
        text = name.encode() + b'\0'
        names += text + bytes(-len(text) % 4)
    index = struct.pack('<4sHHI', b'SFAT', 12, len(members), 0x65) + nodes + struct.pack('<4sHH', b'SFNT', 8, 0) + names
    start = -(-(0x14 + len(index)) // 16) * 16
    head = struct.pack('<4sHHIIHH', b'SARC', 0x14, 0xFEFF, start + len(body), start, 0x100, 0)
    return (head + index).ljust(start, b'\0') + body


# ---- BYML documents

class UInt(int): pass
class Long(int): pass
class ULong(int): pass
class Double(float): pass


BY_CODE = {0xD1: ('i', int), 0xD2: ('f', float), 0xD3: ('I', UInt), 0xD4: ('q', Long), 0xD5: ('Q', ULong), 0xD6: ('d', Double)}
CODE = {kind: (code, letter) for code, (letter, kind) in BY_CODE.items()}


def byml_read(data):
    if data[:2] not in (b'YB', b'BY'):
        raise ValueError('not a BYML document')
    end = '<' if data[:2] == b'YB' else '>'   # the game's list of flags is big-endian
    keys_at, texts_at, root = struct.unpack_from(end + '3I', data, 4)

    def head(at):
        return data[at], int.from_bytes(data[at + 1:at + 4], 'little' if end == '<' else 'big')

    def texts(at):
        if not at:
            return []
        starts = struct.unpack_from(f'{end}{head(at)[1]}I', data, at + 4)
        return [data[at + s:data.index(0, at + s)].decode() for s in starts]
    keys, strings = texts(keys_at), texts(texts_at)

    def value(code, at):   # at: where the value's own word is
        word = struct.unpack_from(end + 'I', data, at)[0]
        if code == 0xA0:
            return strings[word]
        if code == 0xA1:
            size = struct.unpack_from(end + 'I', data, word)[0]
            return bytes(data[word + 4:word + 4 + size])
        if code == 0xD0:
            return word != 0
        if code == 0xFF:
            return None
        if code in BY_CODE:
            letter, kind = BY_CODE[code]
            return kind(struct.unpack_from(end + letter, data, word if code >= 0xD4 else at)[0])
        return node(word)

    def node(at):
        code, count = head(at)
        at += 4
        if code == 0xC0:
            first = at + (count + 3 & ~3)
            return [value(data[at + i], first + 4 * i) for i in range(count)]
        if code == 0xC1:
            out = {}
            for i in range(count):
                word = struct.unpack_from(end + 'I', data, at + 8 * i)[0]
                key, kind = (word & 0xFFFFFF, word >> 24) if end == '<' else (word >> 8, word & 0xFF)
                out[keys[key]] = value(kind, at + 8 * i + 4)
            return out
        raise ValueError(f'BYML node type {code:#x} is not one of the kinds used here')
    return node(root) if root else None


def byml_write(root, version=7):
    keys, strings = set(), set()

    def collect(value):
        if isinstance(value, str):
            strings.add(value)
        elif isinstance(value, dict):
            keys.update(value)
            for item in value.values():
                collect(item)
        elif isinstance(value, list):
            for item in value:
                collect(item)
    collect(root)
    out = bytearray(16)

    def pad():
        out.extend(bytes(-len(out) % 4))

    def table(texts):
        if not texts:
            return 0, {}
        at, texts = len(out), sorted(t.encode() for t in texts)
        first = 4 + 4 * (len(texts) + 1)
        starts = [first]
        for t in texts:
            starts.append(starts[-1] + len(t) + 1)
        out.extend(struct.pack(f'<{len(starts) + 1}I', 0xC2 | len(texts) << 8, *starts) + b''.join(t + b'\0' for t in texts))
        pad()
        return at, {t.decode(): i for i, t in enumerate(texts)}
    keys_at, key_number = table(keys)
    texts_at, text_number = table(strings)

    def value(item):   # (type, its word); what does not fit in a word is written first
        if item is None:
            return 0xFF, 0
        if isinstance(item, bool):
            return 0xD0, int(item)
        if isinstance(item, str):
            return 0xA0, text_number[item]
        if isinstance(item, (dict, list)):
            return (0xC1 if isinstance(item, dict) else 0xC0), node(item)
        at = len(out)
        if isinstance(item, bytes):
            out.extend(struct.pack('<I', len(item)) + item)
            pad()
            return 0xA1, at
        code, letter = CODE[type(item)]
        packed = struct.pack('<' + letter, item)
        if len(packed) == 4:
            return code, int.from_bytes(packed, 'little')
        out.extend(packed)
        return code, at

    def node(item):
        at, count = len(out), len(item)
        types = count + 3 & ~3
        if isinstance(item, list):
            out.extend(bytes(4 + types + 4 * count))
            struct.pack_into('<I', out, at, 0xC0 | count << 8)
            for i, x in enumerate(item):
                code, word = value(x)
                out[at + 4 + i] = code
                struct.pack_into('<I', out, at + 4 + types + 4 * i, word)
        else:
            out.extend(bytes(4 + 8 * count))
            struct.pack_into('<I', out, at, 0xC1 | count << 8)
            for i, key in enumerate(sorted(item, key=key_number.get)):
                code, word = value(item[key])
                struct.pack_into('<II', out, at + 4 + 8 * i, key_number[key] | code << 24, word)
        return at
    start = node(root) if root is not None else 0
    struct.pack_into('<2sH3I', out, 0, b'YB', version, keys_at, texts_at, start)
    return bytes(out)


# ---- the resource size table: how much memory the game sets aside for each file, by the file's name

class SizeTable:
    def __init__(self, data):
        if data[:6] != b'RESTBL':
            raise ValueError('not a resource size table')
        self.version, self.width, count, self.named = struct.unpack_from('<4I', data, 6)
        self.sizes = dict(struct.iter_unpack('<II', data[22:22 + 8 * count]))
        self.names = data[22 + 8 * count:]   # names whose hashes clash; none of ours

    @staticmethod
    def key(name):
        return zlib.crc32(name.encode())

    def __contains__(self, name):
        return self.key(name) in self.sizes

    def get(self, name):
        return self.sizes.get(self.key(name), 0)

    def raise_to(self, name, size):
        size = int(size) + 0x1F & ~0x1F
        self.sizes[self.key(name)] = max(self.get(name), size)

    def write(self):
        head = b'RESTBL' + struct.pack('<4I', self.version, self.width, len(self.sizes), self.named)
        return head + b''.join(struct.pack('<II', *pair) for pair in sorted(self.sizes.items())) + self.names
