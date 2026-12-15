"""installer/companion shared save access (C02) on synthetic saves: the progress.sav reader, the profile lookup and
choice, the profile lock, consistent copies while commits land, and the backup store listing. No game files.

Run: python tests/companion_saves_test.py
"""
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.companion import profiles, saves, server  # noqa: E402

UID = 'a0bf821cb0053f108309c543a6e2ab0f'


def fake_progress(version=0x47e0f4, ints=None, extra_sections=None):
    """A progress.sav with the 33 type sections; ints {key: value} go into the int section, extra_sections
    {section index: [(hash, value)]} anywhere else (a mod's keys)."""
    ints = ints or {}
    entries = []
    for i in range(len(saves.SECTIONS)):
        entries.append((0, 0))
        if i == 2:
            entries += [(saves.murmur3(k), v & 0xffffffff) for k, v in ints.items()]
        entries += (extra_sections or {}).get(i, [])
    off = 0x20 + 8 * len(entries)
    head = struct.pack('<III', saves.MAGIC, version, off) + bytes(0x14)
    body = b''.join(struct.pack('<II', h, v) for h, v in entries)
    return head + body + bytes(16)


def make_profile(root, rupees=123, uid=UID):
    prof = Path(root)
    slot = prof / 'save' / uid / 'slot_00'
    slot.mkdir(parents=True)
    (slot / 'progress.sav').write_bytes(fake_progress(ints={'PlayerStatus.CurrentRupee': rupees,
                                                            'PlayerStatus.MaxLife': 12}))
    (slot / 'caption.sav').write_bytes(b'c' * 64)
    hi, lo = int(uid[:16], 16), int(uid[16:], 16)
    (prof / 'account.uid').write_bytes(lo.to_bytes(8, 'little') + hi.to_bytes(8, 'little'))
    return prof


class FormatTest(unittest.TestCase):
    def test_murmur3_vectors(self):
        self.assertEqual(saves.murmur3(''), 0)
        self.assertEqual(saves.murmur3('hello'), 0x248bfa47)
        self.assertEqual(saves.murmur3('The quick brown fox jumps over the lazy dog'), 0x2e4ff723)

    def test_reads_known_keys_and_keeps_mod_keys(self):
        data = fake_progress(ints={'PlayerStatus.CurrentRupee': 4321, 'PlayerStatus.MaxLife': 20},
                             extra_sections={0: [(0x1234567, 1)], 20: [(0x7654321, 9)]})
        p = saves.Progress(data)
        self.assertTrue(p.known)
        self.assertEqual(p.layout, '1.2.1')
        self.assertEqual(p.get('PlayerStatus.CurrentRupee'), 4321)
        self.assertEqual(p.get(0x1234567), True)
        self.assertEqual(p.get(0x7654321), 9)
        self.assertIsNone(p.get('No.Such.Key'))
        self.assertEqual(p.counts['int'], 2)

    def test_unknown_layout_is_header_only(self):
        p = saves.Progress(fake_progress(version=0x123456))
        self.assertFalse(p.known)
        self.assertEqual(p.index, {})

    def test_rejects_damage(self):
        with self.assertRaises(ValueError):
            saves.Progress(b'\0' * 64)
        with self.assertRaises(ValueError):
            saves.Progress(b'short')
        bad = bytearray(fake_progress())
        struct.pack_into('<I', bad, 8, 0x21)   # data offset not on an entry boundary
        with self.assertRaises(ValueError):
            saves.Progress(bytes(bad))


