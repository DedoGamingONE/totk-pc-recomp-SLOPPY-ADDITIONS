"""installer/companion save manager (C05) on synthetic saves: snapshots in the game's store format, byte-identical
restore with a backup first, refusal while the profile is locked, an interrupted swap, imports from the Ryujinx,
yuzu/Eden, JKSV and Checkpoint layouts (folder and .zip), unsafe archives, version checks and export.

Run: python tests/companion_manager_test.py
"""
import json
import os
import subprocess
import sys
import tempfile
import time
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tests'))
from installer.companion import manager, saves  # noqa: E402
from companion_saves_test import UID, fake_progress, make_profile  # noqa: E402


def tree(root):
    root = Path(root)
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in sorted(root.rglob('*')) if p.is_file()
            and p.name not in ('manifest.json', 'label.txt')}


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.t = Path(self.tmp.name)
        self.prof = make_profile(self.t / 'game' / 'profile', rupees=100)
        (self.t / 'game' / 'totk-install.json').write_text(json.dumps({'format': 1, 'version': '1.2.1'}))
        (self.prof / 'save' / UID / 'option.sav').write_bytes(b'opt')
        self.live = self.prof / 'save' / UID
        self.work = self.t / 'work'
        self.work.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def rupees(self):
        return saves.read_progress(self.live / 'slot_00' / 'progress.sav').get('PlayerStatus.CurrentRupee')

    def set_rupees(self, n):
        (self.live / 'slot_00' / 'progress.sav').write_bytes(fake_progress(ints={'PlayerStatus.CurrentRupee': n}))


