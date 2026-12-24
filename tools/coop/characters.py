"""Story characters in Link's place: turns a character's own model into one the game's player code can use.

The player's code, animations and physics look Link's bones up by name, and the game asks for the model "Link_RaulSkin".
fit() makes four changes to a character's model for that; every mesh, weight and material stays as it is.

1. The model's name becomes Link_RaulSkin.
2. The bones of Link's that the character lacks are added (without them the game hangs at start), each below the same parent
   and with Link's own place. Nothing is skinned to them.
3. Link's animations set a face bone's rotation, and the position of a bone that Link has at its parent's origin, to Link's
   values. A character's bone that rests differently would be off by the difference all the time: closed eyelids, an eye that
   looks into the head. Such a bone takes Link's value as its resting one, and whatever hangs on it is moved the opposite way,
   so that nothing moves at rest.
4. An eyeball's vertices are stored in its bone's own space, inside the packed mesh that is not opened here. So when an
   eyeball's bone turns (3.), the mesh is hung on a new bone below it, <bone>_Bind, that turns it back.

The file: a .bfres.mc is a 12-byte header, a zstd frame without its magic (the BFRES body) and the packed mesh (FMSH), which in a
mod's model is inside the body instead, not packed. The body
is version 10, little-endian, with absolute 64-bit pointers; the relocation table at its end lists where they are. New data goes
in one block before that table. The game places the mesh behind the body at fixed alignments and the body holds offsets into
it, so the body may only grow by whole multiples of 64 KiB.
"""
import math
import struct

from gamefiles import zstd

# What the setting coop_character may say, and the model of each. Mineru is her spirit form: her construct is no humanoid.
# Not possible: Hestu (none of Link's limbs) and Josha (put together from shared parts while the game runs).
MODELS = {
    'zelda': 'Npc_Zelda_Search_Improve',
    'zelda_dress': 'Npc_Zelda_AncientHyrule',
    'riju': 'Npc_Gerudo_Queen_Young',
    'tulin': 'Npc_Rito_Moto_Young',
    'purah': 'Npc_Scientist_W_Lady',
    'teba': 'Npc_Rito_Teba',
    'yona': 'Npc_Zora_Princess',
    'mineru': 'Npc_Raumi',
}
FACE = 'Face_Root'
NEW_NAME = 'Link_RaulSkin'
GROWS_BY = 0x10000
ZSTD_MAGIC = b'\x28\xb5\x2f\xfd'
TURN_IS_ZERO, PLACE_IS_ZERO = 1 << 26, 1 << 27   # bone flags
SAME_TURN = 1e-3                                 # radians; the characters differ from Link by up to 2e-4 where they mean the same


# ---- the package

def unpack(package):
    """(the BFRES body, the packed mesh or b'' when the body holds the mesh)"""
    if package[:4] != b'MCPK':
        raise ValueError('not a packed model')
    frame = zstd.ZstdDecompressor()
    body = frame.decompress(ZSTD_MAGIC + package[12:])
    mesh = frame.unused_data
    return body, mesh[mesh.index(b'FMSH'):] if b'FMSH' in mesh[:8] else b''


def pack(body, mesh):
    def up(size, align):
        return -(-size // align) * align
    size = len(body)
    if mesh:
        index_size, vertex_size, index_align, vertex_align = struct.unpack_from('<IIBB', mesh, 0x10)
        size = up(up(size, 8) + 0x120, max(index_align, vertex_align))
        size = up(size + index_size, vertex_align) + vertex_size
    P = zstd.CompressionParameter
    packer = zstd.ZstdCompressor(options={P.compression_level: 16, P.content_size_flag: 0, P.checksum_flag: 0})
    frame = packer.compress(body, mode=packer.FLUSH_FRAME)
    out = struct.pack('<4sBBHI', b'MCPK', 1, 1, 0, up(size, 4096) >> 12 << 5 | (0x10 if mesh else 0) | 12) + frame[4:]
    return out + bytes(-len(out) % 4) + mesh


def unpacked_size(package):
    """How big the model is in memory, from the package's header."""
    word = struct.unpack_from('<I', package, 8)[0]
    return word >> 5 << (word & 15)


# ---- places: a 3x4 matrix as three rows of four

STILL = ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0))


def times(a, b):
    return tuple(tuple(sum(r[k] * b[k][c] for k in range(3)) + (r[3] if c == 3 else 0) for c in range(4)) for r in a)


def undo(m):   # of a turn and a move, without scale
    turn = tuple(zip(*(row[:3] for row in m)))
    return tuple((*row, -sum(row[k] * m[k][3] for k in range(3))) for row in turn)


