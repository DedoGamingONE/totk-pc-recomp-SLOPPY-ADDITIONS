"""Offline edits on synthetic saves only. Run python tests/companion_editor_test.py."""
import hashlib
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / 'tests')]
from companion_saves_test import UID, fake_progress, make_profile  # noqa: E402
from installer.companion import api_manager, editor, manager, saves, server  # noqa: E402


class EditorTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.profile = make_profile(self.root / 'profile', rupees=123)
        self.user = self.profile / 'save' / UID
        self.slot = self.user / 'slot_00'
        self.path = self.slot / 'progress.sav'
        self.app = server.App(self.root / 'state', profile=self.profile)
        self.body = dict(profile=str(self.profile), user=UID, slot='slot_00', amount=321,
                         digest=saves.slot_summary(self.slot)['edit_digest'])

    def call(self, **kw):
        return api_manager.save_rupees(self.app, {}, {**self.body, **kw})

    def test_round_trip_and_unknown_bytes(self):
        for version in saves.LAYOUTS:
            with self.subTest(version=version):
                data = fake_progress(version, {'PlayerStatus.CurrentRupee': 123, 'Mod.Test': 77},
                                     {20: [(0xabcd1234, 17)]}) + b'uninterpreted mod payload'
                self.path.write_bytes(data)
                digest = hashlib.sha256(data).hexdigest()
                original = saves.tree_hash(self.user)
                count = len(saves.backups(self.profile))
                self.assertEqual(self.call(digest=digest, amount=123), (200, {'backup': None, 'amount': 123}))
                self.assertEqual(saves.tree_hash(self.user), original)
                self.assertEqual(len(saves.backups(self.profile)), count)
                status, result = self.call(digest=digest, amount=999999)
                self.assertEqual(status, 200)
                backup = self.profile / 'save-backup' / result['backup']
                self.assertTrue(backup.name.endswith('-pre-edit'))
                self.assertEqual(saves.tree_hash(backup), original)
                offset, _ = editor.field(saves.Progress(data))
                self.assertEqual(self.path.read_bytes(), data[:offset] + struct.pack('<i', 999999) + data[offset+4:])
                manager.restore(self.profile, UID, backup.name)
                self.assertEqual(saves.tree_hash(self.user), original)

    def test_refuse_malformed_or_ambiguous(self):
        for data in (fake_progress(version=999), fake_progress(), fake_progress(extra_sections={20: [(editor.KEY, 1)]}),
                     fake_progress(ints={'PlayerStatus.CurrentRupee': 7}, extra_sections={2: [(editor.KEY, 2)]}),
                     fake_progress(ints={'PlayerStatus.CurrentRupee': -1}), b'truncated'):
            self.path.write_bytes(data)
            self.assertNotIn('edit_digest', saves.slot_summary(self.slot))
            self.assertEqual(self.call(digest=hashlib.sha256(data).hexdigest())[0], 409)
            self.assertEqual(self.path.read_bytes(), data)
        self.assertEqual(saves.backups(self.profile), [])

    def test_profile_lock_and_unfinished_commit(self):
        with saves.lock(self.profile):
            self.assertEqual(self.call()[0], 409)
        (self.profile / 'save-tx' / 'ready-2').mkdir(parents=True)
        self.assertEqual(self.call()[0], 409)
        self.assertFalse(saves.backups(self.profile))

    def test_invalid_requests(self):
        for amount in (True, '10', 2.5, None, -1, 1000000):
            self.assertEqual(self.call(amount=amount)[0], 409)
        for kw in (dict(slot='../slot_00'), dict(profile='other'), dict(digest='old'), dict(user='../bad')):
            self.assertEqual(self.call(**kw)[0], 409)
        self.assertFalse(saves.backups(self.profile))

    def test_stale_preview(self):
        self.path.write_bytes(self.path.read_bytes() + b'new data')
        self.assertEqual(self.call()[0], 409)
        self.assertFalse(saves.backups(self.profile))

    def test_backup_failure(self):
        original = saves.tree_hash(self.user)
        with patch.object(manager, '_snapshot_locked', side_effect=OSError('full')):
            self.assertEqual(self.call()[0], 409)
        self.assertEqual(original, saves.tree_hash(self.user))

    def test_incomplete_backup(self):
        original = saves.tree_hash(self.user)
        copy = manager._copy_save

        def omit(src, dest):
            copy(src, dest)
            (dest / 'slot_00' / 'caption.sav').unlink()

        with patch.object(manager, '_copy_save', side_effect=omit):
            self.assertEqual(self.call()[0], 409)
        self.assertEqual(original, saves.tree_hash(self.user))
        self.assertEqual(saves.backups(self.profile), [])

    def test_publication_failure(self):
        original = saves.tree_hash(self.user)
        with patch.object(editor.os, 'replace', side_effect=PermissionError('unavailable')):
            self.assertEqual(self.call()[0], 409)
        self.assertEqual(original, saves.tree_hash(self.user))
        self.assertEqual(len(saves.backups(self.profile)), 1)
        self.assertFalse(list(self.profile.glob('.edit-*')))


