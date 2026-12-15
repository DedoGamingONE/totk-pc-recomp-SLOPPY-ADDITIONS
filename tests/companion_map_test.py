"""Vanilla startup, missing input, isolated recovery and map state. Optional COMPANION_TEST_ROMFS uses real data."""
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from installer.companion import api_map, paths, server  # noqa: E402


class MapTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.state = self.root / 'state'
        self.folder = self.root / 'input'
        self.folder.mkdir()
        for name in ('index.json', 'romfs.bin'):
            (self.folder / name).touch()

    def isolated(self):
        from contextlib import ExitStack
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.probes = []

        def guard(fn):
            def checked(path, *args, **kwargs):
                if any(word in str(path).lower() for word in ('zgw', 'app.asar', 'compendium-patcher', 'zelda dungeon')):
                    self.probes.append(path)
                    raise AssertionError('unexpected discovery during vanilla startup')
                return fn(path, *args, **kwargs)
            return checked

        for obj, name in [(Path, 'stat'), (Path, 'open'), (os, 'scandir'), (os, 'listdir')]:
            stack.enter_context(patch.object(obj, name, guard(getattr(obj, name))))
        return server.App(self.state, install=self.root / 'empty')

    def test_isolation_recovery_and_same_version_replacement(self):
        app = self.isolated()
        self.assertEqual(api_map.open_map(app, {}, {})[0], 422)
        self.assertFalse((self.state / 'map-source.json').exists())
        raw = [b'first']

        class Fixture:
            def __init__(self, path):
                self.read = lambda key: raw[0]

            def __enter__(self):
                return self

            def __exit__(self, *exc):
                pass

            def find(self, prefix, suffix=''):
                if prefix.startswith('Mals'):
                    return ['Mals/USen.Product.121.sarc.zs']
                return [f'{prefix}{l}_{x:02}-{y:02}_02_T.bntx.zs'
                        for l in 'GSU' for x in range(12) for y in range(10)]

        with patch.object(api_map.formats, 'Romfs', Fixture), patch.object(api_map.formats, 'sarc'), \
                patch.object(api_map, 'locations', return_value=[{'id': 'a'}]), \
                patch.object(api_map.map_tiles, 'texture', side_effect=lambda d: d), \
                patch.object(api_map.map_tiles, 'decoder'), patch.object(api_map.map_tiles, 'png', side_effect=lambda d: d):
            status, view = api_map.open_map(app, {}, {'folder': str(self.folder)})
            self.assertEqual(status, 200)
            q = {'cell': ['G/1/1'], 'v': [view['fingerprint']]}
            self.assertEqual(api_map.tile(app, q, None).data, b'first')
            self.assertEqual(api_map.open_map(app, {}, {'folder': str(self.root / 'missing')})[0], 422)
            self.assertEqual(api_map.tile(app, q, None).data, b'first')
            raw[0] = b'second'
            new = api_map.open_map(app, {}, {})[1]
            self.assertNotEqual(view['fingerprint'], new['fingerprint'])
            self.assertEqual(api_map.tile(app, q, None)[0], 404)
        self.assertFalse(self.probes)

    @unittest.skipUnless(os.environ.get('COMPANION_TEST_ROMFS'), 'no private RomFS specified')
    def test_real_vanilla(self):
        app = self.isolated()
        self.assertEqual(api_map.open_map(app, {}, {})[0], 422)
        status, view = api_map.open_map(app, {}, {'folder': os.environ['COMPANION_TEST_ROMFS']})
        self.assertEqual(status, 200, view.get('error'))
        self.assertTrue(any(p['name'] == 'Lookout Landing' and p['layer'] == 'G' for p in view['markers']))
        self.assertEqual(len(app.data['atlas'].tiles), 360)
        self.assertTrue(app.data['atlas'].image('G/5/4').startswith(b'\x89PNG'))
        self.assertFalse(self.probes)

    def test_same_label_keeps_two_ids(self):
        data = {'City': [{'InstanceID': ['12', '13'], 'Trans': [[1, 2, 3], [4, 5, 6]], 'LocationName': 'place'}]}
        with patch.object(api_map.formats, 'msbt', return_value={'place': 'Town'}), \
                patch.object(api_map.formats, 'byml', side_effect=[data, {}]):
            pts = api_map.locations(unittest.mock.Mock(), {'LocationMsg/Location.msbt': b'', 'LocationMsg/Dungeon.msbt': b''})
        self.assertEqual(len(pts), 2)
        self.assertNotEqual(pts[0]['id'], pts[1]['id'])

    def test_old_missing_and_stale_feed(self):
        feed = self.root / 'position.json'
        self.assertIsNone(api_map.live_position(feed, time.time()))
        paths.write_json(feed, {'x': 1, 'y': 2, 'z': -3})
        now = feed.stat().st_mtime
        self.assertEqual(api_map.live_position(feed, now)['z'], -3)
        self.assertIsNone(api_map.live_position(feed, now + 6))

    def test_malformed_tile_rejected(self):
        with self.assertRaises(ValueError):
            api_map.map_tiles.texture(b'wrong format')


if __name__ == '__main__':
    unittest.main()