def from_angles(angles, place):   # the file's order: about x, then y, then z
    (cx, cy, cz), (sx, sy, sz) = map(math.cos, angles), map(math.sin, angles)
    return ((cy * cz, sx * sy * cz - cx * sz, cx * sy * cz + sx * sz, place[0]),
            (cy * sz, sx * sy * sz + cx * cz, cx * sy * sz - sx * cz, place[1]),
            (-sy, sx * cy, cx * cy, place[2]))


def to_angles(m):
    if abs(m[2][0]) > 1 - 1e-12:   # straight up or down: x and z turn the same way, z does it all by x
        side = -math.copysign(1, m[2][0])
        return math.atan2(side * m[0][1], side * m[0][2]), side * math.pi / 2, 0.0
    return math.atan2(m[2][1], m[2][2]), -math.asin(m[2][0]), math.atan2(m[1][0], m[0][0])


def angle_between(a, b):
    trace = sum(a[r][c] * b[r][c] for r in range(3) for c in range(3))
    return math.acos(max(-1.0, min(1.0, (trace - 1) / 2)))


# ---- the BFRES body

class Bone:
    SIZE = 0x58
    # name, user data (3 pointers), number, parent, its entries among the smooth and rigid matrices, billboard, user data
    # count, flags, scale, angles (a fourth float unused), place
    FORM = struct.Struct('<Q3QHhhhHHI3f4f3f')

    def __init__(self, body, at):
        f = self.FORM.unpack_from(body, at)
        self.name_at, self.user = f[0], f[1:4]
        self.number, self.parent, self.smooth, self.rigid, self.billboard, self.user_count, self.flags = f[4:11]
        self.scale, self.angles, self.place = f[11:14], f[14:18], f[18:21]
        self.name = text_at(body, self.name_at)

    def local(self):
        return from_angles(self.angles[:3], self.place)

    def rest_at(self, m, angles=None):
        """Takes the place m, with these exact angles when given."""
        def clean(values):
            return tuple(0.0 if abs(v) < 1e-7 else v for v in values)
        self.angles = clean(angles or to_angles(m)) + (1.0,)
        self.place = clean(row[3] for row in m)
        self.flags &= ~(TURN_IS_ZERO | PLACE_IS_ZERO)
        self.flags |= (0 if any(self.angles[:3]) else TURN_IS_ZERO) | (0 if any(self.place) else PLACE_IS_ZERO)

    def write(self):
        return self.FORM.pack(self.name_at, *self.user, self.number, self.parent, self.smooth, self.rigid, self.billboard,
                              self.user_count, self.flags, *self.scale, *self.angles, *self.place)


def text_at(body, at):
    size = struct.unpack_from('<H', body, at)[0]
    return bytes(body[at + 2:at + 2 + size]).decode()


def u64(body, at):
    return struct.unpack_from('<Q', body, at)[0]


def index_nodes(names):
    """[(bit, left, right)] of a name dictionary: node 0 is the root (the empty name), then one for each name.

    A name is a number with its last letter's lowest bit first. Every name's node tests the bit at which the name stopped
    being like any name before it, and leads on, for 0 and for 1, to the node with the next bit among the names that agree so
    far, or to the only one left."""
    words = [0] + [int.from_bytes(name.encode()) for name in names]

    def differ(a, b):   # the lowest bit in which they do
        return ((a ^ b) & -(a ^ b)).bit_length() - 1
    bits = [-1] + [max(differ(words[i], w) for w in words[:i]) for i in range(1, len(words))]

    def next_node(group):
        if len(group) == 1:
            return group[0]
        first = min(differ(words[group[0]], words[i]) for i in group[1:])
        return next(i for i in group if bits[i] == first)
    nodes = [(0xFFFFFFFF, next_node(range(len(words))), 0)]
    for i in range(1, len(words)):
        same = [k for k, w in enumerate(words) if not (w ^ words[i]) & (1 << bits[i]) - 1]
        nodes.append((bits[i], *(next_node([k for k in same if words[k] >> bits[i] & 1 == side]) for side in (0, 1))))
    return nodes