class ProfileTest(unittest.TestCase):
    def test_active_user(self):
        with tempfile.TemporaryDirectory() as t:
            make_profile(t)
            self.assertEqual(profiles.active_user(t), UID)
            self.assertEqual(profiles.users_in(t), [UID])

    def test_profile_of(self):
        self.assertEqual(profiles.profile_of('/g', {}), Path('/g/profile'))
        self.assertEqual(profiles.profile_of('/g', {'TOTK_PROFILE_DIR': 'p2'}), Path('/g/p2'))

    def test_pick(self):
        C = profiles.Candidate
        a, b = C(Path('/a'), 'recent', ['u']), C(Path('/b'), 'chosen', [])
        self.assertEqual(profiles.pick([C(Path('/i'), 'install', []), a]), (profiles.pick([C(Path('/i'), 'install', [])])))
        self.assertIs(profiles.pick([b, a])[0], b)
        self.assertIs(profiles.pick([a])[0], a)
        self.assertEqual(profiles.pick([a, C(Path('/c'), 'recent', ['v'])]), (None, True),
                         'two populated profiles without context: nobody is picked')
        self.assertEqual(profiles.pick([]), (None, False))

    def test_candidates_dedup_and_choice(self):
        with tempfile.TemporaryDirectory() as t:
            state, inst = Path(t) / 'state', Path(t) / 'game'
            make_profile(inst / 'profile')
            os.environ['TOTK_SETUP_RECENT'] = str(Path(t) / 'none.json')
            try:
                c = profiles.candidates(state, inst, inst / 'profile')
                self.assertEqual([x.source for x in c], ['argument'])
                profiles.choose(state, inst / 'profile')
                c = profiles.candidates(state)
                self.assertEqual([x.source for x in c], ['chosen'])
            finally:
                del os.environ['TOTK_SETUP_RECENT']


class LockTest(unittest.TestCase):
    def test_lock_and_in_use(self):
        with tempfile.TemporaryDirectory() as t:
            self.assertFalse(saves.in_use(t))
            with saves.lock(t):
                self.assertTrue(saves.in_use(t))
                # another process sees it too, as the game would
                code = ('import sys; sys.path.insert(0, sys.argv[1]); from installer.companion import saves; '
                        'print(saves.in_use(sys.argv[2]))')
                out = subprocess.run([sys.executable, '-c', code, str(ROOT), t], capture_output=True, text=True)
                self.assertEqual(out.stdout.strip(), 'True', out.stderr)
            self.assertFalse(saves.in_use(t))
            self.assertIsNone(saves.in_use(Path(t) / 'missing'))


class SnapshotTest(unittest.TestCase):
    def test_copies_are_whole_commits(self):
        """A writer swaps commits in as the game does (save/<uid> -> old, ready -> save/<uid>) with every file of a
        generation holding its number; every snapshot must show one generation only."""
        with tempfile.TemporaryDirectory() as t:
            prof = Path(t) / 'profile'
            save = prof / 'save' / UID
            names = [f'slot_0{i}/progress.sav' for i in range(4)] + ['option.sav']

            def generation(n, where):
                for name in names:
                    p = where / name
                    p.parent.mkdir(parents=True, exist_ok=True)
                    p.write_bytes(str(n).encode() * 20000)

            generation(0, save)
            stop = threading.Event()
            commits = [0]

            def writer():
                n = 0
                tx = prof / 'save-tx'
                tx.mkdir()
                while not stop.is_set():
                    n += 1
                    ready, old = tx / 'ready', tx / 'old'
                    generation(n, ready)
                    for _ in range(50):
                        try:
                            os.rename(save, old)
                            break
                        except PermissionError:   # Windows: a copy has a file open, as a virus scanner would
                            time.sleep(0.002)
                    else:
                        shutil.rmtree(ready)
                        continue
                    os.rename(ready, save)
                    shutil.rmtree(old)
                    commits[0] = n
                    time.sleep(0.03)   # the game commits seconds apart; still far more often than a player saves

            real_copy = saves._copy_file

            def slow_copy(a, b):   # a gap between files, where a commit can land mid-copy
                r = real_copy(a, b)
                time.sleep(0.004)
                return r

            saves._copy_file = slow_copy
            self.addCleanup(setattr, saves, '_copy_file', real_copy)
            th = threading.Thread(target=writer, daemon=True)
            th.start()
            ok = mixed = 0
            try:
                for i in range(40):
                    dest = Path(t) / f'copy{i}'
                    try:
                        saves.snapshot(prof, UID, dest, tries=20, wait=0.001)
                    except saves.Unavailable:
                        continue
                    gens = {(dest / n).read_bytes() for n in names}
                    if len(gens) == 1:
                        ok += 1
                    else:
                        mixed += 1
                    shutil.rmtree(dest)
            finally:
                stop.set()
                th.join()
            self.assertEqual(mixed, 0)
            self.assertGreater(ok, 5)
            self.assertGreater(commits[0], 5, 'the writer really committed during the reads')

    def test_only_some_files(self):
        with tempfile.TemporaryDirectory() as t:
            prof = make_profile(Path(t) / 'p')
            (prof / 'save' / UID / 'album').mkdir()
            (prof / 'save' / UID / 'album' / '000_Photo.jpg').write_bytes(b'j' * 100)
            out = saves.snapshot(prof, UID, Path(t) / 'c', only=saves.progress_only)
            self.assertTrue((out / 'slot_00' / 'progress.sav').is_file())
            self.assertFalse((out / 'album').exists())

    def test_missing_save(self):
        with tempfile.TemporaryDirectory() as t:
            with self.assertRaises(saves.Unavailable):
                saves.snapshot(t, UID, Path(t) / 'c', tries=2, wait=0)


