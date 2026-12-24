"""installer/companion Play page: profiles (save folder and mod list each) in temporary installs, the totk.ini keys that
select one, what a switch keeps, refusals while the game runs, and the start of the game (a fake process).

Run: python tests/companion_play_test.py
"""
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tests'))
from installer import cli  # noqa: E402
from installer.companion import api_mods, manager, mods, play, profiles, saves, server  # noqa: E402
from companion_saves_test import UID, make_profile  # noqa: E402
from companion_test import request  # noqa: E402

INI = '[graphics]\nfullscreen = 0\n\n[mods]\nmods_order = B|A\nmods_disabled = A\n# mods_options =\n'


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        env = mock.patch.dict(os.environ)
        env.start()
        self.addCleanup(env.stop)
        os.environ.pop('TOTK_PROFILE_DIR', None)
        os.environ.pop('TOTK_MODS_DIR', None)
        self.inst = Path(self.tmp.name) / 'game'
        self.main = make_profile(self.inst / 'profile', rupees=100)
        play.exe_of(self.inst).write_bytes(b'x')
        self.ini = self.inst / 'totk.ini'
        self.ini.write_text(INI, encoding='utf-8')
        for n in 'AB':
            (self.inst / 'mods' / n).mkdir(parents=True)

    def text(self):
        return self.ini.read_text(encoding='utf-8')

    def state(self):
        order, off = mods.order_and_disabled(self.inst)
        return order, off

    def by_name(self, name):
        return next(p for p in play.view(self.inst)['profiles'] if p['name'] == name)


