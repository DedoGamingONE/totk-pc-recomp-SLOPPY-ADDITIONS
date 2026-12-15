"""Build the ZGW Complete Map offline datasets on the player's own PC.

Combines:
- The player's stock ZGW 1.0.8 app.asar (159 custom ZGW chests + armor wiki pages)
- The player's Zelda Dungeon maps zip (public/totk/markers + src/totk.ts)
- The player's TotK Recomp romfs folder (romfs.bin + index.json: shrines, lightroots,
  koroks, caves, bubbulfrogs, bosses, chests, 253 quests, 135 vanilla armor pieces & shops)
- Optionally the player's installed ZGW mod Mals/USen.Product.*.sarc.zs (for the 67
  renamed vanilla armor pieces)

Writes the six JSON datasets the map edition reads from /dist/map-app/data/:
  map-markers.json, labels.json, objects.json, quests.json, outfits.json, save-index.json

Uses Python 3.14's built-in compression.zstd (shipped in TotK Recomp's build-kit\\python)
with a fallback to the third-party zstandard package. No Node.js or Pillow required.
"""
import argparse
import html
import json
import math
import re
import struct
import sys
import time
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


def mmh3(text: str, seed: int = 0) -> int:
    """Public-domain MurmurHash3 x86-32 (Austin Appleby) over UTF-8 text."""
    raw = text.encode('utf-8')
    length = len(raw)
    h = seed & 0xFFFFFFFF
    nblocks = length // 4
    for i in range(nblocks):
        k = struct.unpack_from('<I', raw, i * 4)[0]
        k = (k * 0xCC9E2D51) & 0xFFFFFFFF
        k = ((k << 15) | (k >> 17)) & 0xFFFFFFFF
        k = (k * 0x1B873593) & 0xFFFFFFFF
        h ^= k
        h = ((h << 13) | (h >> 19)) & 0xFFFFFFFF
        h = (h * 5 + 0xE6546B64) & 0xFFFFFFFF
    rem = raw[nblocks * 4:]
    if rem:
        k = int.from_bytes(rem, 'little')
        k = (k * 0xCC9E2D51) & 0xFFFFFFFF
        k = ((k << 15) | (k >> 17)) & 0xFFFFFFFF
        k = (k * 0x1B873593) & 0xFFFFFFFF
        h ^= k
    h ^= length
    h ^= h >> 16
    h = (h * 0x85EBCA6B) & 0xFFFFFFFF
    h ^= h >> 13
    h = (h * 0xC2B2AE35) & 0xFFFFFFFF
    h ^= h >> 16
    return h


# ---------------------------------------------------------------------------
# ASAR reader (reads ZGW chests + wiki pages straight from stock app.asar)
# ---------------------------------------------------------------------------

class AsarReader:
    def __init__(self, path):
        self.path = Path(path)
        self._f = open(self.path, 'rb')
        head = self._f.read(16)
        header_size = struct.unpack('<I', head[4:8])[0]
        json_len = struct.unpack('<I', head[12:16])[0]
        self._base = 8 + header_size
        root = json.loads(self._f.read(json_len).decode('utf-8'))
        self.files = {}

        def walk(node, prefix):
            for name, entry in node.get('files', {}).items():
                p = f'{prefix}/{name}'
                if 'files' in entry:
                    walk(entry, p)
                else:
                    self.files[p] = (int(entry['offset']), int(entry['size']))

        walk(root, '')

    def close(self):
        if self._f is not None:
            self._f.close()
            self._f = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def read_text(self, path: str) -> str:
        off, size = self.files[path]
        self._f.seek(self._base + off)
        return self._f.read(size).decode('utf-8')


# ---------------------------------------------------------------------------
# Clean-room RomFS extractors (world markers, quests, armor & shops)
# ---------------------------------------------------------------------------

SCHEMA_LOCATIONS = {
    'Obj_AutoBuilderDraft_00': 'SmeltShopGolem_10',
    'Obj_AutoBuilderDraft_01': 'MinusField_Rito',
    'Obj_AutoBuilderDraft_02': 'SmeltShopGolem_01',
    'Obj_AutoBuilderDraft_03': 'SmeltShopGolem_03',
    'Obj_AutoBuilderDraft_04': 'MinusField_Hateno',
    'Obj_AutoBuilderDraft_05': 'SmeltShopGolem_09',
    'Obj_AutoBuilderDraft_06': 'SmeltShopGolem_06',
    'Obj_AutoBuilderDraft_07': 'SmeltShopGolem_02',
    'Obj_AutoBuilderDraft_08': 'SmeltShopGolem_07',
    'Obj_AutoBuilderDraft_09': 'MinusField_Goron',
    'Obj_AutoBuilderDraft_10': 'MinusField_StartPoint',
    'Obj_AutoBuilderDraft_11': 'MinusField_StartPoint',
}
OVERWORLD_BOSS_KEYS = {
    'Giant': 'hinoxes',
    'Golem': 'taluses',
    'Sandworm': 'moldugas',
    'Zonau': 'flux_constructs',
    'Mogurudo': 'froxes',
    'Drake': 'gleeoks',
}
KOROK_PUZZLE_NAMES = {
    None: 'Lift the rock', 1: 'Glowing light', 2: 'Dive through the light', 3: 'Flower trail',
    4: 'Race to the goal', 5: 'Moving light', 6: 'Complete the rock pattern', 7: 'Offering plate',
    8: 'Pinwheel balloons', 9: 'Shoot the balloon', 10: 'Hanging acorn', 11: 'Land on the target',
    12: 'Provide shelter', 13: 'Repair the roof', 15: 'Block puzzle', 17: 'Catch the light',
    18: 'Touch the target', 19: 'Catch the seed', 20: 'Pull the plug', 23: 'Through the roof',
    24: 'Boulder stand', 25: 'Ring the bell',
}
RE_MARKER_PLACE = re.compile(r'^(DemonStatue_\d+|SmallDemonStatue|SmeltShopGolem_\d+|ForgeShopGolem)$')
RE_DISCOVERABLE_CAT = re.compile(r'^(City|Dungeon|SkyArchipelago|Stable|SpotBig.*|SpotMiddle\w+)$')
RE_MAP_UNIT = re.compile(
    r'Banc/(MainField|MinusField)/([A-J]-\d_(Static|Dynamic)|Sky/.*|Cave/.*|DeepHole/.*|LargeDungeon/.*|Castle/.*)\.bcett\.byml\.zs$'
)
MAP_BUCKETS = (
    'shrines', 'lightroots', 'hidden_koroks', 'carry_koroks', 'bubbuls', 'locations', 'caves', 'wells', 'chasms',
    'skyview_towers', 'great_fairies', 'hinoxes', 'taluses', 'moldugas', 'flux_constructs', 'froxes', 'gleeoks',
    'lynels', 'old_maps', 'sages_wills', 'addison_signposts', 'schema_stones', 'yiga_schematics', 'dragon_tears',
    'armor_chests', 'treasure_chests',
)
SHOP_ACTOR_PREFIXES = ('Npc_', 'TwnObj_DemonStatue', 'FldObj_AmosStatue')
CHALLENGE_CATEGORIES = {'Main': 'main', 'ImportantMini': 'side_adventure', 'Sub': 'shrine', None: 'side_quest'}
ARMOR_SLOTS = {'Head': 'head', 'Upper': 'body', 'Lower': 'legs'}
SETTLEMENT_CATS = ('City', 'District', 'Stable')
ARMOR_SERIES_NAMES = {
    'Hylia': 'Hylian set', 'HyliaArmor': "Soldier's set", 'Climb': 'Climbing set', 'Sheikah': 'Stealth set',
    'NightGlow': 'Radiant set', 'Gerudo': 'Desert Voe set', 'Goron': 'Flamebreaker set', 'Rito': 'Snowquill set',
    'Zora': 'Zora set', 'Rubber': 'Rubber set', 'Power': 'Barbarian set', 'Korok': 'Set of the Wild',
    'RoyalGuard': 'Royal Guard set', 'Ancient': 'Divine Helms', 'Dark': 'Dark set', 'Phantom': 'Phantom set',
    'PhantomGanon': 'Evil Spirit set', 'Tingle': "Tingle's set", 'Kishin': 'Fierce Deity set',
    'OcarinaOfTime': 'Set of Time', 'WindWaker': 'Set of the Wind', 'TwilightPrincess': 'Set of Twilight',
    'SkywardSword': 'Set of the Sky', 'Zelda1': 'Set of the Hero', 'Awakening': 'Set of Awakening',
    'ChemicalFire': 'Ember set', 'ChemicalIce': 'Frostbite set', 'ChemicalElectric': 'Charged set',
    'Diving': 'Glide set', 'LightEmission': "Miner's set", 'MagicArmor': 'Mystic set', 'NotSlippy': 'Froggy set',
    'UnderGround': 'Depths set', 'Yiga': 'Yiga set', 'Zonanium': 'Zonaite set', 'Archaic': 'Archaic set',
}
ARMOR_ID_GROUPS = {
    **{k: 'Gerudo jewelry' for k in ('024', '025', '026', '027', '028', '029')},
    **{k: 'Monster masks' for k in ('045', '055', '056', '1125', '022')},
    **{k: 'Archaic set' for k in ('1043', '1044')},
    **{k: 'Boots' for k in ('049', '141')},
}
ARMOR_EFFECT_LABELS = {
    'ResistCold': 'Cold resistance', 'ResistHot': 'Heat resistance', 'ResistElectric': 'Shock resistance',
    'ResistBurn': 'Flame guard', 'ResitLightning': 'Lightning proof', 'SwimSpeedUp': 'Swim speed up',
    'QuietnessUp': 'Stealth up', 'ClimbSpeedUp': 'Climb speed up', 'AttackUp': 'Attack up',
    'AttackUpCold': 'Attack up (cold)', 'AttackUpHot': 'Attack up (heat)', 'AttackUpThunderstorm': 'Attack up (storms)',
    'SandMoveUp': 'Sand speed up', 'SnowMoveUp': 'Snow speed up', 'MiasmaGuard': 'Gloom resistance',
    'NightGlow': 'Glows at night', 'LightEmission': 'Glow', 'DivingMobilityUp': 'Skydive mobility up',
    'NotSlippy': 'Slip resistance', 'RupeeGuard': 'Rupee padding', 'DecreaseZonauEnergy': 'Zonaite charge up',
    'EnableUseSwordBeam': 'Master Sword beam up', 'MaskMoriblin': 'Disguise (Moblins)',
    'MaskLizalfos': 'Disguise (Lizalfos)', 'MaskLynel': 'Disguise (Lynels)', 'MaskAll': 'Disguise (monsters)',
    'MaskBokoblin': 'Disguise (Bokoblins)', 'MaskHorablin': 'Disguise (Horriblins)', 'Disguise': 'Disguise',
}