class SnapshotRestoreTest(Base):
    def test_snapshot_is_a_store_entry_the_game_reads(self):
        name = manager.snapshot(self.prof, UID, 'before the boss')
        d = self.prof / 'save-backup' / name
        self.assertTrue(name.endswith('-manual'))
        self.assertEqual(saves.parse_backup_name(name)[0], 'manual')
        m = json.loads((d / 'manifest.json').read_text())
        self.assertEqual((m['format'], m['reason'], m['user'], m['game_version']), (1, 'manual', UID, '1.2.1'))
        self.assertEqual(m['hash'], saves.tree_hash(self.live)[0], 'same hash as the save: the game dedupes on it')
        self.assertEqual((d / 'label.txt').read_text().strip(), 'before the boss')
        self.assertEqual(tree(d), tree(self.live))
        names = [manager.snapshot(self.prof, UID) for _ in range(3)]
        self.assertEqual(names, sorted(names), 'each later snapshot sorts after the earlier ones')
        self.assertEqual(len(set(names)), 3)

    def test_restore_is_byte_identical_and_backs_up_first(self):
        name = manager.snapshot(self.prof, UID)
        want = tree(self.live)
        self.set_rupees(5)
        before = manager.restore(self.prof, UID, name)
        self.assertEqual(tree(self.live), want)
        self.assertEqual(self.rupees(), 100)
        self.assertTrue(before.endswith('-pre-restore'))
        pre = self.prof / 'save-backup' / before
        self.assertEqual(saves.read_progress(pre / 'slot_00' / 'progress.sav').get('PlayerStatus.CurrentRupee'), 5)
        self.assertFalse(list((self.prof / 'save').glob('.companion-*')))
        self.assertTrue((self.prof / '.totk.lock').exists())

    def test_damaged_backup_refused(self):
        name = manager.snapshot(self.prof, UID)
        (self.prof / 'save-backup' / name / 'slot_00' / 'progress.sav').write_bytes(b'broken')
        self.set_rupees(7)
        with self.assertRaises(manager.Refused):
            manager.restore(self.prof, UID, name)
        self.assertEqual(self.rupees(), 7, 'nothing changed')

    def test_refused_while_game_holds_the_lock(self):
        name = manager.snapshot(self.prof, UID)
        self.set_rupees(9)
        code = ('import sys, time; sys.path.insert(0, sys.argv[1]); from installer.companion import saves; '
                'l = saves.lock(sys.argv[2]); print("held", flush=True); time.sleep(30)')
        p = subprocess.Popen([sys.executable, '-c', code, str(ROOT), str(self.prof)], stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(p.stdout.readline().strip(), 'held')
            for fn in (lambda: manager.restore(self.prof, UID, name), lambda: manager.snapshot(self.prof, UID),
                       lambda: manager.import_save(self.prof, UID, self.prof / 'save-backup' / name,
                                                   self.t / 'game', self.work)):
                with self.assertRaises(manager.Refused) as e:
                    fn()
                self.assertIn('Close the game', str(e.exception))
        finally:
            p.kill()
            p.wait()
        self.assertEqual(self.rupees(), 9)

    def test_interrupted_swap_recovers(self):
        want = tree(self.live)
        save = self.prof / 'save'
        # killed after save/<uid> was renamed away, the staged copy whole: the next write completes the swap
        stage = save / (manager.STAGE + UID)
        manager._copy_save(self.live, stage)
        os.rename(self.live, save / (manager.OLD + UID))
        manager.snapshot(self.prof, UID)
        self.assertEqual(tree(self.live), want)
        self.assertFalse(list(save.glob('.companion-*')))
        # killed while staging (no swap started): the staged copy goes, the save stays
        manager._copy_save(self.live, stage)
        (stage / 'slot_00' / 'progress.sav').write_bytes(b'half')
        manager.snapshot(self.prof, UID)
        self.assertEqual(tree(self.live), want)
        self.assertFalse(stage.exists())

    def test_delete_and_label_rules(self):
        name = manager.snapshot(self.prof, UID)
        manager.set_label(self.prof, name, 'x')
        manager.set_label(self.prof, name, '')
        self.assertFalse((self.prof / 'save-backup' / name / 'label.txt').exists())
        game_own = self.prof / 'save-backup' / '20261201-101010-000-commit'
        game_own.mkdir()
        with self.assertRaises(manager.Refused):
            manager.delete(self.prof, game_own.name)
        with self.assertRaises(manager.Refused):
            manager.delete(self.prof, '../save')
        manager.delete(self.prof, name)
        self.assertFalse((self.prof / 'save-backup' / name).exists())


class ImportExportTest(Base):
    def other_save(self, root, rupees=4242, version=0x47e0f4):
        root = Path(root)
        for i in range(2):
            (root / f'slot_0{i}').mkdir(parents=True)
            (root / f'slot_0{i}' / 'progress.sav').write_bytes(
                fake_progress(version=version, ints={'PlayerStatus.CurrentRupee': rupees + i}))
        (root / 'option.sav').write_bytes(b'o2')
        return root

    def check_imported(self, rupees=4242):
        self.assertEqual(self.rupees(), rupees)
        self.assertFalse((self.live / 'ExtraData0').exists())
        self.assertFalse((self.live / '.nx_save_meta.bin').exists())
        pre = [b for b in saves.backups(self.prof) if b['reason'] == 'pre-import']
        self.assertEqual(len(pre), 1, 'a pre-import backup of the old save')

    def test_ryujinx_folder(self):
        base = self.t / 'Ryujinx' / 'bis' / 'user' / 'save' / '0000000000000012' / '0'
        self.other_save(base)
        (base.parent / 'ExtraData0').write_bytes(b'x')
        manager.import_save(self.prof, UID, self.t / 'Ryujinx', self.t / 'game', self.work)
        self.check_imported()

    def test_yuzu_eden_folder(self):
        base = self.t / 'eden' / 'nand' / 'user' / 'save' / '0000000000000000' / ('ab' * 16) / '0100F2C0115B6000'
        self.other_save(base)
        manager.import_save(self.prof, UID, base, self.t / 'game', self.work)
        self.check_imported()

    def test_jksv_zip_and_checkpoint_folder(self):
        src = self.other_save(self.t / 'jk', rupees=31)
        (src / '.nx_save_meta.bin').write_bytes(b'meta')
        z = self.t / 'JKSV - 2026.12.15 @ 10.00.00.zip'
        with zipfile.ZipFile(z, 'w') as f:
            for p in src.rglob('*'):
                if p.is_file():
                    f.write(p, p.relative_to(src).as_posix())
        manager.import_save(self.prof, UID, z, self.t / 'game', self.work)
        self.check_imported(31)
        cp = self.t / 'Checkpoint' / 'saves' / '0x0100F2C0115B6000 The Legend of Zelda' / '20261215-100000'
        self.other_save(cp, rupees=77)
        manager.import_save(self.prof, UID, self.t / 'Checkpoint', self.t / 'game', self.work)
        self.assertEqual(self.rupees(), 77)
        self.assertEqual(list(self.work.iterdir()) and [p for p in self.work.iterdir() if any(p.iterdir())], [],
                         'unpacked archives are removed')

    def test_refusals(self):
        self.other_save(self.t / 'two' / 'a')
        self.other_save(self.t / 'two' / 'b')
        for bad in (self.t / 'two', self.t / 'nothing-here'):
            with self.assertRaises(manager.Refused):
                manager.import_save(self.prof, UID, bad, self.t / 'game', self.work)
        newer = self.other_save(self.t / 'newer', version=0x49e946)
        with self.assertRaises(manager.Refused) as e:
            manager.import_save(self.prof, UID, newer, self.t / 'game', self.work)
        self.assertIn('newer', str(e.exception))
        unknown = self.other_save(self.t / 'unknown', version=0x123)
        with self.assertRaises(manager.Refused):
            manager.import_save(self.prof, UID, unknown, self.t / 'game', self.work)
        evil = self.t / 'evil.zip'
        with zipfile.ZipFile(evil, 'w') as f:
            f.writestr('../../escape/slot_00/progress.sav', fake_progress())
        with self.assertRaises(manager.Refused):
            manager.import_save(self.prof, UID, evil, self.t / 'game', self.work)
        self.assertFalse((self.t.parent / 'escape').exists())
        self.assertEqual(self.rupees(), 100, 'nothing changed')

    def test_export_round_trip(self):
        want = tree(self.live)
        out = manager.export_zip(self.prof, UID, self.t, self.work)
        with zipfile.ZipFile(out) as z:
            self.assertIn('slot_00/progress.sav', z.namelist())
        self.set_rupees(1)
        manager.import_save(self.prof, UID, out, self.t / 'game', self.work)
        self.assertEqual(tree(self.live), want, 'export then import gives the same bytes')


if __name__ == '__main__':
    unittest.main(verbosity=1)
