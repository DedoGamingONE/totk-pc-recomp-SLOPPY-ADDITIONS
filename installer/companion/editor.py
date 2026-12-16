"""Edit known values of one progress.sav under the game's profile lock. Never reserialize a save: an edit overwrites
the bytes of the values it changes and nothing else, so keys a mod added and data the editor does not read survive.

What it edits (the same keys in the 1.2.1 and 1.4.x layouts; murmur3 hashes of these names, saves.murmur3):

- Status, inline values: PlayerStatus.CurrentRupee, PlayerStatus.MaxLife (in quarter hearts; PlayerStatus.Life is
  lowered with it so the current hearts never exceed the maximum), PlayerStatus.MaxStamina (1000 a wheel, a stamina
  vessel adds 200) and PlayerStatus.MaxEnergy (the Zonai battery, 1000 a cell).
- Pouch counts: Pouch.<Pouch>.Content.StockNum[i] beside Pouch.<Pouch>.Content.Name[i] for materials, arrows,
  Zonai devices (SpecialParts) and key items (Korok seeds Obj_KorokNuts, Poes MinusRupee_00, Lights of Blessing
  Obj_DungeonClearSeal, ...). A key item whose count is -1 is a single item without a count and stays as it is.
- Durability: Pouch.<Weapon|Bow|Shield>.Content.Life[i].
- Horse names: the wstr16[] array of the registered horses (16 UTF-16 units each). Its name is not known; the key is
  identified by its hash, HORSE_NAMES, found beside the str64[] array of the horses' actors (GameRomHorse*) in the
  same order, both 10 long.

Arrays: an array entry holds the offset of its data, a u32 element count followed by the elements (4 bytes for int[],
64 for str64[], 32 for wstr16[]). An item is changed only where the client names the same item at the same index as
the file holds, and only in a file whose SHA-256 the client read.
"""
import hashlib
import math
import os
import re
import struct
import tempfile
from pathlib import Path

from . import manager, saves

KEY = saves.murmur3('PlayerStatus.CurrentRupee')
LIMIT = 999999
LIFE = saves.murmur3('PlayerStatus.Life')
HORSE_NAMES = 0xd2ddb868
HORSE_ACTORS = 0x7bde80e9

# id: (key, type, low, high, step, label)
STATUS = {
    'rupees': ('PlayerStatus.CurrentRupee', 'int', 0, LIMIT, 1, 'Rupees'),
    'hearts': ('PlayerStatus.MaxLife', 'int', 4, 160, 4, 'Heart containers (quarter hearts)'),
    'stamina': ('PlayerStatus.MaxStamina', 'float', 1000, 3000, 200, 'Stamina (1000 a wheel)'),
    'battery': ('PlayerStatus.MaxEnergy', 'float', 1000, 8000, 200, 'Battery (1000 a cell)'),
}
# pouch: (value field, low, high, label)
POUCHES = {
    'Material': ('StockNum', 1, 999, 'Materials'),
    'Arrow': ('StockNum', 1, 999, 'Arrows'),
    'SpecialParts': ('StockNum', 1, 999, 'Zonai devices'),
    'KeyItem': ('StockNum', 0, 9999, 'Key items'),
    'Weapon': ('Life', 1, 9999, 'Weapon durability'),
    'Bow': ('Life', 1, 9999, 'Bow durability'),
    'Shield': ('Life', 1, 9999, 'Shield durability'),
}
NAME_UNITS = 16