def _stem(path: str) -> str:
    return path.rsplit('/', 1)[-1].split('.', 1)[0] if path else ''


def _xyz_dict(vec) -> dict:
    return {'x': round(vec[0], 2), 'y': round(vec[1], 2), 'z': round(vec[2], 2)}


def _xyz_list(vec) -> list[float]:
    coords = vec if isinstance(vec, (list, tuple)) else (vec['x'], vec['y'], vec['z'])
    return [round(coords[0], 1), round(coords[1], 1), round(coords[2], 1)]


def _dist3(a, b) -> float:
    return math.dist((a[0], a[1], a[2]), (b[0], b[1], b[2]))


def _closest_point(candidates, target, max_dist: float | None = None):
    best_pt, best_d = None, float('inf')
    for pt in candidates:
        d = _dist3(pt, target)
        if d < best_d:
            best_d, best_pt = d, pt
    if best_pt is not None and (max_dist is None or best_d <= max_dist):
        return best_pt
    return None


def _group_flower_trails(flowers: list[tuple[list[float], int | None]], radius: float = 60.0) -> list[list[list[float]]]:
    """Cluster nearby Korok chase flowers via BFS and order each cluster greedily from its starter."""
    total = len(flowers)
    visited = [False] * total
    trails: list[list[list[float]]] = []
    for start_idx in range(total):
        if visited[start_idx]:
            continue
        comp: list[int] = []
        queue = [start_idx]
        visited[start_idx] = True
        while queue:
            u = queue.pop()
            comp.append(u)
            pos_u = flowers[u][0]
            for v in range(total):
                if not visited[v] and _dist3(pos_u, flowers[v][0]) < radius:
                    visited[v] = True
                    queue.append(v)
        head = next((i for i in comp if flowers[i][1] == 1), comp[0])
        ordered = [head]
        remaining = set(comp) - {head}
        cur = head
        while remaining:
            nxt = min(remaining, key=lambda idx: _dist3(flowers[cur][0], flowers[idx][0]))
            ordered.append(nxt)
            remaining.remove(nxt)
            cur = nxt
        trails.append([flowers[i][0] for i in ordered])
    return trails


def _pair_carry_koroks(carry_nodes: dict) -> list[tuple[list[float], list[float]]]:
    routes: list[tuple[list[float], list[float]]] = []
    for gyaml, origin, dst_hashes in carry_nodes.values():
        if gyaml != 'KorokCarryPassenger_Pair':
            continue
        for target_hash in dst_hashes:
            peer = carry_nodes.get(target_hash)
            if peer and peer[0] == 'KorokCarry_Destination':
                routes.append((origin, peer[1]))
                break
    return routes


def _read_msbt(mals: dict[str, bytes], rel_no_ext: str) -> dict[str, str]:
    blob = mals.get(f'{rel_no_ext}.msbt')
    return msbt(blob) if blob is not None else {}


