"""The fine skin marks of the material layer: runtime/vk_matlayer.h and .c write them, runtime/shaders/material.glsl reads
them and tools/zgw_matmaps.py draws the map they come from. Checks that the three hold the same numbers, and that each
mark reads back as the kind and roughness it was made from. Run with python tests/matl_fine_skin_check.py."""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER = (ROOT / 'runtime/vk_matlayer.h').read_text(encoding='utf-8')
LAYER = (ROOT / 'runtime/vk_matlayer.c').read_text(encoding='utf-8')
GLSL = (ROOT / 'runtime/shaders/material.glsl').read_text(encoding='utf-8')
MAPS = (ROOT / 'tools/zgw_matmaps.py').read_text(encoding='utf-8')
FIRST, LEVELS = (int(re.search(rf'{n} = (\d+)', HEADER)[1]) for n in ('VK_MATL_FINE_SKIN', 'VK_MATL_FINE_LEVELS'))
KINDS = int(re.search(r'VK_MATL_KIND_COUNT = (\d+)', HEADER)[1])
MATT, GLOSSY = map(float, re.search(r'fine \? mix\(([\d.]+), ([\d.]+), float\(\(mark - \d+\) % \d+\) / [\d.]+\)', GLSL).groups())


def encode(kind, green):   # map_spirv
    return round(kind * LEVELS + (FIRST - 6 * LEVELS) + round(green * (LEVELS - 1)))


class FineSkin(unittest.TestCase):
    def test_marks_are_clear_of_the_kinds_and_fit_a_byte(self):
        self.assertGreaterEqual(FIRST, KINDS << 3)
        self.assertLessEqual(FIRST + 2 * LEVELS, 256)

    def test_the_shader_reads_the_header_s_range(self):
        self.assertIn(f'mark >= {FIRST} && mark < {FIRST + 2 * LEVELS}', GLSL)
        self.assertIn(f'6 + (mark - {FIRST}) / {LEVELS} : mark >> 3', GLSL)
        self.assertIn(f'float((mark - {FIRST}) % {LEVELS}) / {LEVELS - 1}.0)', GLSL)

    def test_marks_read_back(self):
        step = (MATT - GLOSSY) / (LEVELS - 1)
        self.assertLess(step, 0.01)   # a step of the highlight that does not show as a line
        for kind in (6, 7):
            for i in range(256):
                mark = encode(kind, i / 255)
                self.assertEqual(6 + (mark - FIRST) // LEVELS, kind)
                rough = MATT + (GLOSSY - MATT) * ((mark - FIRST) % LEVELS) / (LEVELS - 1)
                self.assertAlmostEqual(rough, MATT + (GLOSSY - MATT) * i / 255, delta=step / 2 + 1e-9)

    def test_the_maps_use_the_same_roughness_range(self):
        for text in (LAYER, MAPS):
            m = re.search(r'\(([\d.]+)f? - rough\) / ([\d.]+)', text)
            self.assertIsNotNone(m)
            self.assertAlmostEqual(float(m[1]), MATT)
            self.assertAlmostEqual(float(m[2]), MATT - GLOSSY)


if __name__ == '__main__':
    unittest.main()
