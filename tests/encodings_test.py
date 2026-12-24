"""The encoding tables of recomp/lifter.py and recomp/symexec.py: no word matches two rows by accident, and a few words of
every kind give the C they should. Needs no game files."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'recomp'))
import arm64  # noqa: E402
import ctext  # noqa: E402
import lifter  # noqa: E402
import symexec  # noqa: E402


def overlaps(rows):
    """Pairs of rows that share words, unless the first one is a special case of the second."""
    return [(a[:3], b[:3]) for i, a in enumerate(rows) for b in rows[i + 1:]
            if not (a[1] ^ b[1]) & a[0] & b[0] and a[0] & b[0] != b[0]]


class Tables(unittest.TestCase):
    def test_values_fit_their_masks(self):
        for rows in lifter.ROWS, symexec.INSTRUCTIONS:
            self.assertEqual([hex(row[1]) for row in rows if row[1] & ~row[0]], [])

    def test_rows_do_not_overlap(self):
        self.assertEqual(overlaps(lifter.ROWS), [])
        self.assertEqual(overlaps(symexec.INSTRUCTIONS), [])

    def test_only_the_modified_immediates_are_a_special_case(self):
        rows = lifter.ROWS
        nested = {(a[2], b[2]) for i, a in enumerate(rows) for b in rows[i + 1:] if not (a[1] ^ b[1]) & a[0] & b[0]}
        self.assertEqual(nested, {('modified immediate', 'shift by immediate')})

    def test_find_is_the_first_match(self):
        for row in lifter.ROWS:
            w = row[1] | ~row[0] & 0x01234567
            first = next(r for r in lifter.ROWS if w & r[0] == r[1])
            self.assertIs(lifter.ENCODINGS.find(w), first)


class Bitmasks(unittest.TestCase):
    def test_every_valid_immediate_once(self):
        """The Arm manual counts 5,334 different 64-bit and 1,302 different 32-bit immediates."""
        for width, count in (64, 5334), (32, 1302):
            found = set()
            for v in range(1 << 13):
                try:
                    found.add(arm64.bitmask_immediate(v >> 12, v & 63, v >> 6 & 63, width))
                except arm64.Unsupported:
                    pass
            self.assertEqual(len(found), count)
            self.assertNotIn(0, found)
            self.assertNotIn(arm64.ones(width), found)


class Lift(unittest.TestCase):
    PC = 0x7100001000

    def check(self, word, code):
        self.assertEqual(lifter.lift(word, self.PC).code, code)

    def test_operations(self):
        self.check(0x91004020, 'c->x[0] = (uint64_t)(c->x[1] + 0x10ull);')                      # add x0, x1, #16
        self.check(0x910003FD, 'c->x[29] = (uint64_t)(c->sp + 0x0ull);')                        # mov x29, sp
        self.check(0x7100043F, '(void)(subs32(c, (uint32_t)c->x[1], 0x1ull));')                 # cmp w1, #1
        self.check(0xF8408C41, '{ uint64_t ea = c->x[2] + 8; uint64_t v = LD64(ea); c->x[2] = ea; '
                               'c->x[1] = (uint64_t)(v); }')                                    # ldr x1, [x2, #8]!
        self.check(0x1E222820, 'fp_op_s(c, FOP_ADD, 0, 1, 2);')                                 # fadd s0, s1, s2

    def test_branches(self):
        b, cbz, blr = (lifter.lift(w, self.PC) for w in (0x17FFFFFF, 0xB4000043, 0xD63F0100))
        self.assertEqual((b.kind, b.target), ('b', self.PC - 4))
        self.assertEqual((cbz.kind, cbz.target, cbz.cond), ('bcond', self.PC + 8, 'c->x[3] == 0'))
        self.assertEqual((blr.kind, blr.target), ('blr', 'c->x[8]'))

    def test_missing_ones_are_named(self):
        for word, name in (0x1EE22820, 'FP two sources'), (0x33E425AF, 'unallocated'):
            with self.assertRaisesRegex(arm64.Unsupported, f'^{name} {word:08x}$'):
                lifter.lift(word, self.PC)
        self.assertEqual(lifter.lift(0, self.PC).kind, 'trap')

    def test_slots_say_read_and_write(self):
        text = lifter.lift(0x8B020020, self.PC).text   # add x0, x1, x2
        self.assertEqual([ord(slot) for slot in ctext.SLOT.findall(text)], [ctext.WRITE, ctext.READ + 1, ctext.READ + 2])


if __name__ == '__main__':
    unittest.main()