def extract_map_data(rf: Romfs, mals: dict, gd: dict, pouch_rows: list, log):
    """Extract shrines, lightroots, koroks, caves, bosses, chests, and places directly from TotK RomFS."""
    loc_names = {**_read_msbt(mals, 'LocationMsg/Location'), **_read_msbt(mals, 'LocationMsg/Dungeon')}
    draft_names = _read_msbt(mals, 'ActorMsg/AutoBuilderDraft')
    pouch_names = _read_msbt(mals, 'ActorMsg/PouchContent')
    npc_names = _read_msbt(mals, 'ActorMsg/Npc')
    compendium_names = _read_msbt(mals, 'ActorMsg/PictureBook')

    buckets = {k: [] for k in MAP_BUCKETS}
    placed_shops: dict[str, list] = {}
    place_coords: dict[str, list[float]] = {}
    tear_regions: dict[str, tuple[str, list[float]]] = {}
    seen_bubbul_caves: set[str] = set()

    def lookup_item_label(actor_id: str) -> str:
        tokens = actor_id.split('_')
        while tokens:
            hit = pouch_names.get('_'.join(tokens) + '_Name')
            if hit:
                return hit
            tokens.pop()
        return ''

    log('  Reading game locations and placement data ...')
    for field in ('MainField', 'MinusField'):
        loc_byml = byml(rf.read(f'Banc/{field}/LocationArea/{field}.locationarea.byml.zs')) or {}
        for category, rows in loc_byml.items():
            for row in rows or []:
                loc_id = _stem(row['LocationName'])
                coords = row.get('Trans') or []
                if not coords:
                    continue
                first_pos = coords[0]
                place_coords[loc_id] = first_pos
                label = loc_names.get(loc_id, loc_id)

                if category == 'Shrine':
                    buckets['shrines'].append({
                        'internal_name': loc_id, 'display_name': label,
                        'completion_hash': mmh3(f'DungeonState.{loc_id}'), 'position': _xyz_dict(first_pos),
                    })
                elif category == 'CheckPoint':
                    buckets['lightroots'].append({
                        'internal_name': loc_id, 'display_name': label,
                        'completion_hash': mmh3(f'ArrivalPointState.{loc_id}'), 'position': _xyz_dict(first_pos),
                    })
                elif category in ('CaveEntranceNormal', 'CaveEntranceSpecial', 'CaveEntranceWell'):
                    bucket = 'wells' if category == 'CaveEntranceWell' else (
                        'chasms' if category == 'CaveEntranceSpecial' or loc_id.startswith('DeepHole') else 'caves'
                    )
                    visit_hash = mmh3(f'IsVisitLocation.{loc_id}')
                    for pt in coords:
                        buckets[bucket].append({
                            'internal_name': loc_id, 'display_name': label,
                            'completion_hash': visit_hash, 'position': _xyz_dict(pt),
                        })
                    cave_markers = row.get('CaveMarkerInfo') or []
                    if cave_markers and loc_id not in seen_bubbul_caves:
                        seen_bubbul_caves.add(loc_id)
                        buckets['bubbuls'].append({
                            'internal_name': loc_id, 'display_name': label,
                            'completion_hash': mmh3(f'IsGetCaveMasterMedal.{loc_id}'),
                            'position': _xyz_dict(cave_markers[0]['Trans']),
                        })
                elif category == 'Tower':
                    buckets['skyview_towers'].append({
                        'internal_name': loc_id, 'display_name': label,
                        'completion_hash': mmh3(f'IsOpenCannon.{loc_id}'), 'position': _xyz_dict(first_pos),
                    })
                elif category == 'DragonTears':
                    fallback_tear = f"Dragon's Tear {int(loc_id[-2:])}" if loc_id[-2:].isdigit() else label
                    tear_regions[loc_id] = (loc_names.get(loc_id) or fallback_tear, first_pos)
                elif RE_DISCOVERABLE_CAT.match(category):
                    buckets['locations'].append({
                        'display_name': label, 'completion_hash': mmh3(f'IsVisitLocation.{loc_id}'),
                        'position': _xyz_dict(first_pos), 'kind': category,
                    })

        dispensers = byml(rf.read(f'Banc/{field}/RecycleBox/{field}.recyclebox.byml.zs')) or {}
        for disp_id, entry in dispensers.items():
            buckets['locations'].append({
                'display_name': 'Device Dispenser',
                'completion_hash': mmh3(f'RecycleBoxData.{disp_id}.IsVisit'),
                'position': _xyz_dict(entry['Trans']),
                'kind': 'Dispenser',
            })

    korok_table = byml(rf.read('Banc/MainField/HiddenKorok/MainField.hiddenkorok.byml.zs')) or {}
    bool_hashes = {entry['Hash'] for entry in (gd.get('Bool') or [])}
    old_map_targets = {
        row['__RowId']: _stem(row['TreasureMapContent'])
        for row in pouch_rows if row.get('TreasureMapContent')
    }

    korok_meta: dict[int, int | None] = {}
    seen_hashes: set[int] = set()
    flowers: list[tuple[list[float], int | None]] = []
    race_starts: list[list[float]] = []
    race_goals: list[list[float]] = []
    acorn_pots: list[list[float]] = []
    carry_actors: dict[int, tuple[str, list[float], list]] = {}
    marker_places: dict[str, list[float]] = {}
    cave_frogs: dict[str, list[float]] = {}
    tear_spots: list[list[float]] = []
    fairy_spots: dict[str, list[float]] = {}

    for banc_path in rf.find('Banc/'):
        if not RE_MAP_UNIT.match(banc_path):
            continue
        unit = byml(rf.read(banc_path)) or {}
        for actor in unit.get('Actors') or []:
            gyaml = actor.get('Gyaml') or ''
            ahash = actor.get('Hash')
            trans = actor.get('Translate')
            if not ahash or not trans or ahash in seen_hashes:
                continue
            dyn = actor.get('Dynamic') or {}

            if gyaml.startswith(SHOP_ACTOR_PREFIXES):
                placed_shops.setdefault(gyaml, []).append(trans)

            if gyaml in ('Npc_HiddenKorokFly', 'Npc_HiddenKorokGround'):
                korok_meta[ahash] = dyn.get('HideType')
            elif gyaml == 'Obj_Plant_Korok_A_01':
                flowers.append((trans, dyn.get('TrackingFlowerType')))
            elif gyaml.startswith('Enemy_CaveMaster'):
                cave_frogs.setdefault(dyn.get('LocationName', ''), trans)
            elif gyaml == 'LocationMarker':
                loc_tag = dyn.get('Location', '')
                if RE_MARKER_PLACE.match(loc_tag):
                    marker_places.setdefault(loc_tag, trans)
            elif gyaml == 'FldObj_KorokStartingBlock_A_01':
                race_starts.append(trans)
            elif gyaml == 'FldObj_KorokGoalBlock_A_02':
                race_goals.append(trans)
            elif gyaml == 'Obj_KorokPotFixedVine_A_01':
                acorn_pots.append(trans)
            elif gyaml in ('KorokCarry_Destination', 'KorokCarryPassenger_Pair'):
                carry_actors[ahash] = (gyaml, trans, [lnk.get('Dst') for lnk in actor.get('Links') or []])
            elif gyaml == 'FldObj_DragonTears_01':
                tear_spots.append(trans)
            elif re.fullmatch(r'Npc_DressFairy_\d\d', gyaml):
                fairy_spots.setdefault(gyaml, trans)

            if gyaml.startswith('Enemy_Lynel'):
                seen_hashes.add(ahash)
                buckets['lynels'].append({
                    'display_name': compendium_names.get(gyaml.replace('_Boss', '') + '_Name') or 'Lynel',
                    'position': _xyz_dict(trans), 'actor': gyaml,
                })
            elif gyaml.startswith('Enemy_'):
                species = gyaml.split('_', 2)[1]
                boss_bucket = OVERWORLD_BOSS_KEYS.get(species)
                if boss_bucket:
                    defeat_flag = mmh3(f'IsDefeatBossEnemy.{ahash}')
                    if defeat_flag in bool_hashes:
                        seen_hashes.add(ahash)
                        buckets[boss_bucket].append({
                            'completion_hash': defeat_flag, 'position': _xyz_dict(trans), 'actor': gyaml,
                        })
            elif gyaml == 'Npc_CraftSignboard001':
                seen_hashes.add(ahash)
                buckets['addison_signposts'].append({'guid_hash': str(ahash), 'position': _xyz_dict(trans)})
            elif gyaml.startswith('TBox_'):
                seen_hashes.add(ahash)
                drop = dyn.get('Drop__DropActor', '')
                if drop == 'Obj_SageWill':
                    buckets['sages_wills'].append({'guid_hash': str(ahash), 'position': _xyz_dict(trans)})
                elif drop in old_map_targets:
                    buckets['old_maps'].append({
                        'completion_hash': mmh3(f'IsFindTreasureMap.{old_map_targets[drop]}'),
                        'position': _xyz_dict(trans), 'display_name': f'Old map ({drop[-2:]})',
                    })
                elif drop.startswith('Obj_AutoBuilderDraftAssassin_'):
                    buckets['yiga_schematics'].append({
                        'completion_hash': mmh3(f'ReadyMadeAutoBuilderDraft.{drop}.IsOwned'),
                        'display_name': draft_names.get(f'{drop}_Name', drop), 'position': _xyz_dict(trans),
                    })
                else:
                    is_armor = drop.startswith('Armor_')
                    key = 'armor_chests' if is_armor else 'treasure_chests'
                    entry = {
                        'guid_hash': str(ahash), 'position': _xyz_dict(trans),
                        'display_name': lookup_item_label(drop) or ('Armor' if is_armor else 'Treasure chest'),
                    }
                    if is_armor:
                        entry['drop'] = drop
                    buckets[key].append(entry)

    trails = _group_flower_trails(flowers)
    carry_pairs = _pair_carry_koroks(carry_actors)

    for raw_id, pt in (korok_table.get('HiddenKorok') or {}).items():
        kid = int(raw_id)
        hide = korok_meta.get(kid)
        item = {
            'completion_hash': mmh3(f'IsAppearKorok.{raw_id}'),
            'position': _xyz_dict(pt),
            'type': KOROK_PUZZLE_NAMES.get(hide, 'Korok seed'),
            'internalHash': hex(kid),
        }
        if hide == 10 and _closest_point(acorn_pots, pt, 30.0) is not None:
            item['type'] = 'Acorn in a hole'
        elif hide == 3 and trails:
            best_trail = min(trails, key=lambda tr: _dist3(tr[-1], pt))
            item['path'] = {'flowers': [{'position': _xyz_dict(f)} for f in best_trail]}
        elif hide == 4 and race_starts:
            item['path'] = {'start': _xyz_dict(_closest_point(race_starts, pt)), 'end': _xyz_dict(pt)}
        elif hide == 11 and race_starts and race_goals:
            item['path'] = {
                'start': _xyz_dict(_closest_point(race_starts, pt)),
                'end': _xyz_dict(_closest_point(race_goals, pt)),
            }
        buckets['hidden_koroks'].append(item)

    for raw_id, pt in (korok_table.get('CarryKorok') or {}).items():
        item = {
            'completion_hash': mmh3(f'KorokCarryProgress.{raw_id}'),
            'position': _xyz_dict(pt),
            'type': 'Korok friends',
            'internalHash': hex(int(raw_id)),
        }
        if carry_pairs:
            nearest_pair = min(carry_pairs, key=lambda pair: _dist3(pair[1], pt))
            if _dist3(nearest_pair[1], pt) < 5.0:
                item['path'] = {'start': _xyz_dict(nearest_pair[0]), 'end': _xyz_dict(pt)}
        buckets['carry_koroks'].append(item)

    for loc_id, pt in sorted(cave_frogs.items()):
        medal_flag = mmh3(f'IsGetCaveMasterMedal.{loc_id}')
        if loc_id and loc_id not in seen_bubbul_caves and medal_flag in bool_hashes:
            seen_bubbul_caves.add(loc_id)
            buckets['bubbuls'].append({
                'internal_name': loc_id, 'display_name': loc_names.get(loc_id, loc_id),
                'completion_hash': medal_flag, 'position': _xyz_dict(pt),
            })

    seen_loc_hashes = {entry['completion_hash'] for entry in buckets['locations']}
    for loc_id, pt in sorted(marker_places.items()):
        visit_flag = mmh3(f'IsVisitLocation.{loc_id}')
        if visit_flag in bool_hashes and visit_flag not in seen_loc_hashes:
            seen_loc_hashes.add(visit_flag)
            buckets['locations'].append({
                'display_name': loc_names.get(loc_id, loc_id),
                'completion_hash': visit_flag, 'position': _xyz_dict(pt), 'kind': 'Marker',
            })

    for tear_id, (title, approx_pt) in sorted(tear_regions.items()):
        flag = mmh3(f'Complete_{tear_id}')
        if flag in bool_hashes:
            exact = _closest_point(tear_spots, approx_pt, 600.0) or approx_pt
            buckets['dragon_tears'].append({
                'internal_name': tear_id, 'display_name': title,
                'completion_hash': flag, 'position': _xyz_dict(exact),
            })

    for fairy_actor, pt in sorted(fairy_spots.items()):
        flag = mmh3(f'IsAppear_{fairy_actor[4:]}')
        if flag in bool_hashes:
            buckets['great_fairies'].append({
                'display_name': npc_names.get(f'{fairy_actor}_Name', 'Great Fairy'),
                'completion_hash': flag, 'position': _xyz_dict(pt),
            })

    for draft_id, site_key in SCHEMA_LOCATIONS.items():
        if site_key in place_coords:
            buckets['schema_stones'].append({
                'completion_hash': mmh3(f'ReadyMadeAutoBuilderDraft.{draft_id}.IsOwned'),
                'display_name': draft_names.get(f'{draft_id}_Name', draft_id),
                'position': _xyz_dict(place_coords[site_key]),
            })

    return buckets, placed_shops