class ProfilesTest(Base):
    def test_an_install_without_profiles_is_main_and_nothing_is_written(self):
        before = sorted(p.name for p in self.inst.iterdir())
        v = play.view(self.inst)
        self.assertEqual([(p['name'], p['current'], p['mods']) for p in v['profiles']],
                         [('Main', True, {'on': 1, 'all': 2})])
        self.assertEqual(sorted(p.name for p in self.inst.iterdir()), before)
        self.assertEqual(self.text(), INI)

    def test_switching_keeps_each_profiles_saves_and_mods(self):
        pid = play.create(self.inst, 'Vanilla', with_mods=False)
        self.assertEqual(self.text(), INI, 'creating does not switch')
        play.select(self.inst, pid)
        self.assertEqual(profiles.profile_of(self.inst), self.inst / 'profiles' / pid)
        self.assertEqual(self.state(), (['B', 'A'], {'A', 'B'}))
        self.assertIn('fullscreen = 0', self.text())
        mods.set_state(self.inst, ['A', 'B'], ['B'])        # edited while Vanilla is in use
        play.select(self.inst, play.MAIN)
        self.assertEqual(profiles.profile_of(self.inst), self.main)
        self.assertNotIn('profile_dir', self.text())
        self.assertEqual(self.state(), (['B', 'A'], {'A'}))
        play.select(self.inst, pid)
        self.assertEqual(self.state(), (['A', 'B'], {'B'}))

    def test_a_mod_installed_later_is_off_in_the_other_profiles(self):
        pid = play.create(self.inst, 'Other')
        (self.inst / 'mods' / 'New').mkdir()
        (self.inst / 'mods' / 'A').rmdir()
        play.select(self.inst, pid)
        self.assertEqual(self.state(), (['B', 'New'], {'New'}))
        play.select(self.inst, play.MAIN)
        self.assertEqual(self.state(), (['B', 'New'], set()), 'it was on in the profile it was installed in')

    def test_options_and_no_code_belong_to_the_profile(self):
        self.ini.write_text(INI + 'mods_options = B.tkcl=x\nmods_no_code = B\n', encoding='utf-8')
        pid = play.create(self.inst, 'Other')
        play.select(self.inst, pid)
        self.ini.write_text(self.text().replace('B.tkcl=x', 'B.tkcl=y'), encoding='utf-8')
        play.select(self.inst, play.MAIN)
        self.assertIn('mods_options = B.tkcl=x\n', self.text())
        play.select(self.inst, pid)
        self.assertIn('mods_options = B.tkcl=y\n', self.text())
        self.assertIn('mods_no_code = B\n', self.text())

    def test_copied_saves_are_whole_and_separate(self):
        pid = play.create(self.inst, 'Copy', copy_saves=True)
        dest = self.inst / 'profiles' / pid
        self.assertEqual(saves.tree_hash(dest / 'save' / UID), saves.tree_hash(self.main / 'save' / UID))
        self.assertEqual(profiles.active_user(dest), profiles.active_user(self.main))
        (dest / 'save' / UID / 'slot_00' / 'progress.sav').write_bytes(b'changed')
        self.assertNotEqual(saves.tree_hash(dest / 'save' / UID), saves.tree_hash(self.main / 'save' / UID))

    def test_a_pending_game_commit_is_not_copied(self):
        (self.main / 'save-tx' / 'ready-1').mkdir(parents=True)
        with self.assertRaises(manager.Refused):
            play.create(self.inst, 'Copy', copy_saves=True)
        self.assertEqual(list((self.inst / 'profiles').iterdir()), [], 'nothing half made stays')

    def test_names(self):
        play.create(self.inst, '  Two   words ')
        for bad in ('', ' ', 'main', 'TWO WORDS', 'x' * 41, None):
            with self.assertRaises(manager.Refused, msg=repr(bad)):
                play.create(self.inst, bad)
        play.rename(self.inst, play.MAIN, 'My game')
        self.assertTrue(self.by_name('My game')['current'])

    def test_remove_moves_the_saves_aside(self):
        pid = play.create(self.inst, 'Old: one?', copy_saves=True)
        for refused in (play.MAIN, 'nothing'):
            with self.assertRaises(manager.Refused):
                play.remove(self.inst, refused)
        play.select(self.inst, pid)
        with self.assertRaises(manager.Refused):
            play.remove(self.inst, pid)
        play.select(self.inst, play.MAIN)
        moved = Path(play.remove(self.inst, pid))
        self.assertEqual(moved.parent, self.inst / 'profiles-removed')
        self.assertTrue(profiles.users_in(moved))
        self.assertEqual(len(play.view(self.inst)['profiles']), 1)
        self.assertTrue(profiles.users_in(self.main))

    def test_everything_refuses_while_the_game_runs_on_any_profile(self):
        pid = play.create(self.inst, 'Other')
        for held in (self.main, self.inst / 'profiles' / pid):
            before = self.text()
            with saves.lock(held):
                self.assertTrue(play.view(self.inst)['running'])
                for call in (lambda: play.select(self.inst, pid), lambda: play.create(self.inst, 'X'),
                             lambda: play.rename(self.inst, pid, 'X'), lambda: play.remove(self.inst, pid),
                             lambda: play.start(self.inst, popen=self.fail)):
                    with self.assertRaises(manager.Refused):
                        call()
            self.assertEqual(self.text(), before)
        self.assertEqual(len(play.view(self.inst)['profiles']), 2)

    def test_mods_page_locks_every_profile_and_makes_no_missing_folder(self):
        gone, other = play.create(self.inst, 'Gone'), play.create(self.inst, 'Other')
        shutil.rmtree(self.inst / 'profiles' / gone)
        app = mock.Mock(install=self.inst, profile=None)
        with api_mods._locked(app):
            self.assertTrue(saves.in_use(self.main))
            self.assertTrue(saves.in_use(self.inst / 'profiles' / other))
        self.assertFalse((self.inst / 'profiles' / gone).exists())
        with self.assertRaises(manager.Refused):
            play.select(self.inst, gone)

    def test_a_failed_switch_leaves_the_old_profile(self):
        pid = play.create(self.inst, 'Other', with_mods=False)
        with mock.patch.object(play.os, 'replace', wraps=os.replace) as replace:
            replace.side_effect = lambda a, b: (_ for _ in ()).throw(OSError('full')) if Path(b) == self.ini \
                else os.rename(a, b) if not Path(b).exists() else (Path(b).unlink(), os.rename(a, b))
            with self.assertRaises(OSError):
                play.select(self.inst, pid)
        self.assertEqual(self.text(), INI)
        self.assertTrue(self.by_name('Main')['current'])

    def test_a_damaged_list_is_not_overwritten(self):
        play.create(self.inst, 'Other')
        path = self.inst / 'profiles' / 'profiles.json'
        path.write_text('{"profiles": [', encoding='utf-8')
        with self.assertRaises(manager.Refused):
            play.create(self.inst, 'Third')
        self.assertEqual(path.read_text(encoding='utf-8'), '{"profiles": [')


