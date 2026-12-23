"""The larger Dream Home's save layout (runtime/house_schema.c) against a player's RomFS.

usage: house_schema_check.py <clang> <romfs> [<romfs> ...]     (Python 3.14, or one with compression.zstd)

Grows GameData/GameDataList of each RomFS and compares the whole decoded list with the original one: only the house's
entries and the save's size may differ. The same list in the other byte order, a list grown twice, and cut or damaged
ones are tried too. Reads the RomFS only; the library goes to a temporary folder.
"""
import ctypes
import random
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/compendium-patcher/lib')]
from build_markers import Romfs, byml   # noqa: E402

ROOMS, LINKS = 128, 384
BITS = lambda n: (n + 31) // 32 * 4
EXTRA = (ROOMS - 15) * (4 * 12 + 4 + 4) + (LINKS - 45) * 8 + 2 * (BITS(ROOMS) - BITS(15))
COLUMNS = {'BoolArray': {0x6920f183: ROOMS, 0x8c826fcf: ROOMS},
           'IntArray': {0xdef0c1e8: ROOMS, 0xb14bbc7d: LINKS, 0x1490c82d: LINKS},
           'Vector3Array': {h: ROOMS for h in (0x4c0f73c3, 0xb2c356c9, 0x6ff2a262, 0xd246120a)}}
SIZES = {('Struct', 0xae42add5): ROOMS, ('Struct', 0xa102b1e7): LINKS, ('EnumArray', 0x03d73841): ROOMS}
LIMIT = 0xc0bbb7b2


def expected(raw):
    doc, hits = byml(raw), 0
    for kind, rows in doc['Data'].items():
        for row in rows:
            h = row['Hash']
            if h in COLUMNS.get(kind, {}):
                n, first = COLUMNS[kind][h], row['DefaultValue']
                assert len(first) == n * 15 // 128 and all(v == first[0] for v in first)
                row['DefaultValue'] = [first[0]] * n
            elif (kind, h) in SIZES:
                assert row['Size'] == SIZES[kind, h] * 15 // 128
                row['Size'] = SIZES[kind, h]
            elif kind == 'Int' and h == LIMIT:
                assert row['DefaultValue'] == 15
                row['DefaultValue'] = ROOMS
            else:
                continue
            hits += 1
    assert hits == 13, hits
    doc['MetaData']['SaveDataSize'][0] += EXTRA
    doc['MetaData']['AllDataSaveSize'] += EXTRA
    return doc


def swapped(raw):
    """The BYML in the other byte order: every node reached once, strings as they are."""
    out, src, dst = bytearray(raw), '<' if raw[:2] == b'YB' else '>', '>' if raw[:2] == b'YB' else '<'
    out[:2], seen = raw[1::-1], set()
    out[2:4] = raw[3:1:-1]
    u32 = lambda at: struct.unpack_from(src + 'I', raw, at)[0]

    def put(at):
        struct.pack_into(dst + 'I', out, at, u32(at))

    def u24(at):
        out[at:at + 3] = raw[at:at + 3][::-1]
        return int.from_bytes(raw[at:at + 3], 'little' if src == '<' else 'big')

    todo = []
    for at in (4, 8, 12):
        put(at)
        if u32(at):
            todo.append(u32(at))
    while todo:
        at = todo.pop()
        if at in seen:
            continue
        seen.add(at)
        kind, n = raw[at], u24(at + 1)
        if kind == 0xc2:
            for i in range(n + 1):
                put(at + 4 + 4 * i)
        elif kind == 0xc0:
            values = at + 4 + (n + 3 & ~3)
            for i in range(n):
                put(values + 4 * i)
                child(raw[at + 4 + i], u32(values + 4 * i), todo, seen, raw, out, src, dst)
        elif kind == 0xc1:
            for i in range(n):
                e = at + 4 + 8 * i
                u24(e)
                put(e + 4)
                child(raw[e + 3], u32(e + 4), todo, seen, raw, out, src, dst)
        else:
            raise AssertionError(f'node {kind:#x} at {at:#x}')
    return bytes(out)


def child(kind, value, todo, seen, raw, out, src, dst):
    if kind in (0xc0, 0xc1):
        todo.append(value)
    elif kind in (0xd4, 0xd5, 0xd6) and value not in seen:   # 64-bit values lie apart
        seen.add(value)
        struct.pack_into(dst + 'Q', out, value, struct.unpack_from(src + 'Q', raw, value)[0])


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    with tempfile.TemporaryDirectory() as tmp:
        lib = Path(tmp) / ('schema.dll' if sys.platform == 'win32' else 'schema.so')
        subprocess.run([sys.argv[1], '-O1', '-Wall', '-Wextra', '-Werror', '-shared', '-o', str(lib),
                        str(ROOT / 'runtime/house_schema.c')], check=True)
        dll = ctypes.CDLL(str(lib))
        for folder in sys.argv[2:]:
            check(dll, folder)
        if sys.platform == 'win32':
            ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(dll._handle))


def check(dll, folder):
    def grow(raw):
        out, n, why = ctypes.c_void_p(), ctypes.c_size_t(), ctypes.c_char_p()
        ok = dll.house_schema_expand(raw, ctypes.c_size_t(len(raw)), ctypes.byref(out), ctypes.byref(n), ctypes.byref(why))
        got = ctypes.string_at(out, n.value) if ok else None
        return got, why.value.decode()   # the buffer is left to the process: the C runtimes may differ

    with Romfs(folder) as rom:
        path, = rom.find('GameData/GameDataList.', '.byml.zs')
        raw = rom.read(path)
    want = expected(raw)
    got, why = grow(raw)
    assert got, why
    assert byml(got) == want, 'the list differs elsewhere'
    other = swapped(raw)
    assert byml(other) == byml(raw), 'the test\'s own byte order swap'
    got2, why = grow(other)
    assert got2 and byml(got2) == want, why
    again, why = grow(got)
    assert not again and 'length' in why, why
    rng, refused = random.Random(1), 0
    for bad in (b'', raw[:15], raw[:16], raw[:len(raw) // 2], raw[:-4096]):
        assert not grow(bad)[0]
    for _ in range(60):   # damage: refused or grown, never a crash
        cut = bytearray(raw)
        for _ in range(200):
            struct.pack_into('<I', cut, rng.randrange(0, len(cut) // 4) * 4, rng.getrandbits(32))
        refused += not grow(bytes(cut))[0]
    print(f'{path}: {len(raw)} -> {len(got)} bytes, save +{EXTRA}; both byte orders; {refused}/60 damaged lists refused')


if __name__ == '__main__':
    main()