def extract_quests(rf: Romfs, mals: dict, gd: dict, log):
    """Extract adventure-log quests, steps, destinations, and BoolExp prerequisites from TotK RomFS."""
    log('  Reading quests and prerequisites ...')
    challenge_rows = byml(rf.read(rf.find('RSDB/Challenge.Product.', '.rstbl.byml.zs')[-1]))
    npc_names = _read_msbt(mals, 'ActorMsg/Npc')
    loc_names = {**_read_msbt(mals, 'LocationMsg/Location'), **_read_msbt(mals, 'LocationMsg/Dungeon')}

    bool_defaults = {row['Hash']: int(bool(row.get('DefaultValue', 0))) for row in gd.get('Bool', [])}
    enum_tables = {row['Hash']: {'order': list(row['Values']), 'default': row.get('DefaultValue')} for row in gd.get('Enum', [])}
    bool_exps = {row['Hash']: [list(op) for op in row['Values']] for row in gd.get('BoolExp', [])}
    step_hash_to_qid = {mmh3(f'Step_{_stem(row["__RowId"])}'): _stem(row['__RowId']) for row in challenge_rows}

    logic_bundle = {'exprs': {}, 'bools': {}, 'enums': {}}

    def resolve_dependency(flag_name: str) -> dict:
        h = mmh3(flag_name)
        if h in bool_exps:
            needed_quests: set[str] = set()
            worklist = [h]
            visited_exprs: set[int] = set()
            while worklist:
                cur = worklist.pop()
                if cur in visited_exprs:
                    continue
                visited_exprs.add(cur)
                prog = bool_exps.get(cur)
                if prog is None:
                    continue
                logic_bundle['exprs'].setdefault(str(cur), prog)
                for instr in prog:
                    opcode = instr[0]
                    operand = instr[1] if len(instr) > 1 else None
                    if opcode == 0 and operand in bool_defaults:
                        logic_bundle['bools'][str(operand)] = bool_defaults[operand]
                    elif opcode in (1, 12) and operand in enum_tables:
                        logic_bundle['enums'][str(operand)] = enum_tables[operand]
                        if operand in step_hash_to_qid:
                            needed_quests.add(step_hash_to_qid[operand])
                    elif opcode == 10 and operand is not None:
                        worklist.append(operand)
            return {'kind': 'exp', 'hash': h, 'name': flag_name, 'quests': sorted(needed_quests)}
        if h in bool_defaults:
            logic_bundle['bools'][str(h)] = bool_defaults[h]
            return {'kind': 'bool', 'hash': h, 'name': flag_name, 'quests': []}
        return {'kind': 'unknown', 'hash': h, 'name': flag_name, 'quests': []}

    def collect_xyz(obj) -> list[list[float]]:
        points: list[list[float]] = []

        def visit(node):
            if isinstance(node, dict):
                if 'X' in node and 'Y' in node and 'Z' in node:
                    pt = [round(node['X'], 1), round(node['Y'], 1), round(node['Z'], 1)]
                    if pt not in points:
                        points.append(pt)
                    return
                for v in node.values():
                    visit(v)
            elif isinstance(node, list):
                for v in node:
                    visit(v)

        visit(obj)
        return points

    def clean_desc(raw: str) -> str:
        return re.sub(r'\n{3,}', '\n\n', raw.replace('\r', '')).strip()

    quest_list = []
    for row in challenge_rows:
        qid = _stem(row['__RowId'])
        msg_map = _read_msbt(mals, f'ChallengeMsg/Info_{qid}')
        if row.get('IsListAdventureLog') is False or 'Name' not in msg_map:
            continue
        giver_actor = _stem(row.get('RequestActor'))
        region_id = _stem(row.get('RequestLocation'))

        step_entries = []
        exact_starts: list[list[float]] = []
        for step in row['Steps']:
            sname = step['Name']
            dest_raw = step.get('DestinationPoint')
            step_entries.append({
                'name': sname, 'hash': mmh3(sname),
                'text': clean_desc(msg_map.get(sname, '')),
                'points': collect_xyz(dest_raw),
            })
            for dpt in dest_raw or []:
                if isinstance(dpt, dict) and dpt.get('Actor') == row.get('RequestActor'):
                    for pt in collect_xyz(dpt):
                        if pt not in exact_starts:
                            exact_starts.append(pt)

        if 'Complete' in msg_map and not any(st['name'] == 'Complete' for st in step_entries):
            step_entries.append({
                'name': 'Complete', 'hash': mmh3('Complete'),
                'text': clean_desc(msg_map['Complete']), 'points': [],
            })

        has_exact = bool(exact_starts)
        start_pts = exact_starts if has_exact else next((st['points'] for st in step_entries if st['points']), [])
        dep_name = row.get('DependFlagName')

        quest_list.append({
            'id': qid,
            'name': msg_map['Name'],
            'category': CHALLENGE_CATEGORIES.get(row.get('Category'), 'side_quest'),
            'sort': row.get('SortIndex', 99999),
            'giver': npc_names.get(f'{giver_actor}_Name', ''),
            'region': loc_names.get(region_id, region_id),
            'flag': mmh3(f'Step_{qid}'),
            'giver_actor': giver_actor,
            'start': {'points': start_pts[:4], 'exact': has_exact},
            'requires': resolve_dependency(dep_name) if dep_name else None,
            'steps': step_entries,
        })

    quest_list.sort(key=lambda q: (q['category'], q['sort'], q['name']))
    giver_groups: dict[str, list[dict]] = {}
    for q in quest_list:
        low_actor = q['giver_actor'].lower()
        if low_actor.startswith(('npc_', 'subchallnpc')):
            giver_groups.setdefault(q['giver_actor'], []).append(q)
    for chain in giver_groups.values():
        chain.sort(key=lambda q: q['sort'])
        for earlier, later in zip(chain, chain[1:]):
            if later['sort'] - earlier['sort'] == 1:
                later['after'] = earlier['id']

    return {'quests': quest_list, 'logic': logic_bundle}


def extract_outfits(rf: Romfs, mals: dict, pouch_rows: list, map_data: dict, placed: dict, lang: str, log):
    """Extract vanilla armor sets, upgrade tiers, material costs, chests, and shops from TotK RomFS."""
    log('  Reading armor sets, upgrades and shops ...')
    item_names = _read_msbt(mals, 'ActorMsg/PouchContent')
    npc_names = _read_msbt(mals, 'ActorMsg/Npc')
    loc_names = {**_read_msbt(mals, 'LocationMsg/Location'), **_read_msbt(mals, 'LocationMsg/Dungeon')}

    def format_effect(eff_id: str | None) -> str:
        if not eff_id or eff_id == 'None':
            return ''
        return ARMOR_EFFECT_LABELS.get(eff_id, re.sub(r'(?<=[a-z])(?=[A-Z])', ' ', eff_id))

    def read_armor_pack(actor_id: str) -> tuple[dict, dict]:
        pack_path = f'Pack/Actor/{actor_id}.pack.zs'
        if pack_path not in rf.files:
            return {}, {}
        members = sarc(rf.read(pack_path))
        armor_cfg = next((byml(blob) for n, blob in members.items() if n.startswith('Component/ArmorParam/')), {}) or {}
        gp_table = next((byml(blob) for n, blob in members.items() if n.startswith('GameParameter/GameParameterTable/')), {}) or {}
        enh_ref = ((gp_table.get('Components') or {}).get('EnhancementMaterial') or '').lstrip('?')
        enh_cfg = (byml(members[enh_ref]) if enh_ref in members else {}) or {}
        return armor_cfg, enh_cfg

    def scan_armor_shops() -> dict[str, list]:
        found: dict[str, list] = {}
        for pack_path in rf.find('Pack/Actor/', '.pack.zs'):
            actor_id = _stem(pack_path)
            if not actor_id.startswith(SHOP_ACTOR_PREFIXES):
                continue
            try:
                members = sarc(rf.read(pack_path))
            except Exception:
                continue
            shop_blob = next((blob for n, blob in members.items() if n.startswith('Component/ShopParam/')), None)
            if shop_blob is None:
                continue
            goods = []
            for entry in (byml(shop_blob) or {}).get('GoodsList') or []:
                item_actor = _stem(entry.get('Actor', ''))
                if not item_actor.startswith('Armor_'):
                    continue
                req = entry.get('ReleaseRequirements') or {}
                unlock_later = bool(req.get('IsCheckReleaseGameData') and req.get('ReleaseGameData'))
                rebuy_only = bool(req.get('IsCheckGetFlag')) and not unlock_later
                goods.append((item_actor, rebuy_only, unlock_later, entry.get('PriceOffset') or 0, entry.get('Currency') or 'Rupee'))
            if goods:
                found[actor_id] = goods
        return found

    armor_rows = {row['__RowId']: row for row in pouch_rows if row.get('PouchCategory') == 'Armor'}

    def item_label(actor_id: str) -> str:
        return (item_names.get(f'{actor_id}_Name') or '').strip()

    def normalize_mat_id(actor_id: str) -> str:
        if item_label(actor_id):
            return actor_id
        alt = re.sub(r'^(?:Item|Animal)_([A-Za-z]+)_', r'Item_\1Get_', actor_id)
        return alt if item_label(alt) else actor_id

    towns: list[tuple[str, list[float]]] = []
    for field in ('MainField', 'MinusField'):
        loc_byml = byml(rf.read(f'Banc/{field}/LocationArea/{field}.locationarea.byml.zs')) or {}
        for cat in SETTLEMENT_CATS:
            for row in loc_byml.get(cat) or []:
                loc_id = _stem(row['LocationName'])
                if row.get('Trans') and loc_names.get(loc_id):
                    towns.append((loc_names[loc_id], _xyz_list(row['Trans'][0])))
    named_places = [
        (entry['display_name'], _xyz_list(entry['position']))
        for bucket in ('locations', 'caves', 'wells', 'chasms', 'shrines')
        for entry in map_data.get(bucket, [])
        if entry.get('display_name')
    ]

    def nearest_place(pt: list[float], prefer_town: bool = False) -> str:
        def sq_dist(item):
            p = item[1]
            return (p[0] - pt[0]) ** 2 + (p[1] - pt[1]) ** 2 + (p[2] - pt[2]) ** 2

        pool = [t for t in towns if sq_dist(t) < 300.0 ** 2] if prefer_town else []
        best = min(pool or named_places, key=sq_dist, default=None)
        return best[0] if best else ''

    next_rank = {aid: _stem(row.get('ArmorNextRankActor', '')) for aid, row in armor_rows.items()}
    upgraded_ids = {nxt for nxt in next_rank.values() if nxt}

    def armor_sort_key(aid: str):
        m = re.match(r'Armor_(\d+)', aid)
        return (int(m.group(1)) if m else 10**9, aid)

    pieces: list[dict] = []
    piece_by_actor: dict[str, dict] = {}
    seen_display: set[str] = set()

    for base_id in sorted(armor_rows, key=armor_sort_key):
        display = item_label(base_id)
        slot = ARMOR_SLOTS.get(base_id.rsplit('_', 1)[-1])
        if base_id in upgraded_ids or not display or not slot or display in seen_display:
            continue
        seen_display.add(display)

        ranks = [base_id]
        while next_rank.get(ranks[-1]) in armor_rows and len(ranks) < 6:
            ranks.append(next_rank[ranks[-1]])

        pack_info = [read_armor_pack(aid) for aid in ranks]
        levels = []
        for idx, aid in enumerate(ranks):
            mats = []
            rupees = None
            if idx > 0:
                enh = pack_info[idx - 1][1]
                for mat in enh.get('Items') or []:
                    mat_id = normalize_mat_id(_stem(mat.get('Actor', '')))
                    mats.append([mat_id, item_label(mat_id) or mat_id, mat.get('Number', 1)])
                rupees = enh.get('Price') or None
            levels.append({'actor': aid, 'flag': mmh3(f'IsGet.{aid}'), 'mats': mats, 'rupees': rupees})

        series = pack_info[0][0].get('SeriesName') or ''
        num_str = re.match(r'Armor_(\d+)', base_id).group(1)
        set_label = ARMOR_SERIES_NAMES.get(series) or ARMOR_ID_GROUPS.get(num_str) or display
        base_price = armor_rows[base_id].get('BuyingPrice') or 0
        record = {
            'id': base_id, 'name': display, 'slot': slot, 'set': set_label, 'series': series,
            'sort': len(pieces),
            'effect': format_effect(armor_rows[base_id].get('ArmorEffectType')),
            'price': base_price if base_price > 0 else None,
            'levels': levels, 'sources': [],
        }
        pieces.append(record)
        for aid in ranks:
            piece_by_actor[aid] = record

    def attach_source(actor_id: str, src: dict) -> None:
        rec = piece_by_actor.get(actor_id)
        if rec is None:
            return
        dedup_key = (src['type'], src.get('who'), src.get('place'), tuple((src.get('points') or [[]])[0]))
        for existing in rec['sources']:
            ek = (existing['type'], existing.get('who'), existing.get('place'), tuple((existing.get('points') or [[]])[0]))
            if ek == dedup_key:
                return
        rec['sources'].append(src)

    shops = scan_armor_shops()
    statue_goods: dict[str, tuple] = {}
    statue_pts: list[list[float]] = []
    for actor_id in [a for a in shops if not a.startswith('Npc_')]:
        for g in shops.pop(actor_id):
            statue_goods.setdefault(g[0], g)
        statue_pts.extend(_xyz_list(t) for t in placed.get(actor_id, [])[:1])

    vendor_rows = []
    for actor_id, goods in shops.items():
        vendor_name = (
            item_label(actor_id)
            or npc_names.get(f'{actor_id}_Name')
            or npc_names.get(re.sub(r'_[A-Za-z]+\d*$', '', actor_id) + '_Name')
            or ''
        )
        vendor_rows.append((vendor_name, None, [_xyz_list(t) for t in placed.get(actor_id, [])[:4]], goods))
    vendor_rows.append(('Bargainer Statue', '', statue_pts, list(statue_goods.values())))

    for who, where, pts, goods in vendor_rows:
        if not who:
            continue
        if where is None:
            where = ' · '.join(dict.fromkeys(w for w in (nearest_place(pt, prefer_town=True) for pt in pts) if w))
        for item_id, rebuy_only, unlock_later, price_off, currency in goods:
            price = (armor_rows.get(item_id, {}).get('BuyingPrice') or 0) + price_off
            attach_source(item_id, {
                'type': 'shop', 'who': who, 'place': where, 'points': pts,
                'price': price if price > 0 else None,
                'currency': 'poe' if currency == 'MinusRupee' else 'rupee',
                'rebuy': rebuy_only, 'later': unlock_later,
            })

    for chest in map_data.get('armor_chests', []):
        drop = chest.get('drop')
        if drop:
            pt = _xyz_list(chest['position'])
            attach_source(drop, {'type': 'chest', 'place': nearest_place(pt), 'points': [pt]})

    for rec in pieces:
        rec['sources'].sort(key=lambda s: (0 if s['type'] == 'chest' else 1) + (2 if s.get('rebuy') else 0))

    grouped: dict[str, list[dict]] = {}
    for rec in pieces:
        grouped.setdefault(rec['set'], []).append(rec)
    return {
        'lang': lang,
        'built': int(time.time()),
        'sets': [{'name': name, 'pieces': items} for name, items in sorted(grouped.items(), key=lambda kv: kv[1][0]['sort'])],
    }


