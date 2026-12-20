"""tools/color_looks.py: writes eight LUTs and presets, rewrites its own files and keeps files the player saved over.
Needs numpy (the setup's Python has it). Run: python tests/color_looks_test.py"""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
import color_looks  # noqa: E402


class ColorLooksTest(unittest.TestCase):
    def test_writes_keeps_and_reads(self):
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            color_looks.main(['--dest', str(dest)])
            cubes = sorted((dest / 'color-luts').glob('*.cube'))
            presets = sorted((dest / 'color-presets').glob('*.ini'))
            self.assertEqual(len(cubes), 8)
            self.assertEqual(len(presets), 8)
            # every value line is a triple in 0..1, 33^3 of them; red runs fastest (the second line moves red only)
            rows = [l.split() for l in cubes[0].read_text().splitlines() if l[:1].isdigit()]
            self.assertEqual(len(rows), 33 ** 3)
            self.assertTrue(all(0.0 <= float(v) <= 1.0 for r in rows for v in r))
            # each preset names its own LUT, which exists
            for p in presets:
                # Switching from Lulu must clear its automatic corrections and bloom.
                lines = p.read_text().splitlines()
                for key in ('AUTO_BLACK', 'AUTO_WHITE', 'AUTO_MID', 'BLOOM'):
                    self.assertIn(f'COLOR_{key} = 0', lines)
                self.assertIn('COLOR_CLARITY_LIMIT = 18', lines)
                lut = [l.split('=', 1)[1].strip() for l in p.read_text().splitlines() if l.startswith('COLOR_LUT =')]
                self.assertTrue((dest / 'color-luts' / lut[0]).is_file(), p.name)
            # a preset the player saved over (no marker) is kept; a missing one comes back; --force rewrites all
            mine = dest / 'color-presets' / 'Noir.ini'
            mine.write_text('COLOR_CURVE = agx\n')
            (dest / 'color-presets' / 'Twilight.ini').unlink()
            color_looks.main(['--dest', str(dest)])
            self.assertEqual(mine.read_text(), 'COLOR_CURVE = agx\n')
            self.assertTrue((dest / 'color-presets' / 'Twilight.ini').is_file())
            color_looks.main(['--dest', str(dest), '--force'])
            self.assertTrue(mine.read_text().startswith(color_looks.MARKER))


if __name__ == '__main__':
    unittest.main()