def fake_save(version=0x47e0f4, ints=None, floats=None, arrays=None, tail=b''):
    """A progress.sav with values and arrays. arrays: {key or hash: (section, [elements])}, str64[] elements as str,
    wstr16[] as str, int[] as int."""
    sec = {n: [] for n in saves.SECTIONS}
    sizes = {'str64[]': 64, 'wstr16[]': 32, 'int[]': 4}
    for k, v in (ints or {}).items():
        sec['int'].append((saves.murmur3(k), v & 0xffffffff))
    for k, v in (floats or {}).items():
        sec['float'].append((saves.murmur3(k), struct.unpack('<I', struct.pack('<f', v))[0]))
    blobs = []
    for k, (s, items) in (arrays or {}).items():
        h = k if isinstance(k, int) else saves.murmur3(k)
        if s == 'int[]':
            raw = b''.join(struct.pack('<i', x) for x in items)
        elif s == 'str64[]':
            raw = b''.join(x.encode().ljust(64, b'\0') for x in items)
        else:
            raw = b''.join(x.encode('utf-16-le').ljust(32, b'\0') for x in items)
        sec[s].append([h, None])
        blobs.append((sec[s][-1], struct.pack('<I', len(items)) + raw))
    n = sum(len(v) + 1 for v in sec.values())
    data_off = 0x20 + 8 * n
    blob = b''
    for entry, raw in blobs:
        entry[1] = data_off + len(blob)
        blob += raw
    body = b''.join(struct.pack('<II', 0, 0) + b''.join(struct.pack('<II', h, v) for h, v in sec[name])
                    for name in saves.SECTIONS)
    return struct.pack('<III', saves.MAGIC, version, data_off) + bytes(0x14) + body + blob + tail


def full_save(version=0x47e0f4, tail=b''):
    return fake_save(version, ints={'PlayerStatus.CurrentRupee': 50, 'PlayerStatus.MaxLife': 20, 'PlayerStatus.Life': 18,
                                    'Mod.Test': 9},
                     floats={'PlayerStatus.MaxStamina': 1200.0, 'PlayerStatus.MaxEnergy': 3000.0},
                     arrays={'Pouch.Material.Content.Name': ('str64[]', ['Item_Fruit_A', '', 'Item_Ore_A']),
                             'Pouch.Material.Content.StockNum': ('int[]', [5, -1, 12]),
                             'Pouch.KeyItem.Content.Name': ('str64[]', ['Obj_KorokNuts', 'Parasail']),
                             'Pouch.KeyItem.Content.StockNum': ('int[]', [13, -1]),
                             'Pouch.Weapon.Content.Name': ('str64[]', ['Weapon_Sword_001', '']),
                             'Pouch.Weapon.Content.Life': ('int[]', [20, -1]),
                             editor.HORSE_NAMES: ('wstr16[]', ['Epona', '']),
                             editor.HORSE_ACTORS: ('str64[]', ['GameRomHorseEpona', ''])},
                     tail=tail)


class FieldsTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.profile = make_profile(self.root / 'profile')
        self.user = self.profile / 'save' / UID
        self.path = self.user / 'slot_00' / 'progress.sav'
        self.app = server.App(self.root / 'state', profile=self.profile)

    def edit(self, data, changes):
        self.path.write_bytes(data)
        return api_manager.save_edit(self.app, {}, dict(profile=str(self.profile), user=UID, slot='slot_00',
                                                         digest=hashlib.sha256(data).hexdigest(), changes=changes))

    def test_describe(self):
        view = editor.describe(full_save(), {'Item_Fruit_A': 'Apple'})
        self.assertEqual(view['status']['hearts']['value'], 20)
        self.assertEqual(view['status']['stamina']['value'], 1200.0)
        self.assertEqual([(i['index'], i['name'], i['value']) for i in view['pouches']['Material']['items']],
                         [(0, 'Apple', 5), (2, 'Item_Ore_A', 12)])
        self.assertEqual([i['actor'] for i in view['pouches']['KeyItem']['items']], ['Obj_KorokNuts'])
        self.assertIn('error', view['pouches']['Arrow'])           # absent here: that group alone is read-only
        self.assertEqual(view['horses']['items'], [{'index': 0, 'name': 'Epona', 'actor': 'GameRomHorseEpona'}])

    def test_round_trip(self):
        changes = [{'status': 'hearts', 'value': 12}, {'status': 'stamina', 'value': 3000},
                   {'status': 'battery', 'value': 8000}, {'status': 'rupees', 'value': 999999},
                   {'pouch': 'Material', 'index': 2, 'actor': 'Item_Ore_A', 'value': 999},
                   {'pouch': 'KeyItem', 'index': 0, 'actor': 'Obj_KorokNuts', 'value': 1000},
                   {'pouch': 'Weapon', 'index': 0, 'actor': 'Weapon_Sword_001', 'value': 500},
                   {'horse': 0, 'value': 'Zelda Horse'}]
        for version in saves.LAYOUTS:
            with self.subTest(version=version):
                data = full_save(version, tail=b'mod payload')
                self.path.write_bytes(data)
                original = saves.tree_hash(self.user)
                status, result = self.edit(data, changes)
                self.assertEqual(status, 200, result)
                self.assertEqual(result['changed'], 9)                     # 8 values and the lowered current hearts
                after = self.path.read_bytes()
                self.assertEqual(len(after), len(data))
                self.assertTrue(after.endswith(b'mod payload'))
                view = editor.describe(after)
                self.assertEqual({k: v['value'] for k, v in view['status'].items()},
                                 {'rupees': 999999, 'hearts': 12, 'stamina': 3000.0, 'battery': 8000.0})
                p = saves.Progress(after)
                self.assertEqual((p.get('PlayerStatus.Life'), p.get('Mod.Test')), (12, 9))
                self.assertEqual(view['pouches']['Material']['items'][1]['value'], 999)
                self.assertEqual(view['pouches']['KeyItem']['items'][0]['value'], 1000)
                self.assertEqual(view['pouches']['Weapon']['items'][0]['value'], 500)
                self.assertEqual(view['horses']['items'][0]['name'], 'Zelda Horse')
                edits = editor.patches(data, changes)
                self.assertEqual(after, editor.apply(data, edits))
                changed = [i for i in range(len(data)) if data[i] != after[i]]
                self.assertTrue(all(any(o <= i < o + len(r) for o, r in edits) for i in changed))
                manager.restore(self.profile, UID, result['backup'])
                self.assertEqual(saves.tree_hash(self.user), original)

    def test_refused(self):
        data = full_save()
        bad = [[], [{'status': 'hearts', 'value': 13}], [{'status': 'hearts', 'value': 164}],
               [{'status': 'stamina', 'value': 1100}], [{'status': 'stamina', 'value': 1200.5}],
               [{'pouch': 'Material', 'index': 1, 'actor': '', 'value': 3}],
               [{'pouch': 'Material', 'index': 0, 'actor': 'Item_Ore_A', 'value': 3}],
               [{'pouch': 'Material', 'index': 0, 'actor': 'Item_Fruit_A', 'value': 0}],
               [{'pouch': 'KeyItem', 'index': 1, 'actor': 'Parasail', 'value': 3}],
               [{'pouch': 'Arrow', 'index': 0, 'actor': 'NormalArrow', 'value': 3}],
               [{'horse': 1, 'value': 'Ghost'}], [{'horse': 0, 'value': 'x' * 16}], [{'horse': 0, 'value': 'a\nb'}],
               [{'horse': 0, 'value': '  '}], [{'field': 'anything'}], ['hearts']]
        for changes in bad:
            with self.subTest(changes=changes):
                self.assertEqual(self.edit(data, changes)[0], 409)
                self.assertEqual(self.path.read_bytes(), data)
        self.assertEqual(saves.backups(self.profile), [])

    def test_damaged_arrays(self):
        good = full_save()
        p = saves.Progress(good)
        off = p.index[saves.murmur3('Pouch.Material.Content.StockNum')][1]
        damaged = good[:off + 4] + struct.pack('<I', len(good) + 100) + good[off + 8:]
        self.assertIn('error', editor.describe(damaged)['pouches']['Material'])
        self.assertEqual(self.edit(damaged, [{'pouch': 'Material', 'index': 0, 'actor': 'Item_Fruit_A', 'value': 3}])[0], 409)

    @unittest.skipUnless(os.environ.get('COMPANION_TEST_SAVES'), 'no private save copies specified')
    def test_real_saves(self):
        """COMPANION_TEST_SAVES: folders holding copies of real slot_NN/progress.sav files (1.2.1 and 1.4.x)."""
        files = [f for d in os.environ['COMPANION_TEST_SAVES'].split(os.pathsep) for f in Path(d).rglob('progress.sav')]
        layouts = set()
        for f in files:
            data = f.read_bytes()
            view = editor.describe(data)
            layouts.add(saves.Progress(data).layout)
            self.assertTrue(all('value' in v for v in view['status'].values()), f)
            for pouch in ('Material', 'KeyItem', 'Weapon', 'Shield', 'Bow'):
                self.assertNotIn('error', view['pouches'][pouch], f)
            self.assertNotIn('error', view['horses'], f)
            item = view['pouches']['Material']['items'][0]
            changes = [{'status': 'hearts', 'value': 40}, {'pouch': 'Material', 'index': item['index'],
                                                         'actor': item['actor'], 'value': 999}]
            after = editor.apply(data, editor.patches(data, changes))
            again = editor.describe(after)
            self.assertEqual(again['status']['hearts']['value'], 40)
            self.assertEqual(again['pouches']['Material']['items'][0]['value'], 999)
            self.assertEqual(saves.Progress(after).index, saves.Progress(data).index)
        self.assertEqual(layouts, {'1.2.1', '1.4.x'})


if __name__ == '__main__':
    unittest.main()