# ---------------------------------------------------------------------------
# Unified dataset builder (ZGW + Zelda Dungeon + RomFS)
# ---------------------------------------------------------------------------

def norm_name(s: str) -> str:
    return (s or '').replace('\u2019', "'").replace('\u2018', "'").strip().lower()


def layer_from_y(y: float) -> str:
    if y >= 700:
        return 'sky'
    if y < -120:
        return 'depths'
    return 'surface'


def extract_zgw_armor_diff(rf: Romfs, vanilla_mals: dict, zgw_romfs: Path | None, lang: str, log) -> dict:
    """Compare vanilla ActorMsg/PouchContent.msbt against ZGW's mod Mals (when installed)."""
    if not zgw_romfs or not zgw_romfs.is_dir():
        log('  ZGW mod folder not found; armor pieces keep their vanilla names.')
        return {}
    mals_dir = zgw_romfs / 'Mals'
    if not mals_dir.is_dir():
        log('  No Mals folder in ZGW mod; armor pieces keep their vanilla names.')
        return {}
    cands = sorted(mals_dir.glob(f'{lang}.Product.*.sarc.zs'))
    if not cands:
        cands = sorted(mals_dir.glob('USen.Product.*.sarc.zs'))
    if not cands:
        log('  No ZGW message archive found; armor pieces keep their vanilla names.')
        return {}
    zgw_mals_path = cands[-1]
    try:
        zgw_mals = sarc(rf.decompress_bytes(zgw_mals_path.read_bytes(), zgw_mals_path.name))
    except Exception as exc:
        log(f'  Could not read {zgw_mals_path.name} ({exc}); armor pieces keep their vanilla names.')
        return {}
    v_items = msbt(vanilla_mals['ActorMsg/PouchContent.msbt']) if 'ActorMsg/PouchContent.msbt' in vanilla_mals else {}
    z_items = msbt(zgw_mals['ActorMsg/PouchContent.msbt']) if 'ActorMsg/PouchContent.msbt' in zgw_mals else {}
    by_actor = {}
    renamed_count = 0
    for k, v_val in v_items.items():
        if not k.startswith('Armor_') or not k.endswith('_Name'):
            continue
        actor = k[:-5]
        z_val = z_items.get(k, v_val)
        is_ren = norm_name(v_val) != norm_name(z_val)
        if is_ren:
            renamed_count += 1
        by_actor[actor] = {'vanilla': v_val, 'zgw': z_val, 'renamed': is_ren}
    log(f'  Read ZGW armor names from {zgw_mals_path.name} ({renamed_count} renamed entries).')
    return by_actor


def build_armor_catalog(asar: AsarReader, outfits_raw: dict, mals_by_actor: dict):
    """Map vanilla armor pieces from actor IDs + optional ZGW MSBT diff + ZGW wiki pages."""
    cat_html = asar.read_text('/dist/wiki/armor/catalog/index.html')
    slug_to_title = {}
    for m in re.finditer(r'href="/wiki/armor/([^/"]+)/"[^>]*>(.*?)</a>', cat_html):
        slug_to_title[m.group(1)] = html.unescape(re.sub(r'<[^>]+>', '', m.group(2))).strip()

    wiki_by_name = {}
    wiki_base_by_name = {}
    wiki_sets = {}

    prefix = '/dist/wiki/armor/'
    slugs = sorted({
        p[len(prefix):].split('/', 1)[0]
        for p in asar.files
        if p.startswith(prefix) and p.endswith('/index.html') and p.count('/') == 5
    })
    for slug in slugs:
        if slug == 'catalog':
            continue
        p = f'{prefix}{slug}/index.html'
        txt = asar.read_text(p)
        set_title = slug_to_title.get(slug, slug)
        m_img = re.search(r'(/assets/wiki/armor/[^"\']+)', txt)
        thumb = m_img.group(1) if m_img else None
        ws = {'slug': slug, 'set': set_title, 'thumb': thumb, 'url': f'/wiki/armor/{slug}/'}
        wiki_sets[slug] = ws

        m_art = re.search(r'<article[^>]*>(.*?)</article>', txt, re.S)
        art = re.sub(r'<script[^>]*>.*?</script>', '', m_art.group(1) if m_art else txt, flags=re.S)
        m_pt = re.search(r'id="parts".*?</table>', art, re.S)
        if m_pt:
            for tr in re.findall(r'<tr[^>]*>(.*?)</tr>', m_pt.group(0), re.S)[1:]:
                tds = [
                    html.unescape(re.sub(r'<[^>]+>', '', td)).strip()
                    for td in re.findall(r'<td[^>]*>(.*?)</td>', tr, re.S)
                ]
                if not tds:
                    continue
                item = tds[0]
                loc = tds[2] if len(tds) > 2 else '(Base Game)'
                wiki_by_name[norm_name(item)] = ws
                if loc.lower() != 'map':
                    wiki_base_by_name[norm_name(item)] = ws

    renames = {}
    for s in outfits_raw['sets']:
        for p in s['pieces']:
            aid = p['id']
            v = p['name'].strip()
            m_info = mals_by_actor.get(aid)
            z = m_info['zgw'].strip() if m_info else v
            nv = norm_name(v)
            nz = norm_name(z)
            w = wiki_base_by_name.get(nz) or wiki_base_by_name.get(nv) or wiki_by_name.get(nz) or wiki_by_name.get(nv)
            note = None
            if aid == 'Armor_001_Head' and any(
                k.startswith('Armor_115') and v_m.get('renamed') for k, v_m in mals_by_actor.items()
            ):
                note = 'Hood-Down variant renamed: Hylian Royal Hood'
            renames[nv] = {
                'actor': aid,
                'vanilla': v,
                'zgw': z,
                'renamed': nv != nz,
                'note': note,
                'wikiUrl': w['url'] if w else None,
                'setTitle': w['set'] if w else s['name'],
                'thumb': w['thumb'] if w else None,
            }

    return renames, wiki_by_name, wiki_sets


