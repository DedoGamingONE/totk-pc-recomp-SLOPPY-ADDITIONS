"""Write the actor spawner's list (runtime/spawner.c) from the player's extracted RomFS.

  python make_spawn_list.py --romfs <install>/romfs --out <install>/spawn-list.tsv [--lang USen]

Each line is `category<TAB>actor<TAB>name`: the categories the spawner's menu shows, the actor name the game creates,
and the name the game itself shows for it in the chosen language. Only actors the game names in its own item, picture
book and horse messages are listed, and only those with an actor pack in the RomFS: that keeps out the test, debug,
manager and placement-only actors that crash or do nothing when created on their own. Zonai devices are named by their
capsule (SpObj_<device>_Capsule_<variant>) and listed as the device itself (SpObj_<device>_<variant>, else _A_01)
where the RomFS has one. Cooked meals have no actor of their own (the pot makes them), so food is the roasted, frozen
and boiled items.

The list is game text, so it is written into the install only (never into this repository), on every install. Reads
romfs.bin and index.json as tools/extract.py wrote them. Needs Python 3.14 (compression.zstd).
"""
import argparse
import compression.zstd as zstd
import json
import re
import struct
from pathlib import Path

ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
ap.add_argument('--romfs', type=Path, required=True, help='the extracted RomFS folder (romfs.bin and index.json)')
ap.add_argument('--out', type=Path, required=True, help='the list to write')
ap.add_argument('--lang', default='USen', help='the message language (Mals/<lang>.Product.<n>.sarc.zs)')
args = ap.parse_args()

# The menu's categories in menu order, each with the rule that puts an actor in it. The first rule that matches wins.
CATEGORIES = [
    ('enemies', lambda a: a.startswith('Enemy_')),
    ('weapons', lambda a: re.match(r'Weapon_(Sword|Lsword|Spear)_', a)),
    ('bows', lambda a: a.startswith('Weapon_Bow_') or a.startswith('NormalArrow')),   # with the arrows
    ('shields', lambda a: a.startswith('Weapon_Shield_')),
    ('food', lambda a: re.match(r'Item_(Roast|Chilled|Boiled)', a)),
    ('materials', lambda a: a.startswith('Item_') or a.startswith('Animal_Insect_')),
    ('zonai', lambda a: a.startswith('SpObj_')),
    ('animals', lambda a: a.startswith('Animal_') or a.startswith('Horse_')),
    ('armor', lambda a: a.startswith('Armor_')),
    ('objects', lambda a: a.startswith('Obj_')),
]
SOURCES = ('ActorMsg/PouchContent.msbt', 'ActorMsg/PictureBook.msbt', 'ActorMsg/Horse.msbt')


def sarc_members(data):
    """name -> bytes of every member of a SARC archive."""
    assert data[:4] == b'SARC' and data[6:8] == b'\xff\xfe'
    header, _, start = struct.unpack_from('<HxxII', data, 4)
    count = struct.unpack_from('<H', data, header + 6)[0]
    names = header + 12 + count * 16 + 8
    out = {}
    for i in range(count):
        _, attribute, lo, hi = struct.unpack_from('<4I', data, header + 12 + i * 16)
        offset = names + (attribute & 0xffffff) * 4
        out[data[offset:data.index(0, offset)].decode()] = data[start + lo:start + hi]
    return out


