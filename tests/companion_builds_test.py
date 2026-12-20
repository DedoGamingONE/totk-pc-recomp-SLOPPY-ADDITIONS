"""installer/companion Builds tab (builds.py): the checks a fetched build list passes before the tab shows it, the
ten-minute cache, and Send to game writing the code into the install's autobuild folder. No network: the fetch takes
a stand-in opener."""
import base64
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.companion import builds  # noqa: E402

CODE = 'AUTOBUILD1:KLUv/WQ4GQULAKQSQ21iQWN0AAACAwIAw30hPzlNRr8hljg9AKCFPmDJ=='
JPEG = base64.b64encode(b'\xff\xd8\xff\xe0' + bytes(100)).decode()
POST = builds.POST_PREFIX + '1583536949665206272'


def entry(**kw):
    b = {'id': '1583536949665206272', 'title': 'Hover bike', 'author': 'someone', 'parts': 3,
         'summary': 'SpObj_Fan_A_01 ×2, SpObj_Battery', 'game': '1.2.1+', 'zgw': False, 'code': CODE,
         'thumb_jpeg': JPEG, 'post': POST}
    b.update(kw)
    return b


class Opener:
    def __init__(self, doc):
        self.data, self.calls = json.dumps(doc).encode(), 0

    def __call__(self, req, timeout):
        self.calls += 1
        return io.BytesIO(self.data)


class BuildsTest(unittest.TestCase):
    def setUp(self):
        builds._cache.update(at=0.0, list=None)

    def test_good_entry_kept(self):
        out = builds.clean({'format': 1, 'builds': [entry()]})
        self.assertEqual(len(out), 1)
        self.assertEqual(out[0]['code'], CODE)
        self.assertEqual(out[0]['thumb'], JPEG)
        self.assertEqual(out[0]['post'], POST)

    def test_featured_flag(self):
        out = builds.clean({'format': 1, 'builds': [entry(featured=True), entry(featured='yes'), entry()]})
        self.assertEqual([b['featured'] for b in out], [True, False, False])

    def test_bad_entries_dropped_or_trimmed(self):
        out = builds.clean({'format': 1, 'builds': [
            entry(code='AUTOBUILD1:abc!def'), entry(code='hello'), entry(id='12; rm'), 'not a dict',
            entry(thumb_jpeg=base64.b64encode(b'<svg/>').decode(), post='https://evil.example/x',
                  title='A\u202eB' * 60, parts=99)]})
        self.assertEqual(len(out), 1)
        b = out[0]
        self.assertEqual(b['thumb'], '')            # not a JPEG
        self.assertEqual(b['post'], '')             # not this build's Discord post
        self.assertLessEqual(len(b['title']), 80)
        self.assertNotIn('\u202e', b['title'])      # no direction overrides from a title
        self.assertEqual(b['parts'], 0)

    def test_wrong_format_lists_nothing(self):
        self.assertEqual(builds.clean({'format': 2, 'builds': [entry()]}), [])
        self.assertEqual(builds.clean([entry()]), [])

    def test_fetch_caches_ten_minutes(self):
        op, t = Opener({'format': 1, 'builds': [entry()]}), [100.0]
        builds.fetch(opener=op, now=lambda: t[0])
        t[0] += 300
        builds.fetch(opener=op, now=lambda: t[0])
        self.assertEqual(op.calls, 1)
        t[0] += 400
        builds.fetch(opener=op, now=lambda: t[0])
        self.assertEqual(op.calls, 2)
        builds.fetch(force=True, opener=op, now=lambda: t[0])
        self.assertEqual(op.calls, 3)

    def test_fetch_failure_is_unavailable(self):
        def broken(req, timeout):
            raise OSError('offline')
        with self.assertRaises(builds.Unavailable):
            builds.fetch(opener=broken)

    def test_send_writes_code(self):
        builds.fetch(opener=Opener({'format': 1, 'builds': [entry(title='Hover bike / v2')]}))
        with tempfile.TemporaryDirectory() as d:
            path = Path(builds.send(d, '1583536949665206272'))
            self.assertEqual(path.parent, Path(d) / 'autobuild')
            self.assertEqual(path.name, 'Hover_bike__v2-1583536949665206272.txt')
            self.assertEqual(path.read_text(encoding='ascii').strip(), CODE)
            with self.assertRaises(builds.Refused):
                builds.send(d, '999999')


if __name__ == '__main__':
    unittest.main()