class Model:
    """A BFRES body with one model, its skeleton as Bone objects."""

    def __init__(self, body):
        self.body = b = bytearray(body)
        self.table, size = struct.unpack_from('<II', b, 0x18)
        self.at, self.names_at = u64(b, 0x28), u64(b, 0x30)
        self.skeleton = s = u64(b, self.at + 0x18)
        if b[:4] != b'FRES' or b[self.at:self.at + 4] != b'FMDL' or b[s:s + 4] != b'FSKL' or b[self.table:self.table + 4] != b'_RLT':
            raise ValueError('not a model file of version 10')
        if struct.unpack_from('<I', b, self.names_at + 4)[0] != 1:
            raise ValueError('more than one model in the file')
        if struct.unpack_from('<I', b, s + 4)[0] >> 12 & 7 != 1:
            raise ValueError('its bones do not turn by angles')
        self.index, self.bones_at, self.entries_at, self.inverse_at = struct.unpack_from('<4Q', b, s + 8)
        count, self.smooth_count, self.rigid_count = struct.unpack_from('<3H', b, s + 0x38)
        self.bones = [Bone(b, self.bones_at + Bone.SIZE * i) for i in range(count)]
        self.file_bones = count
        if any(bone.parent >= i for i, bone in enumerate(self.bones)):
            raise ValueError('a bone comes before its parent')
        # the relocation table: sections (pointer, start, size, first entry, entries) and entries (start, runs, pointers
        # in a run, words between runs)
        sections, at = struct.unpack_from('<I', b, self.table + 8)[0], self.table + 16
        self.sections = [list(struct.unpack_from('<QIIII', b, at + 24 * i)) for i in range(sections)]
        at += 24 * sections
        entries = sum(section[4] for section in self.sections)
        self.entries = [struct.unpack_from('<IHBB', b, at + 8 * i) for i in range(entries)]
        if at + 8 * entries != size or size != len(b):
            raise ValueError('the relocation table is not at the end')

    def shapes(self):   # (bone's number at, weights per vertex, bone list at, its length) of each
        first, count = u64(self.body, self.at + 0x28), struct.unpack_from('<H', self.body, self.at + 0x6A)[0]
        for at in range(first, first + 0x60 * count, 0x60):
            yield at + 0x54, self.body[at + 0x5A], u64(self.body, at + 0x20), struct.unpack_from('<H', self.body, at + 0x58)[0]

    def world(self):   # where every bone rests
        out = []
        for bone in self.bones:
            out.append(times(out[bone.parent] if bone.parent >= 0 else STILL, bone.local()))
        return out

    def write(self, name):
        """The body with the bones as they are now and the model called `name`."""
        old, block, start = self.body, bytearray(), self.table
        slots = [at + 8 * (run * (pointers + gap) + i) for at, runs, pointers, gap in self.entries
                 for run in range(runs) for i in range(pointers)]

        def add(data):
            block.extend(bytes(-len(block) % 8))
            at = start + len(block)
            block.extend(data)
            return at

        def text(value):
            return add(struct.pack('<H', len(value)) + value.encode() + b'\0')

        def pointers(first, size, count):   # the relocated words of a record in an array, as the file has them
            return sorted({(at - first) % size for at in slots if first <= at < first + size * count})
        name_at = text(name)
        for i, bone in enumerate(self.bones):
            bone.number = i
            bone.name_at = bone.name_at or text(bone.name)
        bones_at = add(b''.join(bone.write() for bone in self.bones))
        nodes = index_nodes([bone.name for bone in self.bones])
        keys = [u64(old, self.index + 16)] + [bone.name_at for bone in self.bones]
        index = add(struct.pack('<II', 0, len(self.bones)) + b''.join(struct.pack('<IHHQ', *n, k) for n, k in zip(nodes, keys)))
        fresh = [bones_at + Bone.SIZE * i + p for p in pointers(self.bones_at, Bone.SIZE, self.file_bones) for i in range(len(self.bones))]
        fresh += [index + 8 + 16 * i + 8 for i in range(len(keys)) if i or self.index + 16 in slots]
        runs = []
        for at in sorted(fresh):
            if runs and at == runs[-1][0] + 8 * runs[-1][2] and runs[-1][2] < 255:
                runs[-1][2] += 1
            else:
                runs.append([at, 1, 1, 0])
        block.extend(bytes(-(len(block) + 8 * len(runs)) % GROWS_BY))
        grown = len(block) + 8 * len(runs)

        out = old[:start] + block
        for at in slots:   # what pointed behind the body still does
            if u64(old, at) >= start:
                struct.pack_into('<Q', out, at, u64(old, at) + grown)
        struct.pack_into('<QQ', out, self.skeleton + 8, index, bones_at)
        struct.pack_into('<H', out, self.skeleton + 0x38, len(self.bones))
        struct.pack_into('<Q', out, self.at + 8, name_at)
        struct.pack_into('<II', out, self.names_at, 0, 1)
        for i, (node, key) in enumerate(zip(index_nodes([name]), (u64(old, self.names_at + 16), name_at))):
            struct.pack_into('<IHHQ', out, self.names_at + 8 + 16 * i, *node, key)
        table = len(out)
        own = self.sections[0][4]
        sections = [list(section) for section in self.sections]
        sections[0][4] = own + len(runs)
        for section in sections[1:]:
            section[3] += len(runs)
            if section[1] >= start:   # the packed mesh, which comes behind the body
                section[1] += len(block)
        if all(section[1] >= table for section in sections[1:]):
            sections[0][2] = table - sections[0][1]
        out += struct.pack('<4sIII', b'_RLT', table, len(sections), 0) + b''.join(struct.pack('<QIIII', *s) for s in sections)
        out += b''.join(struct.pack('<IHBB', *e) for e in (*self.entries[:own], *runs, *self.entries[own:]))
        struct.pack_into('<II', out, 0x18, table, len(out))
        return bytes(out)


