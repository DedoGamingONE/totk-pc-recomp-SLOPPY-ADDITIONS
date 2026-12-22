"""tools/scene_check.py without a game: log reading, picture limits and the verdict, on made-up logs and pictures."""
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
import scene_check as sc

SCENE = {'time': [4, 12], 'loads': 1}


def perf(frame, world, ms=10.0):
    return (f'[host] perf: frame {frame}: interval avg {ms:.2f} ms max 12.00 ms (100.0 fps); x; replay avg 5.00 ms; '
            f'ab 0/60; world {world:.1f} s; main avg 6.00 ms; workers avg 20.00 ms; per frame: draws 1\n'
            f'[host] perf: frame {frame}: gpu avg 3.00 ms; bound: cpu\n')


def log(ms=10.0, end='validation errors 0, shader failures 0, draws skipped 0'):
    return ('[host] frame step: world clock starts at present 9\n[host] load 1: 8.00 s, 465 frames\n'
            + perf(60, 4.2, 99) + perf(120, 5.0, ms) + perf(180, 11.9, ms) + perf(240, 12.4, 99)
            + f'boot: frames 240 presented ({end})\n')


def result(text):
    return dict(sc.parse_log(text, SCENE, {}), quiet=True, cpu_before=0.0, cpu_others=0.0)


class SceneCheckTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.scene = np.random.default_rng(1).integers(0, 256, (27, 48, 3)).repeat(10, 0).repeat(10, 1)

    def shots(self, name, seed, hole=False):
        d = Path(self.tmp.name) / name
        d.mkdir()
        for i in range(2):
            a = self.scene + np.random.default_rng(seed + i).normal(0, 8, self.scene.shape)
            if hole:
                a[100:150, 200:260] = 0
            Image.fromarray(a.clip(0, 255).astype(np.uint8)).save(d / f'f{95 + i * 10}.png')   # f95 before f105
        return d

    def verdict(self, folder, r):
        runs = [self.shots(f'r{i}', 10 * i) for i in range(3)]
        base = sc.make_baseline([result(log(ms)) for ms in (10.0, 10.1, 10.2)], runs, True)
        refs = [[sc.blocks(p) for p in sc.picture_paths(f)] for f in runs]
        return sc.judge(r, folder, base, refs)

    def test_only_whole_windows_inside_the_range_count(self):
        r = result(log())
        self.assertEqual((r['interval'], r['frames'], r['gpu'], r['bad']), (10.0, 120, 3.0, []))

    def test_same_scene_passes(self):
        self.assertEqual(self.verdict(self.shots('new', 77), result(log(10.1))), ([], []))

    def test_a_block_lit_in_one_run_and_shaded_in_another_is_normal(self):
        lit = np.full((27, 48, 4), 200, np.float32)
        shaded, half = lit / 2, lit.copy()
        half[:, :20] /= 2
        self.assertEqual(sc.odd_blocks(half, [lit, shaded]).sum(), 0)
        self.assertEqual(sc.odd_blocks(half, [lit]).sum(), 27 * 20)

    def test_missing_object_fails_on_pictures(self):
        fails, _ = self.verdict(self.shots('new', 77, hole=True), result(log(10.1)))
        self.assertEqual(len(fails), 1)
        self.assertIn('pictures differ', fails[0])

    def test_a_moving_change_is_not_lasting(self):
        ref = [[sc.blocks(p) for p in sc.picture_paths(self.shots('ref', 5))]]
        d = Path(self.tmp.name) / 'mist'
        d.mkdir()
        for i in range(5):
            a = self.scene.copy()
            a[100:150, 80 * i:80 * i + 80] = 255   # moves on by its own width
            a[200:220, 100:130] = 0                # 6 blocks, always there
            Image.fromarray(a.astype(np.uint8)).save(d / f'f{i}.png')
        counts, lasting = sc.odd_counts(d, ref, True)
        self.assertGreater(min(counts), 40)
        self.assertEqual(lasting, 6)

    def test_nothing_to_compare_is_no_pass(self):
        empty = Path(self.tmp.name) / 'empty'
        empty.mkdir()
        fails, _ = self.verdict(empty, result(log(10.1)))
        self.assertIn('only 0 of 2', fails[0])
        with self.assertRaises(SystemExit):
            sc.make_baseline([result(log())] * 3, [empty] * 3, True)

    def test_slower_run_fails_only_on_a_quiet_machine(self):
        fails, _ = self.verdict(self.shots('new', 77), result(log(11.5)))
        self.assertIn('interval 11.50 ms', fails[0])
        busy = dict(result(log(11.5)), quiet=False)
        refs = [[sc.blocks(p) for p in sc.picture_paths(Path(self.tmp.name) / 'new')]]
        fails, notes = sc.judge(busy, Path(self.tmp.name) / 'new',
                                {'pictures': 2, 'still': True, 'lasting_limit': 9, 'one_limit': 9, 'time': {'interval': {}}}, refs)
        self.assertEqual(fails, [])
        self.assertIn('not judged', notes[-1])

    def test_log_faults(self):
        self.assertIn('draws skipped: 3', result(log(end='validation errors 0, shader failures 0, draws skipped 3'))['bad'])
        self.assertIn('the world was not reached', result('')['bad'])
        self.assertTrue(any('device lost' in b for b in result(log() + '[host] vk: device lost\n')['bad']))


if __name__ == '__main__':
    unittest.main()