class Layout:
    """The editable values of one known, complete progress.sav; raises Refused for anything else."""

    def __init__(self, data):
        p = data if isinstance(data, saves.Progress) else saves.Progress(data)
        if not p.known or len(p.counts) != len(saves.SECTIONS):
            raise manager.Refused('Unknown or incomplete save layout. This slot is read-only.')
        self.p, self.data = p, p.data
        self.hashes = [h for h, _ in struct.iter_unpack('<II', p.data[0x20:p.data_offset])]

    def entry(self, key, section):
        h = key if isinstance(key, int) else saves.murmur3(key)
        sec, off = self.p.index.get(h, (None, None))
        if sec != section or self.hashes.count(h) != 1:
            raise manager.Refused(f'Cannot identify a unique {section} field for {key}. This slot is read-only.')
        return off

    def scalar(self, field):
        key, kind, low, high, step, _ = STATUS[field]
        off = self.entry(key, kind) + 4
        value = struct.unpack_from('<i' if kind == 'int' else '<f', self.data, off)[0]
        return off, value

    def array(self, key, section, size):
        """(element offsets, element count) of an array value, after checking it lies inside the file."""
        off = self.entry(key, section)
        start = struct.unpack_from('<I', self.data, off + 4)[0]
        if not self.p.data_offset <= start <= len(self.data) - 4:
            raise manager.Refused(f'The {key} list points outside the save. This slot is read-only.')
        n = struct.unpack_from('<I', self.data, start)[0]
        if start + 4 + n * size > len(self.data):
            raise manager.Refused(f'The {key} list runs past the end of the save. This slot is read-only.')
        return [start + 4 + i * size for i in range(n)]

    def names(self, pouch):
        return [self.data[o:o + 64].split(b'\0')[0].decode('utf-8', 'replace')
                for o in self.array(f'Pouch.{pouch}.Content.Name', 'str64[]', 64)]

    def values(self, pouch):
        offs = self.array(f'Pouch.{pouch}.Content.{POUCHES[pouch][0]}', 'int[]', 4)
        return offs, [struct.unpack_from('<i', self.data, o)[0] for o in offs]

    def pouch(self, pouch):
        """[(index, actor, value, value offset)] of the filled, editable entries."""
        names = self.names(pouch)
        offs, vals = self.values(pouch)
        if len(names) != len(vals):
            raise manager.Refused(f'The {pouch} lists differ in length. This slot is read-only.')
        return [(i, n, v, o) for i, (n, v, o) in enumerate(zip(names, vals, offs)) if n and v >= 0]

    def horses(self):
        """[(index, name, actor, name offset)] of the registered horses."""
        offs = self.array(HORSE_NAMES, 'wstr16[]', NAME_UNITS * 2)
        actors = [self.data[o:o + 64].split(b'\0')[0].decode('utf-8', 'replace')
                  for o in self.array(HORSE_ACTORS, 'str64[]', 64)]
        if len(actors) != len(offs):
            raise manager.Refused('The horse lists differ in length. This slot is read-only.')
        out = []
        for i, (o, actor) in enumerate(zip(offs, actors)):
            raw = self.data[o:o + NAME_UNITS * 2]
            name = raw.decode('utf-16-le', 'replace').split('\0')[0]
            if actor:
                out.append((i, name, actor, o))
        return out


def field(progress):
    """(offset, rupees) of the rupee value; kept for the slot summary and the rupee-only route."""
    off, value = Layout(progress).scalar('rupees')
    return off, _amount(value)


def _amount(value):
    if type(value) is not int or not 0 <= value <= LIMIT:
        raise manager.Refused('Rupees must be a whole number from 0 to 999999.')
    return value


def _section(layout, guard):
    """Run guard(); a slot whose layout misses one group still shows the other groups."""
    try:
        return guard()
    except manager.Refused as e:
        return {'error': str(e)}


def describe(data, names=None):
    """Everything the editor can change in this save, for the page. names: actor -> display name (may be empty)."""
    layout = Layout(data)
    names = names or {}
    label = lambda actor: names.get(actor) or actor
    status = {}
    for fid, (key, kind, low, high, step, text) in STATUS.items():
        try:
            status[fid] = dict(value=layout.scalar(fid)[1], low=low, high=high, step=step, label=text)
        except manager.Refused as e:
            status[fid] = dict(error=str(e), label=text)
    pouches = {}
    for pouch, (_, low, high, text) in POUCHES.items():
        pouches[pouch] = _section(layout, lambda pouch=pouch, low=low, high=high, text=text: dict(
            label=text, low=low, high=high,
            items=[dict(index=i, actor=a, name=label(a), value=v) for i, a, v, _ in layout.pouch(pouch)]))
    horses = _section(layout, lambda: dict(items=[dict(index=i, name=n, actor=a) for i, n, a, _ in layout.horses()]))
    return {'status': status, 'pouches': pouches, 'horses': horses}


def _whole(value, low, high, what):
    if type(value) is not int or not low <= value <= high:
        raise manager.Refused(f'{what} must be a whole number from {low} to {high}.')
    return value