class BuildingTest(Base):
    def refused(self):
        self.assertTrue(play.view(self.inst)['building'])
        app = mock.Mock(install=self.inst, profile=None)
        for call in (lambda: play.start(self.inst, popen=self.fail), lambda: play.create(self.inst, 'X'),
                     lambda: play.rename(self.inst, play.MAIN, 'X'), lambda: api_mods._locked(app).__enter__()):
            with self.assertRaises(manager.Refused):
                call()

    def test_nothing_changes_while_the_setup_holds_its_lock(self):
        self.assertIsNone(cli.hold_build_lock(self.inst), 'a first install has no build-cache')
        cache = self.inst / 'build-cache'
        self.assertFalse(cache.exists())
        cache.mkdir()
        held = cli.hold_build_lock(self.inst)
        self.refused()
        self.assertIsNone(cli.hold_build_lock(self.inst, tries=2), 'a busy lock does not stop a setup')
        held.release()
        self.assertFalse(play.view(self.inst)['building'])

    def test_the_moment_before_the_setup_starts(self):
        skip = self.inst / 'build-cache' / 'rebuild.skip'
        skip.parent.mkdir()
        skip.write_text('1234ABCD')
        self.refused()
        old = skip.stat().st_mtime - play.REBUILD_STARTS - 1
        os.utime(skip, (old, old))
        self.assertFalse(play.view(self.inst)['building'])


class IniTest(Base):
    def test_profile_dir_is_read_as_the_game_reads_it(self):
        for text, want in (('profile_dir = a\n', 'a'), ('TOTK_Profile_Dir="b c"\n', 'b c'),
                           ('profile_dir = a\n[x]\nprofile_dir =\n', 'a'), ('profile_dir=a\nprofile_dir = b', 'b'),
                           ('# profile_dir = a\n', None), ('\ufeffprofile_dir = a\r\n', 'a')):
            self.ini.write_text(text, encoding='utf-8', newline='')
            self.assertEqual(profiles.ini_profile_dir(self.inst), want, text)
        self.ini.unlink()
        self.assertEqual(profiles.profile_of(self.inst), self.main)

    def test_repeated_lines_do_not_bring_an_old_value_back(self):
        self.ini.write_text('mods_disabled = A\nprofile_dir = profile\n' + INI + 'profile_dir = profile\n', encoding='utf-8')
        pid = play.create(self.inst, 'Other')
        play.select(self.inst, pid)
        self.assertEqual(self.text().count('profile_dir'), 1)
        self.assertEqual(self.text().count('mods_disabled'), 1)

    def test_mains_own_profile_dir_comes_back(self):
        make_profile(self.inst / 'my saves')
        self.ini.write_text('\ufeffprofile_dir = my saves\r\n' + INI, encoding='utf-8', newline='')
        pid = play.create(self.inst, 'Other')
        play.select(self.inst, pid)
        play.select(self.inst, play.MAIN)
        self.assertEqual(profiles.profile_of(self.inst), self.inst / 'my saves')
        self.assertTrue(self.ini.read_bytes().startswith(b'\xef\xbb\xbf'))

    def test_a_foreign_folder_or_the_environment_stops_a_switch(self):
        pid = play.create(self.inst, 'Other')
        self.ini.write_text(INI + 'profile_dir = elsewhere\n', encoding='utf-8')
        self.assertEqual(Path(play.view(self.inst)['folder']), self.inst / 'elsewhere')
        with self.assertRaises(manager.Refused):
            play.select(self.inst, pid)
        self.ini.write_text(INI, encoding='utf-8')
        os.environ['TOTK_PROFILE_DIR'] = 'profile'
        with self.assertRaises(manager.Refused):
            play.select(self.inst, pid)