def parse_compendium_groups(totk_ts_path: Path) -> list:
    """Parse the Hyrule Compendium `groupings: [...]` array from Zelda Dungeon's src/totk.ts in pure Python."""
    ts = totk_ts_path.read_text(encoding='utf-8')
    idx = ts.find('groupings:')
    if idx < 0:
        raise RuntimeError(f'Could not locate groupings in {totk_ts_path}')
    start = ts.index('[', idx)
    depth = 0
    in_str = None
    esc = False
    end = None
    for i in range(start, len(ts)):
        ch = ts[i]
        if in_str:
            if esc:
                esc = False
            elif ch == '\\':
                esc = True
            elif ch == in_str:
                in_str = None
            continue
        if ch in ('"', "'"):
            in_str = ch
        elif ch == '[':
            depth += 1
        elif ch == ']':
            depth -= 1
            if depth == 0:
                end = i + 1
                break
    if end is None:
        raise RuntimeError(f'Unterminated groupings array in {totk_ts_path}')
    raw = ts[start:end]

    # Convert JS/TS object/array literal to strict JSON: normalize quotes, strip comments, quote bare keys, drop trailing commas.
    out = []
    i, n = 0, len(raw)
    while i < n:
        ch = raw[i]
        if ch in ('"', "'"):
            q = ch
            buf = ['"']
            i += 1
            while i < n:
                c = raw[i]
                if c == '\\' and i + 1 < n:
                    nx = raw[i + 1]
                    buf.append("'" if nx == "'" else '\\' + nx)
                    i += 2
                elif c == q:
                    buf.append('"')
                    i += 1
                    break
                elif c == '"' and q == "'":
                    buf.append('\\"')
                    i += 1
                else:
                    buf.append(c)
                    i += 1
            out.append(''.join(buf))
        elif ch == '/' and i + 1 < n and raw[i + 1] == '/':
            i = raw.find('\n', i)
            if i < 0:
                break
        elif ch == '/' and i + 1 < n and raw[i + 1] == '*':
            j = raw.find('*/', i + 2)
            i = j + 2 if j >= 0 else n
        else:
            out.append(ch)
            i += 1
    cleaned = ''.join(out)

    toks = re.findall(r'"(?:\\.|[^"\\])*"|[A-Za-z_$][A-Za-z0-9_$]*|\s+|.', cleaned)
    for k, tok in enumerate(toks):
        if re.match(r'^[A-Za-z_$][A-Za-z0-9_$]*$', tok) and tok not in ('true', 'false', 'null'):
            m = k + 1
            while m < len(toks) and toks[m].isspace():
                m += 1
            if m < len(toks) and toks[m] == ':':
                toks[k] = f'"{tok}"'
    cleaned = ''.join(toks)

    toks = re.findall(r'"(?:\\.|[^"\\])*"|,|\s+|[^\s,"]+', cleaned)
    for k, tok in enumerate(toks):
        if tok == ',':
            m = k + 1
            while m < len(toks) and toks[m].isspace():
                m += 1
            if m < len(toks) and toks[m] and toks[m][0] in (']', '}'):
                toks[k] = ''
    return json.loads(''.join(toks))


TRACK_MAP = {
    'Shrine of Light': (['shrines'], 'shrine', True),
    'Lightroot': (['lightroots'], 'open', True),
    'Skyview Tower': (['skyview_towers'], 'nonzero', True),
    'Korok Seed': (['hidden_koroks', 'carry_koroks'], 'korok', False),
    'Cave': (['caves'], 'nonzero', True),
    'Well': (['wells'], 'nonzero', True),
    'Chasm': (['chasms'], 'nonzero', True),
    "Dragon's Tear": (['dragon_tears'], 'nonzero', False),
    "Sage's Will": (['sages_wills'], 'guid', False),
    'Old Map': (['old_maps'], 'nonzero', False),
    'Armor': (['armor_chests'], 'armor', True),
    'Unique Weapon': (['treasure_chests'], 'guid', False),
    'Treasure Chest': (['treasure_chests'], 'guid', False),
    'Yiga Schematic': (['yiga_schematics'], 'nonzero', True),
    'Hudson Sign': (['addison_signposts'], 'guid', False),
    'Great Fairy': (['great_fairies'], 'nonzero', False),
    'Hinox': (['hinoxes'], 'nonzero', False),
    'Stone Talus': (['taluses'], 'nonzero', False),
    'Frox': (['froxes'], 'nonzero', False),
    'Flux Construct': (['flux_constructs'], 'nonzero', False),
    'Gleeok': (['gleeoks'], 'nonzero', False),
    'Molduga': (['moldugas'], 'nonzero', False),
}

MINIGAMES = [
    ('mg_flight_range', 'surface', -3794.4, 269.1, -2319.5, "Kaneli's Flight Training", 'Flight Range · Aerial Ring Course'),
    ('mg_shield_surf', 'surface', -2952.3, 677.6, -3141.9, "Selmie's Shield Surfing", 'Hebra Mountains · Beginner & Advanced Courses'),
    ('mg_minecart_south', 'surface', 1827.4, 427.3, -2079.3, 'Mine-Cart Land (Southern Mine)', 'Beginner & Quickshot Courses'),
    ('mg_minecart_death', 'surface', 2363.5, 932.8, -2598.0, 'Mine-Cart Land (Death Mountain)', 'Expert Course'),
    ('mg_tarrey_rally', 'surface', 3725.7, 214.2, -1659.5, 'Tarrey Town Rally', 'Zonai Vehicle Race'),
    ('mg_lurelin_rally', 'surface', 2971.5, 106.6, 3674.9, 'Lurelin Water Rally', 'Boat / Watercraft Race'),
    ('mg_bell_ring', 'surface', 3781.0, 212.0, -1618.0, 'Bell-Ringing Minigame', 'Tarrey Town Construction Site · Test of Strength'),
    ('mg_ball_haul', 'surface', -1440.0, 145.0, -1265.0, 'Ball-Haul Minigame', 'Hyrule Ridge · Zonai Vehicle Transport'),
    ('mg_ultraball', 'surface', 4460.0, 120.0, 3440.0, 'Eventide Island Gliding', 'Paraglider Target Landing'),
    ('mg_yiga_blade', 'surface', -3540.0, 326.0, 1345.0, 'Yiga Clan Training', 'Yiga Clan Hideout · Combat Trial'),
    ('mg_sand_seal', 'surface', -3810.0, 42.0, 2990.0, 'Sand-Seal Rally', 'Gerudo Desert'),
    ('mg_dive_courage', 'sky', -2224.0, 1520.0, -900.0, 'Courage Island Dive Ceremony', 'Skydiving Ring Trial'),
    ('mg_dive_bravery', 'sky', 225.0, 1730.0, -2010.0, 'Bravery Island Dive Ceremony', 'Skydiving Ring Trial'),
    ('mg_dive_valor', 'sky', 4450.0, 1510.0, -760.0, 'Valor Island Dive Ceremony', 'Skydiving Ring Trial'),
    ('mg_lanayru_surf', 'surface', 3958.7, 571.0, 1359.9, 'Mount Lanayru Shield Surfing', 'High Spring & Light Rings'),
    ('mg_lucky_clover_treasure', 'surface', 2845.0, 14.0, 3455.0, 'Lurelin Lucky Treasure Shop', 'Daily Chest Minigame'),
]


