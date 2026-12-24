"""The co-op mod's tools (tools/coop) without game files: the formats go out and back in, and a made-up character fitted for
a made-up Link keeps every bone where it was.

    python tests/coop_mod_check.py            (Python 3.14)
"""
import math
import random
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools' / 'coop'))
import characters as ch  # noqa: E402
import gamefiles as gf  # noqa: E402


def formats():
    doc = {'b': [1, -5, 2.5, True, None, 'text', b'\1\2\3'], 'a': {'z': gf.UInt(4000000000), 'y': gf.Long(-1 << 40), 'x': gf.ULong(1 << 63),
           'w': gf.Double(0.1)}, 'empty': [], 'none': {}, 'é': 'ü'}
    back = gf.byml_read(gf.byml_write(doc))
    assert back == doc and [type(v) for v in back['a'].values()] == [gf.Double, gf.ULong, gf.Long, gf.UInt]
    members = {'Actor/A.bgyml': b'one', 'B': b'', 'Component/C/D.bgyml': bytes(100)}
    pack = gf.sarc_write(members)
    assert gf.sarc_read(pack) == members and struct.unpack_from('<I', pack, 8)[0] == len(pack)
    table = gf.SizeTable(b'RESTBL' + struct.pack('<4I', 1, 160, 1, 0) + struct.pack('<II', gf.SizeTable.key('x'), 64))
    table.raise_to('x', 10), table.raise_to('y', 33)
    assert table.get('x') == 64 and table.get('y') == 64 and gf.SizeTable(table.write()).sizes == table.sizes


def body(name, bones):
    """A model file with these bones: (name, parent, smooth, rigid, angles, place). One rigid shape hangs on the last bone."""
    out, slots = bytearray(0x400), []

    def put(at, form, *values): struct.pack_into('<' + form, out, at, *values)

    def add(data):
        out.extend(bytes(-len(out) % 8))
        out.extend(data)
        return len(out) - len(data)

    def text(value): return add(struct.pack('<H', len(value)) + value.encode() + b'\0')

    def names(values, keys):
        root = text('')
        at = add(struct.pack('<II', 0, len(values)))
        for node, key in zip(ch.index_nodes(values), [root, *keys]):
            out.extend(struct.pack('<IHHQ', *node, key))
            slots.append(len(out) - 8)
        return at
    model, skeleton, shape = 0x100, 0x200, 0x300
    out[0:4], out[model:model + 4], out[skeleton:skeleton + 4], out[shape:shape + 4] = b'FRES', b'FMDL', b'FSKL', b'FSHP'
    name_at = text(name)
    bone_names = [text(b[0]) for b in bones]
    records = add(b'')
    for i, (key, (_, parent, smooth, rigid, angles, place)) in enumerate(zip(bone_names, bones)):
        slots.append(len(out))
        out.extend(ch.Bone.FORM.pack(key, 0, 0, 0, i, parent, smooth, rigid, 0, 0, 0, 1, 1, 1, *angles, 1, *place))
    smooth = [i for i, b in enumerate(bones) if b[2] >= 0]
    rigid = [i for i, b in enumerate(bones) if b[3] >= 0]
    entries = add(struct.pack(f'<{len(smooth + rigid)}H', *smooth, *rigid))
    world = []
    for b in bones:
        world.append(ch.times(world[b[1]] if b[1] >= 0 else ch.STILL, ch.from_angles(b[4], b[5])))
    inverse = add(b''.join(struct.pack('<12f', *(v for row in ch.undo(world[i]) for v in row)) for i in smooth))
    shape_bones = add(struct.pack('<H', len(bones) - 1))
    put(0x28, 'QQ', model, names([name], [name_at])), put(model + 8, 'Q', name_at), put(model + 0x18, 'Q', skeleton)
    put(model + 0x28, 'Q', shape), put(model + 0x6A, 'H', 1)
    put(skeleton + 4, 'I4Q', 1 << 12, names([b[0] for b in bones], bone_names), records, entries, inverse)
    put(skeleton + 0x38, '3H', len(bones), len(smooth), len(rigid))
    put(shape + 0x20, 'Q', shape_bones), put(shape + 0x54, 'H', len(bones) - 1), put(shape + 0x58, 'H', 1), put(shape + 0x5A, 'B', 1)
    slots += [0x28, 0x30, model + 8, model + 0x18, model + 0x28, shape + 0x20, *range(skeleton + 8, skeleton + 0x28, 8)]
    out.extend(bytes(-len(out) % 8))
    table = len(out)
    put(0x18, 'II', table, table + 16 + 48 + 8 * len(slots))
    out.extend(struct.pack('<4sIII', b'_RLT', table, 2, 0) + struct.pack('<QIIII', 0, 0, table, 0, len(slots)) + struct.pack('<QIIII', 0, table, 0, len(slots), 0))
    out.extend(b''.join(struct.pack('<IHBB', at, 1, 1, 0) for at in sorted(slots)))
    return bytes(out)