class StartTest(Base):
    def test_start_runs_the_installs_game_in_its_folder(self):
        seen = {}
        play.start(self.inst, popen=lambda cmd, **kw: seen.update(cmd=cmd, **kw))
        self.assertEqual((seen['cmd'], seen['cwd']), ([str(play.exe_of(self.inst))], str(self.inst)))
        self.assertIsNotNone(self.by_name('Main')['last_played'])
        play.exe_of(self.inst).unlink()
        self.assertFalse(play.view(self.inst)['ready'])
        with self.assertRaises(manager.Refused):
            play.start(self.inst, popen=self.fail)

    def test_play_time(self):
        for text, want in (('total_seconds 75\n', 75), ('\ufefftotal_seconds 5', 5), ('bad', None)):
            (self.main / 'playtime.txt').write_text(text, encoding='utf-8')
            self.assertEqual(self.by_name('Main')['play_seconds'], want)

    def test_calls(self):
        app = server.App(Path(self.tmp.name) / 'state', install=self.inst)
        app.serve()
        threading.Thread(target=app.httpd.serve_forever, kwargs={'poll_interval': 0.05}, daemon=True).start()
        self.addCleanup(app.httpd.server_close)
        self.addCleanup(app.httpd.shutdown)
        call = lambda method, path, body=None: request(app, method, path, app.token, body)
        self.assertEqual(call('POST', '/api/map/marks', {'id': 'cave', 'done': True})[0], 200)
        fresh = call('POST', '/api/play/create', {'name': 'New game'})[1]
        st, made = call('POST', '/api/play/create', {'name': 'Mod free', 'saves': 'copy', 'mods': 'none'})
        self.assertEqual(st, 200)
        app.profile = self.main                                     # as after a pick on the Saves page
        self.assertEqual(call('POST', '/api/play/select', {'id': made['id']})[0], 200)
        self.assertEqual(Path(call('GET', '/api/info')[1]['profile']), self.inst / 'profiles' / made['id'])
        self.assertEqual(call('GET', '/api/map/marks')[1]['marks'], {'cave': True}, 'copied with the saves')
        self.assertEqual(call('POST', '/api/play/select', {'id': fresh['id']})[0], 200)
        self.assertEqual(call('GET', '/api/map/marks')[1]['marks'], {}, 'a new game starts without marks')
        self.assertEqual(call('POST', '/api/play/select', {'id': made['id']})[0], 200)
        self.assertEqual(call('POST', '/api/play/remove', {'id': made['id']})[0], 409)
        proc = mock.Mock(spec=subprocess.Popen)
        proc.poll.return_value = None
        with mock.patch.object(play, 'start', return_value=proc) as start:
            self.assertEqual(call('POST', '/api/play/start', {})[0], 200)
            self.assertEqual(call('POST', '/api/play/start', {})[0], 409, 'a second click starts nothing')
            self.assertEqual(start.call_count, 1)
        self.assertTrue(call('GET', '/api/play')[1]['running'])
        proc.poll.return_value = 3
        v = call('GET', '/api/play')[1]
        self.assertEqual((v['running'], v['exit_code']), (False, 3))


if __name__ == '__main__':
    unittest.main()
