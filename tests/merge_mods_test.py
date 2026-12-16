"""Unit tests for installer/merge.py (discovery, FNV-1a stamp key, calibration) and guilogic.Model live ETA."""
import os
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from installer import merge  # noqa: E402
from installer.guilogic import Catalog, Model  # noqa: E402


class MergeDiscoveryTest(unittest.TestCase):
    def test_order_and_disabled(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            mods = dest / 'mods'
            mods.mkdir()
            (mods / 'b.tkcl').write_bytes(b'12345')
            (mods / 'a.tkcl').write_bytes(b'123')
            (mods / 'c.tkcl').write_bytes(b'1234567')
            (mods / 'folder_mod').mkdir()
            (dest / 'totk.ini').write_text('[mods]\nmods_order = c.tkcl|a.tkcl\nmods_disabled = a.tkcl\n',
                                            encoding='utf-8')
            found = merge.discover_tkcl_mods(dest)
            self.assertEqual([m.name for m in found], ['c.tkcl', 'b.tkcl'])
            self.assertEqual([m.size for m in found], [7, 5])

    @unittest.skipIf(os.name == 'nt', 'a Windows file name cannot hold "|"')
    def test_pipe_in_name_is_skipped(self):
        # runtime/mods.c marks a .tkcl whose name holds '|' as MOD_BAD_NAME and leaves it out of the merge key.
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            (dest / 'mods').mkdir()
            (dest / 'mods' / 'bad|name.tkcl').write_bytes(b'123')
            (dest / 'mods' / 'good.tkcl').write_bytes(b'1234')
            found = merge.discover_tkcl_mods(dest)
            self.assertEqual([m.name for m in found], ['good.tkcl'])

    def test_runtime_key_matches_c_fnv(self):
        inputs = [merge.TkclInput('ZGW-1.0.8.tkcl', Path('ZGW-1.0.8.tkcl'), 2680077376, 0)]
        with tempfile.TemporaryDirectory() as td:
            k = merge.runtime_key(Path(td), inputs, False)
        self.assertEqual(len(k), 8)
        # Recompute independently matching runtime/mods.c resolve_merged_archives()
        h = 0x811C9DC5
        for b in b'\0\0ZGW-1.0.8.tkcl\x002680077376\x00':
            h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
        self.assertEqual(k, f'{h:08X}')

    def test_stamp_round_trip_and_staleness(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            (dest / 'mods').mkdir()
            (dest / 'mods' / 'a.tkcl').write_bytes(b'hello')
            inputs = merge.discover_tkcl_mods(dest)
            self.assertTrue(merge.pending_merge(dest))

            mroot = merge.merged_root(dest)
            (mroot / 'romfs').mkdir(parents=True)
            pid = merge.prepare_id(inputs[0], 'abc123')
            folder = merge.prepared_dir(dest, pid)
            (folder / 'romfs').mkdir(parents=True)
            (folder / merge.INDEX_NAME).touch()
            (folder / merge.PREPARE_STAMP).write_text('game=\n')
            merge.write_stamp(mroot, inputs, 'abc123', merge.archives_key(inputs, 'abc123'),
                              {'a.tkcl': pid}, 0, [], [])
            self.assertTrue(merge.merge_is_current(dest, inputs, 'abc123'))
            self.assertFalse(merge.merge_is_current(dest, inputs, 'different_helper_id'))

            # Changing archive size invalidates the stamp immediately
            (dest / 'mods' / 'a.tkcl').write_bytes(b'hello world')
            inputs2 = merge.discover_tkcl_mods(dest)
            self.assertFalse(merge.merge_is_current(dest, inputs2, 'abc123'))

    def test_prepare_settings_and_missing_index(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            (dest / 'mods').mkdir()
            (dest / 'mods/a.tkcl').touch()
            (dest / 'totk.ini').write_text('[language]\nlang = de\n[mods]\nmods_options = a.tkcl=\n')
            m, = merge.discover_all_tkcl(dest)
            self.assertEqual(merge.game_locale(dest), 'EUde')
            self.assertEqual(merge.read_ini_mod_options(dest), {'a.tkcl': ''})
            pid = merge.prepare_id(m, '', 'EUde', '')
            self.assertNotEqual(pid, merge.prepare_id(m, '', 'EUde'))
            self.assertNotEqual(pid, merge.prepare_id(m, '', 'USen', ''))
            folder = merge.prepared_dir(dest, pid)
            (folder / 'romfs').mkdir(parents=True)
            (folder / merge.PREPARE_STAMP).write_text('game=\n')
            self.assertEqual(merge.unprepared(dest), [m])
            (folder / merge.INDEX_NAME).touch()
            self.assertFalse(merge.unprepared(dest))

    def test_mixed_priority_and_same_size_folder_edit(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            folder = dest / 'mods/B/RomFS'
            folder.mkdir(parents=True)
            pack = folder / 'test.pack.zs'
            pack.write_bytes(b'abc')
            (dest / 'mods/A.tkcl').touch()
            inputs = merge.discover_tkcl_mods(dest)
            indexes = {'A.tkcl': {pack.name: '3:123', 'sound.bwav': '1:234'}}
            (folder / 'sound.bwav').touch()
            shared, _, before = merge.folder_conflicts(dest, indexes)
            self.assertEqual(shared, [pack.name])
            key = merge.runtime_key(dest, inputs, True)
            (dest / 'totk.ini').write_text('[mods]\nmods_order = B|A.tkcl\n')
            self.assertNotEqual(key, merge.runtime_key(dest, inputs, True))
            t = pack.stat().st_mtime + 5
            pack.write_bytes(b'def')
            os.utime(pack, (t, t))
            self.assertNotEqual(before, merge.folder_conflicts(dest, indexes)[2])
            (dest / 'totk.ini').write_text('[mods]\nmods_disabled = B\n')
            self.assertFalse(merge.folder_conflicts(dest, indexes)[0])

    def test_calibration_ema(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td)
            merge.update_calibration(dest, 100_000_000, 10.0)   # 10 MB/s
            merge.update_calibration(dest, 200_000_000, 10.0)   # 20 MB/s -> EMA = 0.4*20 + 0.6*10 = 14.0
            bench = merge._load_bench(dest)
            self.assertEqual(bench['runs'], 2)
            self.assertAlmostEqual(bench['mb_per_s'], 14.0, places=1)


class PortugueseBaseLayerTest(unittest.TestCase):
    """The imported Portuguese text sits under the mods: with Portuguese chosen on 1.2.1 the merge targets EUen, starts
    from the imported archive and takes a folder mod's message archive (any locale) in."""

    def make(self, td, lang, *, pack=True, version=None):
        dest = Path(td)
        romfs = dest / 'mods/ZGW/romfs'
        (romfs / 'Mals').mkdir(parents=True)
        (romfs / 'Mals/USen.Product.121.sarc.zs').write_bytes(b'zgw text')
        (romfs / 'Event').mkdir()
        (romfs / 'Event/Dye.bfevfl.zs').write_bytes(b'flow')
        (dest / 'romfs').mkdir()
        (dest / 'romfs/romfs.bin').write_bytes(b'game')
        if pack:
            merge.ptbr_pack_path(dest).parent.mkdir(parents=True)
            merge.ptbr_pack_path(dest).write_bytes(b'portugues')
        (dest / 'totk.ini').write_text(f'[language]\nlang = {lang}\n', encoding='utf-8')
        if version:
            (dest / 'totk-install.json').write_text(f'{{"format": 1, "version": "{version}", "steps": {{}}}}', encoding='utf-8')
        return dest

    def test_locale_and_base(self):
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'pt-BR')
            self.assertEqual(merge.game_locale(dest), 'EUen')
            self.assertEqual(merge.ptbr_base(dest), merge.ptbr_pack_path(dest))
            (dest / 'totk.ini').write_text('[language]\nlang = pt\n', encoding='utf-8')
            self.assertEqual(merge.game_locale(dest), 'EUen')
            self.assertIsNotNone(merge.ptbr_base(dest))
        with tempfile.TemporaryDirectory() as td:
            # English (EUen) with the import present: the mods' text stays on the game's English
            dest = self.make(td, 'en-GB')
            self.assertEqual(merge.game_locale(dest), 'EUen')
            self.assertIsNone(merge.ptbr_base(dest))
        with tempfile.TemporaryDirectory() as td:
            # 1.4.3 ships Brazilian Portuguese (USpt) itself
            dest = self.make(td, 'pt-BR', version='1.4.3')
            self.assertEqual(merge.game_locale(dest), 'USpt')
            self.assertIsNone(merge.ptbr_base(dest))

    def test_one_folder_mod_merges_onto_portuguese(self):
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'pt-BR')
            shared, involved, items = merge.folder_conflicts(dest)
            self.assertEqual(shared, [merge.PTBR_TARGET])
            self.assertEqual([f.name for f in involved], ['ZGW'])
            self.assertEqual([rel for rel, _ in items[0][1]], ['Mals/USen.Product.121.sarc.zs'])
        with tempfile.TemporaryDirectory() as td:
            # without the import, or in another language, one folder mod merges nothing
            self.assertFalse(merge.folder_conflicts(self.make(td, 'pt-BR', pack=False))[0])
        with tempfile.TemporaryDirectory() as td:
            self.assertFalse(merge.folder_conflicts(self.make(td, 'en-US'))[0])

    def test_archive_and_folder_share_the_text(self):
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'pt-BR')
            indexes = {'A.tkcl': {merge.PTBR_TARGET: '9:1', 'Pack/X.pack.zs': '3:2'}}
            self.assertEqual(merge.folder_conflicts(dest, indexes)[0], [merge.PTBR_TARGET])

    def test_keys_follow_the_layer(self):
        with tempfile.TemporaryDirectory() as td:
            dest = self.make(td, 'pt-BR')
            _, _, items = merge.folder_conflicts(dest)
            game, key = merge.game_key(dest), merge.mods_key([], 'EUen', None, items, dest=dest)
            self.assertIn('|ptbr=', game)
            (dest / 'totk.ini').write_text('[language]\nlang = en-GB\n', encoding='utf-8')
            self.assertNotIn('|ptbr=', merge.game_key(dest))
            self.assertNotEqual(key, merge.mods_key([], 'EUen', None, items, dest=dest))
            (dest / 'totk.ini').write_text('[language]\nlang = pt-BR\n', encoding='utf-8')
            merge.ptbr_pack_path(dest).write_bytes(b'portugues, outra vez')
            self.assertNotEqual(game, merge.game_key(dest))
            self.assertNotEqual(key, merge.mods_key([], 'EUen', None, items, dest=dest))
            merge.ptbr_pack_path(dest).unlink()
            self.assertFalse(merge.folder_conflicts(dest)[0])


class LiveEtaTest(unittest.TestCase):
    def test_byte_weighted_eta_progression(self):
        cat = Catalog('en')
        m = Model()
        m.apply({'type': 'step', 'step': 'merge_mods', 'state': 'started', 't': 0.0})
        m.apply({'type': 'progress', 'step': 'merge_mods', 'phase': 'merge',
                 'done': 10, 'total': 1000, 'unit': 'files',
                 'bytes_done': 10_000_000, 'bytes_total': 1_000_000_000, 'est_s': 50.0, 't': 0.5})
        # Early (<2.5s and <3%): estimating
        self.assertEqual(m.eta_text(cat), cat('ui.eta_estimating'))

        # Advance smoothly at 20 MB/s (50s total)
        m.apply({'type': 'progress', 'step': 'merge_mods', 'phase': 'merge',
                 'done': 200, 'total': 1000, 'unit': 'files',
                 'bytes_done': 200_000_000, 'bytes_total': 1_000_000_000, 'est_s': 50.0, 't': 10.0})
        eta = m.eta_seconds()
        self.assertIsNotNone(eta)
        self.assertGreater(eta, 30.0)
        self.assertLess(eta, 50.0)
        self.assertIn('remaining', m.eta_text(cat).lower())

        # Done clears ETA
        m.apply({'type': 'step', 'step': 'merge_mods', 'state': 'done', 'seconds': 48.0, 't': 48.0})
        self.assertIsNone(m.eta_seconds())
        self.assertEqual(m.eta_text(cat), '')


if __name__ == '__main__':
    unittest.main()