def msbt_messages(data):
    """label -> text of an MSBT (little endian, UTF-16), with the control tags taken out."""
    assert data[:8] == b'MsgStdBn' and data[8:10] == b'\xff\xfe'
    sections = struct.unpack_from('<H', data, 0xe)[0]
    at, labels, texts = 0x20, {}, []
    for _ in range(sections):
        magic, size = data[at:at + 4], struct.unpack_from('<I', data, at + 4)[0]
        body = at + 0x10
        if magic == b'LBL1':
            for slot in range(struct.unpack_from('<I', data, body)[0]):
                n, off = struct.unpack_from('<II', data, body + 4 + slot * 8)
                p = body + off
                for _ in range(n):
                    length = data[p]
                    labels[data[p + 1:p + 1 + length].decode()] = struct.unpack_from('<I', data, p + 1 + length)[0]
                    p += 1 + length + 4
        elif magic == b'TXT2':
            count = struct.unpack_from('<I', data, body)[0]
            offsets = list(struct.unpack_from(f'<{count}I', data, body + 4)) + [size]
            for i in range(count):
                raw = data[body + offsets[i]:body + offsets[i + 1]]
                units, out, k = struct.unpack(f'<{len(raw) // 2}H', raw[:len(raw) // 2 * 2]), [], 0
                while k < len(units):
                    u = units[k]
                    if u == 0x0e:     # tag: group, type, parameter size in bytes, parameters
                        k += 4 + units[k + 3] // 2 if k + 3 < len(units) else len(units)
                        continue
                    if u == 0x0f:     # closing tag: group, type
                        k += 3
                        continue
                    if u == 0:
                        break
                    out.append(u)
                    k += 1
                texts.append(struct.pack(f'<{len(out)}H', *out).decode('utf-16-le', 'replace'))
        at = body + (size + 15) // 16 * 16
    return {label: texts[i] for label, i in labels.items() if i < len(texts)}


index = json.loads((args.romfs / 'index.json').read_text())
files = {f['path']: f for f in index['files']}
mals = [p for p in files if re.fullmatch(rf'Mals/{re.escape(args.lang)}\.Product\.\d+\.sarc\.zs', p)]
if not mals:
    raise SystemExit(f'no Mals/{args.lang}.Product.<n>.sarc.zs in the RomFS')
mals = max(mals, key=lambda p: int(re.search(r'\.(\d+)\.sarc', p)[1]))
with (args.romfs / 'romfs.bin').open('rb') as image:
    def read(path):
        f = files[path]
        image.seek(f['offset'])
        return image.read(f['size'])
    dictionaries = {}
    for blob in sarc_members(zstd.decompress(read('Pack/ZsDic.pack.zs'))).values():
        d = zstd.ZstdDict(blob)
        dictionaries[d.dict_id] = d
    raw = read(mals)
    archive = sarc_members(zstd.decompress(raw, zstd_dict=dictionaries.get(zstd.get_frame_info(raw).dictionary_id)))

packs = {m[1] for p in files if (m := re.fullmatch(r'Pack/Actor/(\w+)\.pack\.zs', p))}
names = {}
for source in SOURCES:
    for label, text in msbt_messages(archive[source]).items():
        if label.endswith('_Name') and text.strip():
            names.setdefault(label[:-5], text.strip())
rows = {}
for actor, name in names.items():
    device = re.fullmatch(r'SpObj_(\w+?)_Capsule_(\w+)', actor)
    if device:   # the device itself where the RomFS has it, else the capsule (Liftable Water Pump, Cooking Pot)
        actor = next((a for a in (f'SpObj_{device[1]}_{device[2]}', f'SpObj_{device[1]}_A_01', f'SpObj_{device[1]}')
                      if a in packs), actor)
    if actor not in packs or '\t' in name or '\n' in name:
        continue
    category = next((c for c, rule in CATEGORIES if rule(actor)), None)
    if category:
        rows[actor] = (category, name)
order = {c: i for i, (c, _) in enumerate(CATEGORIES)}
lines = sorted(((c, a, n) for a, (c, n) in rows.items()), key=lambda r: (order[r[0]], r[2].lower(), r[1]))
args.out.parent.mkdir(parents=True, exist_ok=True)
tmp = args.out.with_name(args.out.name + '.part')
tmp.write_text(''.join(f'{c}\t{a}\t{n}\n' for c, a, n in lines), encoding='utf-8', newline='\n')
tmp.replace(args.out)
counts = {c: sum(1 for r in lines if r[0] == c) for c, _ in CATEGORIES}
print(json.dumps(dict(status='pass', out=str(args.out), actors=len(lines), categories=counts)))