def fitted():
    rnd = random.Random(5)
    for _ in range(40):
        def turn(): return tuple(rnd.uniform(-3, 3) for _ in range(3))

        def spot(): return tuple(rnd.uniform(-1, 1) for _ in range(3))
        zero = (0.0, 0.0, 0.0)
        hers = [('Root', -1, 0, -1, zero, zero), ('Head', 0, 1, -1, turn(), spot()), ('Face_Root', 1, -1, -1, zero, spot()),
                ('Eyelid', 2, 2, -1, turn(), spot()), ('Lash', 3, 3, -1, turn(), spot()), ('Horn', 1, 4, -1, turn(), spot()),
                ('Eyeball', 2, -1, 5, turn(), spot())]
        his = [('Root', -1, 0, -1, zero, zero), ('Pelvis', 0, -1, -1, turn(), spot()), ('Head', 1, 1, -1, turn(), spot()),
               ('Face_Root', 2, -1, -1, zero, zero), ('Eyelid', 3, 2, -1, turn(), spot()), ('Eyeball', 3, -1, 3, turn(), spot())]
        before, link = body('Npc', hers), body('Link', his)
        after = ch.fit(before, link, lambda line: None)
        a, b = ch.Model(before), ch.Model(after)
        assert ch.text_at(after, ch.u64(after, b.at + 8)) == ch.NEW_NAME and (len(after) - len(before)) % ch.GROWS_BY == 0
        found = {bone.name: bone for bone in b.bones}
        assert set(found) == {h[0] for h in hers} | {'Pelvis', 'Eyeball_Bind'} and b.bones[found['Pelvis'].parent].name == 'Root'
        for name, *_, angles, _ in his:   # a face rests turned as Link's
            if name in ('Eyelid', 'Eyeball'):
                assert all(math.isclose(x, y, abs_tol=1e-6) for x, y in zip(found[name].angles, angles))
        assert found['Face_Root'].place == zero

        def entries(m):   # what the game skins with: a bone's place times what undoes its resting one
            world = m.world()
            for k in range(m.smooth_count + m.rigid_count):
                place = world[struct.unpack_from('<H', m.body, m.entries_at + 2 * k)[0]]
                if k < m.smooth_count:
                    f = struct.unpack_from('<12f', m.body, m.inverse_at + 48 * k)
                    place = ch.times(place, (f[0:4], f[4:8], f[8:12]))
                yield from (v for row in place for v in row)
        assert all(math.isclose(x, y, abs_tol=2e-5) for x, y in zip(entries(a), entries(b)))
        (_, _, bone_list, _), = b.shapes()
        assert b.bones[struct.unpack_from('<H', after, bone_list)[0]].name == 'Eyeball_Bind'
        package = ch.pack(after, b'')
        assert ch.unpack(package) == (after, b'') and ch.unpacked_size(package) >= len(after)


if __name__ == '__main__':
    formats()
    fitted()
    print('co-op mod tools: all passed')
