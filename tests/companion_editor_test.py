"""Offline edits on synthetic saves only. Run python tests/companion_editor_test.py."""
import hashlib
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
        self.assertFalse(list(self.profile.glob('.rupees-*')))


if __name__ == '__main__':
    unittest.main()