def patches(data, changes):
    """[(offset, bytes)] for a list of changes, each checked against this file; raises Refused on any mismatch."""
    if not isinstance(changes, list) or not changes or len(changes) > 2000:
        raise manager.Refused('Nothing to change.')
    layout = Layout(data)
    out = {}
    for c in changes:
        if not isinstance(c, dict):
            raise manager.Refused('Malformed change.')
        if c.get('status') in STATUS:
            fid = c['status']
            key, kind, low, high, step, text = STATUS[fid]
            value = _whole(c.get('value'), low, high, text)
            if (value - low) % step:
                raise manager.Refused(f'{text} must be a multiple of {step} from {low}.')
            off, current = layout.scalar(fid)
            # A value the game never writes (negative, not a number, rupees past the wallet) marks a save the editor
            # does not understand: that field stays as it is.
            if not math.isfinite(current) or current < 0 or (fid == 'rupees' and current > LIMIT):
                raise manager.Refused(f'The save holds {current} for {text}, not a value the game writes. '
                                      'This field is read-only.')
            out[off] = struct.pack('<i' if kind == 'int' else '<f', value)
            if fid == 'hearts':
                life = layout.entry(LIFE, 'int') + 4
                if struct.unpack_from('<i', layout.data, life)[0] > value:
                    out[life] = struct.pack('<i', value)
        elif c.get('pouch') in POUCHES:
            pouch = c['pouch']
            _, low, high, text = POUCHES[pouch]
            rows = {i: (a, v, o) for i, a, v, o in layout.pouch(pouch)}
            row = rows.get(c.get('index'))
            if not row or row[0] != c.get('actor'):
                raise manager.Refused('The item list changed. Reload the slot before editing.')
            out[row[2]] = struct.pack('<i', _whole(c.get('value'), low, high, f'{text} ({row[0]})'))
        elif 'horse' in c:
            rows = {i: o for i, _, _, o in layout.horses()}
            if c.get('horse') not in rows:
                raise manager.Refused('The horse list changed. Reload the slot before editing.')
            name = c.get('value')
            if not isinstance(name, str) or not name.strip() or re.search(r'[\x00-\x1f\x7f]', name):
                raise manager.Refused('A horse name needs at least one visible character.')
            raw = name.encode('utf-16-le')
            if len(raw) > (NAME_UNITS - 1) * 2:
                raise manager.Refused(f'A horse name holds at most {NAME_UNITS - 1} characters.')
            out[rows[c['horse']]] = raw.ljust(NAME_UNITS * 2, b'\0')
        else:
            raise manager.Refused('Unknown field.')
    return sorted(out.items())


def apply(data, edits):
    data = bytearray(data)
    for off, raw in edits:
        data[off:off + len(raw)] = raw
    return bytes(data)


def _target(profile, user, slot):
    if not (isinstance(user, str) and re.fullmatch('[a-f0-9]{32}', user)
            and isinstance(slot, str) and re.fullmatch('slot_[0-9]{2}', slot)):
        raise manager.Refused('Choose an existing user and save slot.')
    p = profile.resolve()
    for part in ('save', user, slot, 'progress.sav'):
        p = p / part
        if p.resolve() != p:
            raise manager.Refused('Linked save paths are read-only.')
    return p


def edit_fields(profile, user, slot, expected, changes):
    """Back up the whole user folder, then write the changes to one slot's progress.sav. {'backup', 'changed'}."""
    with manager._locked(profile):
        manager.recover(profile)
        journal = profile / 'save-tx'
        if journal.exists() and any(p.name.startswith('ready-') for p in journal.iterdir()):
            raise manager.Refused('A game save is waiting to be committed. Start and close the game first.')
        path = _target(profile, user, slot)
        before = path.read_bytes()
        if hashlib.sha256(before).hexdigest() != expected:
            raise manager.Refused('The save changed. Reload the slot before editing.')
        edits = patches(before, changes)
        changed = apply(before, edits)
        if changed == before:
            return {'backup': None, 'changed': 0}

        # Verify the full user tree, including sibling slots and unknown mod files, before replacing one file.
        name = manager._snapshot_locked(profile, user, 'pre-edit')
        backup = profile / 'save-backup' / name
        manager.check_backup(backup)
        if (backup / slot / path.name).read_bytes() != before:
            raise manager.Refused('The backup differs from the original. No edit was made.')

        fd, temp = tempfile.mkstemp(dir=profile, prefix='.edit-')
        stage = Path(temp)
        try:
            with os.fdopen(fd, 'wb') as out:
                out.write(changed)
                out.flush()
                os.fsync(out.fileno())
            staged = stage.read_bytes()
            # The staged file reads back as the same layout with only the edited bytes different.
            if staged != changed or Layout(staged).p.index != Layout(before).p.index:
                raise manager.Refused('The staged edit failed verification.')
            if path.read_bytes() != before:
                raise manager.Refused('The original changed. Reload the slot before editing.')
            os.replace(stage, path)
        finally:
            stage.unlink(missing_ok=True)
        return {'backup': name, 'changed': sum(1 for off, raw in edits if before[off:off + len(raw)] != raw)}


def edit(profile, user, slot, expected, amount):
    """The rupee-only edit of the first editor version: {'backup', 'amount'}."""
    amount = _amount(amount)
    result = edit_fields(profile, user, slot, expected, [{'status': 'rupees', 'value': amount}])
    return {'backup': result['backup'], 'amount': amount}