def build_all(stock_asar: Path, zd_root: Path, romfs_dir: Path, out_dir: Path,
              zgw_romfs: Path | None = None, lang: str = 'USen', log=print):
    out_dir.mkdir(parents=True, exist_ok=True)
    with Romfs(romfs_dir) as rf, AsarReader(stock_asar) as asar:
        mals_cands = rf.find(f'Mals/{lang}.Product.', '.sarc.zs') or rf.find('Mals/USen.Product.', '.sarc.zs')
        if not mals_cands:
            raise RuntimeError(f'No Mals/{lang}.Product.*.sarc.zs found in {romfs_dir}')
        mals = sarc(rf.read(mals_cands[-1]))
        gd = byml(rf.read(rf.find('GameData/GameDataList.Product.', '.byml.zs')[-1]))['Data']
        pouch_rows = byml(rf.read(rf.find('RSDB/PouchActorInfo.', '.byml.zs')[-1]))

        map_data, placed = extract_map_data(rf, mals, gd, pouch_rows, log)
        quests_raw = extract_quests(rf, mals, gd, log)
        outfits_raw = extract_outfits(rf, mals, pouch_rows, map_data, placed, lang, log)
        mals_by_actor = extract_zgw_armor_diff(rf, mals, zgw_romfs, lang, log)

        log('  Matching Zelda Dungeon markers and building datasets ...')
        renames, wiki_by_name, _wiki_sets = build_armor_catalog(asar, outfits_raw, mals_by_actor)
        zgw_chests = json.loads(asar.read_text('/dist/map-app/data/chests.json'))

    # Enrich outfits with ZGW renames and collect shop stock
    shop_stock = []
    for s in outfits_raw['sets']:
        set_titles = set()
        for p in s['pieces']:
            vn = p['name']
            info = renames.get(norm_name(vn))
            zgw_name = info['zgw'] if info else vn
            renamed = bool(info and info['renamed'])
            wiki_url = info['wikiUrl'] if info else None
            p['zgwName'] = zgw_name
            p['vanillaName'] = vn
            p['renamed'] = renamed
            if info and info.get('note'):
                p['note'] = info['note']
            if wiki_url:
                p['wikiUrl'] = wiki_url
            if info and info.get('setTitle'):
                p['zgwSet'] = info['setTitle']
                set_titles.add(info['setTitle'])
            for src in p.get('sources', []):
                if src.get('type') == 'shop':
                    for pt in src.get('points', []):
                        if len(pt) >= 3:
                            shop_stock.append({
                                'pos': {'x': pt[0], 'y': pt[1], 'z': pt[2]},
                                'shop': src.get('who') or src.get('place') or '',
                                'zgw': zgw_name,
                                'vanilla': vn,
                                'renamed': renamed,
                                'price': src.get('price'),
                                'currency': src.get('currency', 'rupee'),
                                'rebuy': bool(src.get('rebuy')),
                                'pieceId': p['id'],
                                'wikiUrl': wiki_url,
                            })
        s['zgwName'] = next(iter(set_titles)) if len(set_titles) == 1 else s['name']

    rom_pools = {
        key: list(map_data.get(key, []))
        for key in (
            'shrines', 'lightroots', 'skyview_towers', 'hidden_koroks', 'carry_koroks',
            'caves', 'bubbuls', 'wells', 'chasms', 'dragon_tears', 'sages_wills',
            'old_maps', 'armor_chests', 'treasure_chests', 'yiga_schematics',
            'addison_signposts', 'great_fairies', 'hinoxes', 'taluses', 'froxes',
            'flux_constructs', 'gleeoks', 'moldugas', 'schema_stones', 'locations',
        )
    }
    bubbul_by_cave = {b.get('internal_name'): b for b in rom_pools['bubbuls'] if b.get('internal_name')}

    def match_romfs(cat_name, x, y, z, zd_name):
        if cat_name not in TRACK_MAP:
            return None
        rkeys, rule, allow_name = TRACK_MAP[cat_name]
        pool = [(rk, o) for rk in rkeys for o in rom_pools[rk]]

        nzd = norm_name(zd_name)
        if allow_name and nzd:
            same = [(rk, o) for rk, o in pool if norm_name(o.get('display_name', '')) == nzd]
            if len(same) == 1:
                return same[0][0], rule, same[0][1]
            if len(same) > 1:
                best = min(
                    same,
                    key=lambda item: math.hypot(
                        item[1]['position']['x'] - x,
                        item[1]['position']['z'] - z,
                        (item[1]['position']['y'] - y) * 0.5,
                    ),
                )
                return best[0], rule, best[1]

        best_item = None
        best_d = 1e18
        for rk, o in pool:
            p = o['position']
            if cat_name == 'Chasm':
                d = math.hypot(p['x'] - x, p['z'] - z)
            else:
                dy_scale = 0.35 if cat_name in (
                    'Korok Seed', 'Cave', 'Well', 'Shrine of Light', 'Armor',
                    'Treasure Chest', 'Unique Weapon', 'Old Map', "Sage's Will",
                ) else 0.25
                d = math.sqrt((p['x'] - x) ** 2 + (p['z'] - z) ** 2 + ((p['y'] - y) * dy_scale) ** 2)
                if o.get('path'):
                    for pk in ('start', 'end'):
                        if pk in o['path']:
                            p2 = o['path'][pk]
                            d2 = math.sqrt((p2['x'] - x) ** 2 + (p2['z'] - z) ** 2 + ((p2['y'] - y) * dy_scale) ** 2)
                            if d2 < d:
                                d = d2
            if d < best_d:
                best_d = d
                best_item = (rk, o)

        tol = 220.0 if cat_name in (
            'Hinox', 'Stone Talus', 'Frox', 'Flux Construct', 'Gleeok', 'Molduga', 'Cave', 'Chasm', 'Great Fairy',
        ) else 110.0
        if best_item and best_d <= tol:
            return best_item[0], rule, best_item[1]
        return None

    markers = []
    labels = {'surface': [], 'sky': [], 'depths': []}
    save_tracks = {}
    used_ids = set()

    def unique_id(base_id: str) -> str:
        cid = base_id
        n = 2
        while cid in used_ids:
            cid = f'{base_id}_{n}'
            n += 1
        used_ids.add(cid)
        return cid

    # 1) ZGW's 159 custom chests
    for ch in zgw_chests['chests']:
        mid = f"zgw:{ch['id']}"
        used_ids.add(mid)
        r = ch['reward']
        w = wiki_by_name.get(norm_name(r['name']))
        markers.append({
            'id': mid,
            'zgwChestId': ch['id'],
            'cat': 'ZGW Custom Chest',
            'layer': ch['layer'],
            'x': round(ch['position']['x'], 2),
            'y': round(ch['position']['y'], 2),
            'z': round(ch['position']['z'], 2),
            'name': r['name'],
            'sub': f"{r['slot']} · {ch['mapUnit']}",
            'desc': r.get('caption', ''),
            'actor': r.get('actor', ''),
            'slot': r.get('slot', ''),
            'mapUnit': ch.get('mapUnit', ''),
            'wikiUrl': w['url'] if w else None,
            'thumb': w['thumb'] if w else None,
            'track': 'zgw',
        })
        save_tracks[mid] = {'t': 'guid', 'g': ch['id']}

    # 2) Zelda Dungeon static markers & place labels
    zd_markers_dir = zd_root / 'public' / 'totk' / 'markers'
    if not zd_markers_dir.is_dir():
        raise RuntimeError(f'Missing Zelda Dungeon markers folder: {zd_markers_dir}')
    for layer in ('surface', 'sky', 'depths'):
        layer_dir = zd_markers_dir / layer
        if not layer_dir.is_dir():
            continue
        for fn in sorted(layer_dir.glob('*.json')):
            data = json.loads(fn.read_text(encoding='utf-8'))
            if not data or 'layers' not in data[0]:
                continue
            for cat in data:
                cname = cat['name']
                for lyr in cat['layers']:
                    icon_url = (lyr.get('icon') or {}).get('url', '')
                    min_zoom = lyr.get('minZoom', 0)
                    max_zoom = lyr.get('maxZoom', 6)
                    for m in lyr.get('markers', []):
                        lat, lng = m['coords']
                        x = round(float(lng), 2)
                        z = round(float(-lat), 2)
                        y = round(float(m.get('elv', 0) or 0), 2)

                        if cname == 'Location':
                            labels[layer].append({
                                'id': m.get('id', ''),
                                'name': m.get('name', ''),
                                'x': x, 'z': z,
                                'minZ': min_zoom,
                                'maxZ': max_zoom,
                            })
                            continue

                        raw_id = m.get('id') or f'{cname}_{layer}_{x}_{z}'
                        mid = unique_id(f'zd:{layer[0]}:{raw_id}')
                        name = (m.get('name') or cname).strip()
                        sub = ''
                        wiki_url = None
                        thumb = None
                        vanilla_name = None
                        path_pts = None

                        if m.get('path'):
                            path_pts = [[round(pt[1], 1), round(-pt[0], 1)] for pt in m['path']]

                        track_kind = None
                        matched = match_romfs(cname, x, y, z, name)
                        if matched:
                            rk, rule, ro = matched
                            if rule == 'shrine':
                                save_tracks[mid] = {'t': 'shrine', 'h': ro['completion_hash']}
                                track_kind = 'shrine'
                                if not name or name == 'Shrine of Light':
                                    name = ro.get('display_name', name)
                            elif rule == 'open':
                                save_tracks[mid] = {'t': 'open', 'h': ro['completion_hash']}
                                track_kind = 'auto'
                            elif rule == 'korok':
                                if rk == 'carry_koroks':
                                    save_tracks[mid] = {'t': 'clear', 'h': ro['completion_hash']}
                                else:
                                    save_tracks[mid] = {'t': 'nz', 'h': ro['completion_hash']}
                                track_kind = 'auto'
                                ktype = ro.get('type', '')
                                if ktype:
                                    sub = ktype
                                if not path_pts and ro.get('path'):
                                    p0 = ro['path'].get('start')
                                    p1 = ro['path'].get('end')
                                    if p0 and p1:
                                        path_pts = [[round(p0['x'], 1), round(p0['z'], 1)], [round(p1['x'], 1), round(p1['z'], 1)]]
                            elif rule == 'guid':
                                ghex = format(int(ro['guid_hash']), '016x')
                                save_tracks[mid] = {'t': 'guid', 'g': ghex}
                                track_kind = 'auto'
                                if cname == 'Treasure Chest' and (not name or name == 'Treasure Chest') and ro.get('display_name'):
                                    name = ro['display_name']
                            elif rule == 'armor':
                                ghex = format(int(ro['guid_hash']), '016x')
                                tr = {'t': 'armor', 'g': ghex}
                                if ro.get('drop'):
                                    tr['h'] = mmh3(f"IsGet.{ro['drop']}")
                                save_tracks[mid] = tr
                                track_kind = 'auto'
                            elif rule == 'nonzero':
                                save_tracks[mid] = {'t': 'nz', 'h': ro['completion_hash']}
                                track_kind = 'auto'
                                if cname == 'Cave':
                                    bub = bubbul_by_cave.get(ro.get('internal_name'))
                                    if bub:
                                        sub = 'Has Bubbulfrog'
                        elif cname == 'Great Fairy' and 'malanya' in name.lower():
                            save_tracks[mid] = {'t': 'nz', 'h': mmh3('IsAppear_HorseGod')}
                            track_kind = 'auto'
                        elif cname == 'Stone Tablet':
                            m_num = re.search(r'(\d+)$', raw_id)
                            if m_num:
                                num = int(m_num.group(1))
                                note_idx = num - 1 if num >= 2 else num
                                if 1 <= note_idx <= 12:
                                    save_tracks[mid] = {'t': 'nz', 'h': mmh3(f'Obj_ResearcherNotes_A_{note_idx:02d}_Generation')}
                                    track_kind = 'auto'
                                    sub = f'Sky Tablet #{note_idx}'

                        rinfo = renames.get(norm_name(name))
                        if rinfo and cname in ('Armor', 'Treasure Chest'):
                            if rinfo['renamed']:
                                vanilla_name = rinfo['vanilla']
                                name = rinfo['zgw']
                                sub = f'Vanilla: {vanilla_name}' + (f' · {sub}' if sub else '')
                            wiki_url = rinfo['wikiUrl']
                            thumb = rinfo['thumb']

                        shop_items = None
                        if cname in ('Armor Shop', 'Bargainer Statue', 'Other Shops'):
                            nearby = []
                            seen_s = set()
                            for si in shop_stock:
                                if cname == 'Bargainer Statue' and si['currency'] != 'poe':
                                    continue
                                if cname != 'Bargainer Statue' and si['currency'] == 'poe':
                                    continue
                                sp = si['pos']
                                if math.hypot(sp['x'] - x, sp['z'] - z) < 28:
                                    key = si['pieceId']
                                    if key not in seen_s:
                                        seen_s.add(key)
                                        nearby.append({
                                            'zgw': si['zgw'],
                                            'vanilla': si['vanilla'],
                                            'renamed': si['renamed'],
                                            'price': si['price'],
                                            'currency': si['currency'],
                                            'rebuy': si['rebuy'],
                                            'pieceId': si['pieceId'],
                                            'wikiUrl': si['wikiUrl'],
                                        })
                            if nearby:
                                nearby.sort(key=lambda it: (it['rebuy'], it['zgw'].lower()))
                                shop_items = nearby
                                prim = sum(1 for it in nearby if not it['rebuy'])
                                sub = f"{prim} armor piece{'s' if prim != 1 else ''}" + (
                                    f' (+{len(nearby) - prim} rebuy)' if len(nearby) > prim else ''
                                )

                        if cname == 'Hudson Sign' and (not name or name == 'Hudson Sign'):
                            name = "Addison's Sign"
                        if cname == 'Device Dispenser' and m.get('link') and m['link'] != name:
                            sub = m['link']
                        if not sub and m.get('link') and norm_name(m['link']) != norm_name(name) and not vanilla_name:
                            sub = m['link']

                        mobj = {
                            'id': mid,
                            'cat': cname,
                            'layer': layer,
                            'x': x, 'y': y, 'z': z,
                            'name': name,
                        }
                        if sub:
                            mobj['sub'] = sub
                        if vanilla_name:
                            mobj['vanilla'] = vanilla_name
                        if wiki_url:
                            mobj['wikiUrl'] = wiki_url
                        if thumb:
                            mobj['thumb'] = thumb
                        if path_pts:
                            mobj['path'] = path_pts
                        if track_kind:
                            mobj['track'] = track_kind
                        if shop_items:
                            mobj['shopItems'] = shop_items
                        if icon_url:
                            mobj['icon'] = icon_url
                        markers.append(mobj)

    # 3) Bubbulfrogs from RomFS
    for idx, b in enumerate(rom_pools['bubbuls']):
        p = b['position']
        mid = unique_id(f"rom:bubbul:{b.get('internal_name', idx)}")
        markers.append({
            'id': mid,
            'cat': 'Bubbulfrog',
            'layer': layer_from_y(p['y']),
            'x': round(p['x'], 2), 'y': round(p['y'], 2), 'z': round(p['z'], 2),
            'name': f"{b.get('display_name', 'Cave')} — Bubbulfrog",
            'sub': 'Bubbul Gem',
            'track': 'auto',
        })
        save_tracks[mid] = {'t': 'nz', 'h': b['completion_hash']}

    # 4) Schema Stones from RomFS
    for idx, s in enumerate(rom_pools['schema_stones']):
        p = s['position']
        mid = unique_id(f'rom:schema:{idx}')
        markers.append({
            'id': mid,
            'cat': 'Schema Stone',
            'layer': layer_from_y(p['y']),
            'x': round(p['x'], 2), 'y': round(p['y'], 2), 'z': round(p['z'], 2),
            'name': s.get('display_name', f'Schema Stone {idx + 1}'),
            'sub': 'Autobuild Schema Stone',
            'track': 'auto',
        })
        save_tracks[mid] = {'t': 'nz', 'h': s['completion_hash']}

    # 5) All 253 Quests from RomFS
    qcat_map = {
        'main': 'Main Quest',
        'side_adventure': 'Side Adventure',
        'shrine': 'Shrine Quest',
        'side_quest': 'Side Quest',
    }
    quests_clean = []
    for q in quests_raw['quests']:
        qcat = qcat_map.get(q['category'], 'Side Quest')
        start = q.get('start') or {}
        pts = start.get('points') or []
        q_steps = [
            {
                'name': st['name'],
                'hash': st['hash'],
                'text': st.get('text', ''),
                'points': st.get('points', []),
            }
            for st in q.get('steps', [])
        ]
        quests_clean.append({
            'id': q['id'],
            'name': q['name'],
            'cat': qcat,
            'giver': q.get('giver', ''),
            'region': q.get('region', ''),
            'flag': q['flag'],
            'requires': q.get('requires'),
            'start': pts[0] if pts else None,
            'startExact': bool(start.get('exact')),
            'steps': q_steps,
        })

        pt = pts[0] if pts else next((st['points'][0] for st in q_steps if st['points']), None)
        if pt:
            qx, qy, qz = round(pt[0], 2), round(pt[1], 2), round(pt[2], 2)
            mid = unique_id(f"q:{q['id']}")
            sub_parts = [p for p in (q.get('giver'), q.get('region')) if p]
            if not start.get('exact'):
                sub_parts.append('approx. location')
            markers.append({
                'id': mid,
                'cat': qcat,
                'layer': layer_from_y(qy),
                'x': qx, 'y': qy, 'z': qz,
                'name': q['name'],
                'sub': ' · '.join(sub_parts),
                'questId': q['id'],
                'track': 'quest',
            })

    # 6) Minigames
    for mg_id, ly, x, y, z, nm, sub in MINIGAMES:
        markers.append({
            'id': unique_id(f'mg:{mg_id}'), 'cat': 'Minigame', 'layer': ly,
            'x': x, 'y': y, 'z': z, 'name': nm, 'sub': sub,
        })

    # 7) Discovered Locations from RomFS
    for idx, loc in enumerate(rom_pools['locations']):
        p = loc['position']
        mid = unique_id(f"rom:loc:{loc.get('internal_name', idx)}")
        markers.append({
            'id': mid,
            'cat': 'Discovered Location',
            'layer': layer_from_y(p['y']),
            'x': round(p['x'], 2), 'y': round(p['y'], 2), 'z': round(p['z'], 2),
            'name': loc.get('display_name', loc.get('internal_name', 'Location')),
            'sub': loc.get('kind', 'Map Location'),
            'track': 'auto',
        })
        save_tracks[mid] = {'t': 'nz', 'h': loc['completion_hash']}

    # 8) Hyrule Compendium Objects from Zelda Dungeon
    comp_groupings = parse_compendium_groups(zd_root / 'src' / 'totk.ts')
    objects_by_layer = {'surface': {}, 'sky': {}, 'depths': {}}
    for layer in ('surface', 'sky', 'depths'):
        for fn in ('creatures.json', 'monsters.json', 'materials.json', 'treasure.json'):
            p = zd_markers_dir / layer / fn
            if not p.exists():
                continue
            arr = json.loads(p.read_text(encoding='utf-8'))
            for grp in arr:
                oname = grp['name']
                pts = grp.get('markerCoords', [])
                if not pts:
                    continue
                comp_pts = [[round(pt[1], 1), round(-pt[0], 1)] for pt in pts]
                objects_by_layer[layer].setdefault(oname, []).extend(comp_pts)

    # 9) Outfits dataset (vanilla sets with ZGW renames + ZGW custom sets)
    zgw_custom_sets = {}
    for ch in zgw_chests['chests']:
        r = ch['reward']
        w = wiki_by_name.get(norm_name(r['name']))
        skey = w['slug'] if w else r['actor'].rsplit('_', 1)[0]
        sname = w['set'] if w else skey
        zgw_custom_sets.setdefault(skey, {
            'id': f'zgw:{skey}',
            'name': sname,
            'isZgw': True,
            'wikiUrl': w['url'] if w else None,
            'thumb': w['thumb'] if w else None,
            'pieces': [],
        })['pieces'].append({
            'id': f"zgw:{ch['id']}",
            'zgwChestId': ch['id'],
            'name': r['name'],
            'slot': r['slot'],
            'actor': r['actor'],
            'caption': r.get('caption', ''),
            'layer': ch['layer'],
            'x': round(ch['position']['x'], 2),
            'y': round(ch['position']['y'], 2),
            'z': round(ch['position']['z'], 2),
            'mapUnit': ch['mapUnit'],
        })

    outfits_out = {
        'vanillaSets': outfits_raw['sets'],
        'materials': outfits_raw.get('materials', {}),
        'zgwSets': sorted(zgw_custom_sets.values(), key=lambda s: s['name'].lower()),
    }

    # 10) Save index for Electron main process
    outfit_save_index = [
        {
            'id': p['id'],
            'levels': [{'a': lv['actor'], 'f': lv['flag']} for lv in p['levels']],
        }
        for s in outfits_raw['sets']
        for p in s['pieces']
    ]
    quest_save_index = [
        {
            'id': q['id'],
            'flag': q['flag'],
            'requires': q['requires'],
            'steps': [{'name': st['name'], 'hash': st['hash']} for st in q['steps']],
        }
        for q in quests_clean
    ]
    save_index = {
        'zgwChestIds': [c['id'] for c in zgw_chests['chests']],
        'tracks': save_tracks,
        'quests': quest_save_index,
        'questLogic': quests_raw.get('logic', {}),
        'outfits': outfit_save_index,
    }

    def dump(filename: str, obj):
        (out_dir / filename).write_text(
            json.dumps(obj, separators=(',', ':'), ensure_ascii=False),
            encoding='utf-8',
        )

    dump('map-markers.json', {'markers': markers})
    dump('labels.json', labels)
    dump('objects.json', {'groupings': comp_groupings, 'layers': objects_by_layer})
    dump('quests.json', {'quests': quests_clean})
    dump('outfits.json', outfits_out)
    dump('save-index.json', save_index)

    n_labels = sum(len(v) for v in labels.values())
    n_objects = sum(sum(len(pts) for pts in d.values()) for d in objects_by_layer.values())
    log(
        f'  Built {len(markers)} markers, {n_labels} place labels, {len(quests_clean)} quests, '
        f'{len(outfit_save_index)} vanilla outfits, {n_objects} compendium points.'
    )


