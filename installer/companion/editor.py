"""Change one inline rupee value under the game's profile lock. Never reserialize a save."""
import hashlib
import os
import re
import struct
import tempfile
from pathlib import Path

from . import manager, saves

KEY = saves.murmur3('PlayerStatus.CurrentRupee')
LIMIT = 999999


def _amount(value):
    if type(value) is not int or not 0 <= value <= LIMIT:
        raise manager.Refused('Rupees must be a whole number from 0 to 999999.')
    return value


def field(progress):
    if not progress.known or len(progress.counts) != len(saves.SECTIONS):
        raise manager.Refused('Unknown or incomplete save layout. This slot is read-only.')
    section, offset = progress.index.get(KEY, (None, None))
    if section != 'int' or sum(h == KEY for h, _ in struct.iter_unpack(
            '<II', progress.data[0x20:progress.data_offset])) != 1:
        raise manager.Refused('Cannot identify a unique integer rupee field. This slot is read-only.')
    return offset + 4, _amount(progress.get(KEY))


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


def edit(profile, user, slot, expected, amount):
    amount = _amount(amount)
    with manager._locked(profile):
        manager.recover(profile)
        journal = profile / 'save-tx'
        if journal.exists() and any(p.name.startswith('ready-') for p in journal.iterdir()):
            raise manager.Refused('A game save is waiting to be committed. Start and close the game first.')
        path = _target(profile, user, slot)
        before = path.read_bytes()
        if hashlib.sha256(before).hexdigest() != expected:
            raise manager.Refused('The save changed. Reload the slot before editing.')
        offset, old = field(saves.Progress(before))
        if old == amount:
            return {'backup': None, 'amount': old}

        # Verify the full user tree, including sibling slots and unknown mod files, before replacing one file.
        name = manager._snapshot_locked(profile, user, 'pre-edit')
        backup = profile / 'save-backup' / name
        manager.check_backup(backup)
        if (backup / slot / path.name).read_bytes() != before:
            raise manager.Refused('The backup differs from the original. No edit was made.')

        changed = before[:offset] + struct.pack('<i', amount) + before[offset+4:]
        fd, temp = tempfile.mkstemp(dir=profile, prefix='.rupees-')
        stage = Path(temp)
        try:
            with os.fdopen(fd, 'wb') as out:
                out.write(changed)
                out.flush()
                os.fsync(out.fileno())
            if stage.read_bytes() != changed or field(saves.read_progress(stage)) != (offset, amount):
                raise manager.Refused('The staged edit failed verification.')
            if path.read_bytes() != before:
                raise manager.Refused('The original changed. Reload the slot before editing.')
            os.replace(stage, path)
        finally:
            stage.unlink(missing_ok=True)
        return {'backup': name, 'amount': amount}