# ---- a character in Link's place

def fit(body, link_body, say=print):
    """The character's body with the changes this file's head describes."""
    model, link = Model(body), Model(link_body)
    links = {bone.name: bone for bone in link.bones}
    rested = model.world()
    now, face, hung = [], set(), []
    for i, bone in enumerate(model.bones):
        above = now[bone.parent] if bone.parent >= 0 else STILL
        if bone.name == FACE or bone.parent in face:
            face.add(i)
        moved = bone.parent >= 0 and above is not rested[bone.parent]
        local = times(undo(above), rested[i]) if moved else bone.local()   # where it has to be to stay where it was
        his = links.get(bone.name)
        turn = place = 0
        if his:
            turn = angle_between(local, his.local()) if i in face else 0
            free = bone.smooth < 0 and bone.rigid < 0 and not any(bone.angles[:3])
            place = free and max(map(abs, his.place)) <= 1e-6 < max(abs(row[3]) for row in local)
        if turn > SAME_TURN or place:
            if any(abs(s - 1) > 1e-6 for s in (*bone.scale, *his.scale)) or bone.flags >> 28 or bone.flags >> 16 & 7:
                say(f'  {bone.name} rests differently from Link\'s and is left so: it is scaled or turns by itself')
                turn = place = 0
        if turn > SAME_TURN or place:
            angles = his.angles[:3] if turn > SAME_TURN else bone.angles[:3]
            spot = (0.0, 0.0, 0.0) if place else tuple(row[3] for row in local)
            bone.rest_at(from_angles(angles, spot), angles)
            now.append(times(above, bone.local()))
            back = times(undo(now[i]), rested[i])   # what its own mesh and children have to make up for
            say(f'  {bone.name}: ' + (f'turned by {math.degrees(turn):.1f} degrees' if turn > SAME_TURN else 'moved to its parent'))
            if bone.smooth >= 0:
                at = model.inverse_at + 48 * bone.smooth
                old = struct.unpack_from('<12f', model.body, at)
                new = times(back, (old[0:4], old[4:8], old[8:12]))
                struct.pack_into('<12f', model.body, at, *new[0], *new[1], *new[2])
            hung.append((i, back))
        elif moved:
            bone.rest_at(local)
            now.append(times(above, bone.local()))
        else:
            now.append(rested[i])
    for i, back in hung:   # 4.
        hang_mesh_back(model, i, back, say)
    numbers = {bone.name: i for i, bone in enumerate(model.bones)}
    added = 0
    for bone in link.bones:   # 2., parents first as Link's file has them
        if bone.name in numbers:
            continue
        parent = numbers[link.bones[bone.parent].name] if bone.parent >= 0 else -1
        numbers[bone.name] = add_bone(model, bone, bone.name, parent, -1)
        added += 1
    say(f'  {added} of Link\'s bones added')
    return model.write(NEW_NAME)


def add_bone(model, like, name, parent, rigid):
    bone = Bone.__new__(Bone)
    bone.__dict__.update(like.__dict__, name=name, name_at=0, user=(0, 0, 0), user_count=0, parent=parent, smooth=-1, rigid=rigid)
    model.bones.append(bone)
    return len(model.bones) - 1


def hang_mesh_back(model, i, back, say):
    """The meshes in bone i's own space, hung on a new bone below it that rests at `back`."""
    bone, body, new = model.bones[i], model.body, len(model.bones)
    places = [at for at, weights, _, _ in model.shapes() if weights == 0]
    places += [first + 2 * k for _, weights, first, count in model.shapes() if weights <= 1 for k in range(count)]
    places = [at for at in places if struct.unpack_from('<H', body, at)[0] == i]
    if bone.rigid < 0 and not places:
        return
    add_bone(model, bone, bone.name + '_Bind', i, bone.rigid)
    model.bones[new].scale, model.bones[new].billboard = (1.0, 1.0, 1.0), 0
    model.bones[new].rest_at(back)
    if bone.rigid >= 0:
        at = model.entries_at + 2 * bone.rigid
        if struct.unpack_from('<H', body, at)[0] != i:
            raise ValueError(f'{bone.name} is not where its number says')
        places.append(at)
        bone.rigid = -1
    for at in places:
        struct.pack_into('<H', body, at, new)
    say(f'  {bone.name}\'s mesh hangs on {bone.name}_Bind')


def make(package, link_package, say=print):
    """A character's packed model, fit for Link's place."""
    body, mesh = unpack(package)
    fitted = fit(body, unpack(link_package)[0], say)
    out = pack(fitted, mesh)
    if unpack(out) != (fitted, mesh):
        raise ValueError('the packed model does not unpack to itself')
    return out