class BackupTest(unittest.TestCase):
    def test_names(self):
        P = saves.parse_backup_name
        self.assertEqual(P('20261215-101010-123')[0], 'commit')
        self.assertEqual(P('20261215-101010-123-7')[0], 'commit')
        self.assertEqual(P('20261215-101010-123-boot')[0], 'boot')
        self.assertEqual(P('20261215-101010-123-002-pre-edit')[0], 'pre-edit')
        self.assertIsNone(P('my copy'))
        self.assertIsNone(P('20261215-101010-123-weird'))

    def test_listing_and_hash_match_the_game(self):
        with tempfile.TemporaryDirectory() as t:
            prof = make_profile(Path(t) / 'p')
            store = prof / 'save-backup'
            b = store / '20261215-101010-123-boot'
            shutil.copytree(prof / 'save' / UID, b)
            digest, files, size = saves.tree_hash(b)
            (b / 'manifest.json').write_text(json.dumps({'format': 1, 'reason': 'boot', 'hash': digest,
                                                         'created_utc': '2026-12-15T10:10:10.123Z', 'files': files,
                                                         'size': size, 'game_version': '1.2.1', 'user': UID}))
            (store / 'not a snapshot').mkdir()
            (store / '20261214-090000-000').mkdir()
            got = saves.backups(prof)
            self.assertEqual([g['name'] for g in got], ['20261215-101010-123-boot', '20261214-090000-000'])
            self.assertEqual(saves.tree_hash(b), (digest, files, size), 'manifest.json is not part of the hash')
            self.assertTrue(got[0]['complete'])
            self.assertFalse(got[1]['complete'])


class ApiTest(unittest.TestCase):
    def test_saves_call(self):
        with tempfile.TemporaryDirectory() as t:
            inst = Path(t) / 'game'
            make_profile(inst / 'profile', rupees=777)
            app = server.App(Path(t) / 'state', install=inst)
            from installer.companion import api_saves
            st, r = api_saves._saves(app, {}, None)
            self.assertEqual(st, 200)
            p = r['profile']
            self.assertEqual((p['user'], p['in_use'], p['consistent']), (UID, False, True))
            self.assertEqual(p['slots'][0]['rupees'], 777)
            self.assertEqual(list((Path(t) / 'state' / 'tmp').iterdir()), [], 'the read copy is removed')
            st, r = api_saves._choose(app, {}, {'profile': str(Path(t))})
            self.assertEqual(st, 400)


if __name__ == '__main__':
    unittest.main(verbosity=1)