def main(argv=None):
    if argv is None:
        argv = sys.argv[1:]
    if '--check-env' in argv:
        return 0 if (_stdlib_zstd is not None or _pkg_zstd is not None) else 1
    ap = argparse.ArgumentParser(description='Build ZGW Complete Map offline datasets from local files.')
    ap.add_argument('--stock-asar', required=True, help='Stock ZGW 1.0.8 resources/app.asar')
    ap.add_argument('--zd-dir', required=True, help='Extracted Zelda Dungeon maps root (holds public/totk and src/totk.ts)')
    ap.add_argument('--romfs', required=True, help='TotK Recomp romfs folder (holds romfs.bin and index.json)')
    ap.add_argument('--zgw-romfs', help='Optional mods/ZGW/romfs folder for ZGW armor renames')
    ap.add_argument('--out-dir', required=True, help='Directory for the six generated JSON files')
    ap.add_argument('--lang', default='USen', help='Game message language (default: USen)')
    args = ap.parse_args(argv)

    t0 = time.monotonic()
    build_all(
        stock_asar=Path(args.stock_asar),
        zd_root=Path(args.zd_dir),
        romfs_dir=Path(args.romfs),
        out_dir=Path(args.out_dir),
        zgw_romfs=Path(args.zgw_romfs) if args.zgw_romfs else None,
        lang=args.lang,
    )
    print(f'  Done in {time.monotonic() - t0:.1f} s.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
