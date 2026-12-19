"""installer/companion ZGW wiki tab (zgw_wiki.py, api_wiki.py) on a synthetic app: reading an Electron archive, finding
the 7-Zip archive inside an NSIS-style .exe (the system's libarchive tar writes and reads it), what the copy keeps and
how its pages are changed, serving the copy (headers, paths outside it), the calls, and a failed copy leaving the old
one in place. No ZGW file is used.

Run: python tests/companion_wiki_test.py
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
from installer.companion import mods, server, zgw_wiki  # noqa: E402
from tests.companion_test import request  # noqa: E402

PAGE = ('<!DOCTYPE html><html><head><link rel="stylesheet" href="/_astro/site.css"></head><body>'
        '<a class="site-header-logo" href="/">home</a><nav class="site-nav"><a href="/map/">Map</a>'
        '<a href="/gallery/">Gallery</a><a href="/settings/">Settings</a></nav>'
        '<img src="/assets/wiki/a.webp"><a href="/map/?layer=sky&amp;chest=0ac7bff22b5629c0">Map</a>'
        '<a href="https://example.org/guide">Guide</a><a target="_self" href="https://example.org/x">kept</a>'
        '<script type="module" src="/_astro/page.js"></script></body></html>')


def asar(files, unpacked=(), bad=()):
    """An Electron archive of files (path -> bytes); unpacked names are listed as kept outside, bad names are unsafe."""
    tree, blob = {'files': {}}, b''
    for path, data in files.items():
        node = tree
        *dirs, name = path.split('/')
        for d in dirs:
            node = node['files'].setdefault(d, {'files': {}})
        node['files'][name] = {'size': len(data), 'offset': str(len(blob))}
        blob += data
    for path in unpacked:
        tree['files'].setdefault('dist', {'files': {}})['files'][path] = {'size': 1, 'unpacked': True}
    for name in bad:
        tree['files'][name] = {'size': 4, 'offset': '0'}
    s = json.dumps(tree).encode()
    pad = (-len(s)) % 4
    pickle = struct.pack('<II', 4 + len(s) + pad, len(s)) + s + b'\0' * pad
    return struct.pack('<II', 4, len(pickle)) + pickle + blob


APP = {
    'package.json': json.dumps({'name': 'site', 'version': '9.9.9'}).encode(),
    'dist/index.html': b'<html>app home</html>',
    'dist/wiki/index.html': PAGE.encode(),
    'dist/wiki/gameplay/food/index.html': PAGE.encode(),
    'dist/wiki-search-index.json': b'[{"slug":"gameplay/food","img":"/assets/wiki/b.png"}]',
    'dist/favicon.ico': b'ico',
    'dist/_astro/site.css': b'body{background:url(/assets/bg/c.webp)}',
    'dist/_astro/page.js': b'fetch(`/wiki-search-index.json`)',
    'dist/assets/wiki/a.webp': b'A', 'dist/assets/wiki/b.png': b'B', 'dist/assets/bg/c.webp': b'C',
    'dist/assets/gallery/big.webp': b'G' * 1000,
    'dist/map-app/index.html': b'map',
}


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.t = Path(self.tmp.name)
        self.state = self.t / 'state'
        self.app_asar = self.t / 'app.asar'
        self.app_asar.write_bytes(asar(APP, unpacked=('native.node',), bad=('..',)))

    def tearDown(self):
        self.tmp.cleanup()


class ReadTest(Base):
    def test_asar_lists_files_and_skips_unsafe(self):
        a = zgw_wiki.Asar(self.app_asar)
        try:
            self.assertEqual(a.read('dist/wiki/index.html'), PAGE.encode())
            self.assertNotIn('dist/native.node', a.files)
            self.assertFalse(any(n.startswith('..') for n in a.files))
        finally:
            a.close()

    def test_copy_keeps_the_wiki_and_what_it_names(self):
        st = zgw_wiki.unpack(self.state, self.app_asar)
        self.assertEqual((st['ready'], st['version'], st['pages']), (True, '9.9.9', 2))
        live = self.state / zgw_wiki.FOLDER
        kept = sorted(p.relative_to(live).as_posix() for p in live.rglob('*') if p.is_file())
        self.assertEqual(kept, ['_astro/page.js', '_astro/site.css', 'assets/bg/c.webp', 'assets/wiki/a.webp',
                                'assets/wiki/b.png', 'favicon.ico', 'wiki-search-index.json', 'wiki/gameplay/food/index.html',
                                'wiki/index.html', zgw_wiki.MANIFEST])
        self.assertEqual([p.name for p in self.state.iterdir()], [zgw_wiki.FOLDER], 'work folders are removed')

    def test_pages_are_changed_for_the_tab(self):
        zgw_wiki.unpack(self.state, self.app_asar)
        html = (self.state / zgw_wiki.FOLDER / 'wiki' / 'index.html').read_text(encoding='utf-8')
        for gone in ('href="/"', 'href="/map/"', 'href="/gallery/"', 'href="/settings/"', 'href="/map/?'):
            self.assertNotIn(gone, html)
        self.assertEqual(html.count('href="/wiki/"'), 4)
        self.assertIn('<a target="_top" href="/#/map?layer=sky&amp;chest=0ac7bff22b5629c0"', html)
        self.assertIn('<a target="_blank" rel="noopener noreferrer" href="https://example.org/guide"', html)
        self.assertIn('<a target="_self" href="https://example.org/x"', html)
        self.assertIn(zgw_wiki.HIDE_MENU + '</head>', html)

    def test_folder_of_an_installed_app(self):
        inst = self.t / 'installed'
        (inst / 'resources').mkdir(parents=True)
        shutil.copy(self.app_asar, inst / 'resources' / 'app.asar')
        self.assertTrue(zgw_wiki.unpack(self.state, inst)['ready'])

    def test_refuses_what_is_not_the_app(self):
        other = self.t / 'notes.txt'
        other.write_text('hello')
        with self.assertRaises(zgw_wiki.Refused):
            zgw_wiki.unpack(self.state, other)
        no_wiki = self.t / 'nowiki.asar'
        no_wiki.write_bytes(asar({'dist/index.html': b'x'}))
        with self.assertRaisesRegex(zgw_wiki.Refused, 'no wiki'):
            zgw_wiki.unpack(self.state, no_wiki)
        exe = self.t / 'tool.exe'
        exe.write_bytes(b'MZ' + b'\0' * 200)
        with self.assertRaisesRegex(zgw_wiki.Refused, 'holds no ZGW app'):
            zgw_wiki.unpack(self.state, exe)
        self.assertFalse(zgw_wiki.status(self.state)['ready'])

    def test_failed_copy_keeps_the_old_one(self):
        zgw_wiki.unpack(self.state, self.app_asar)
        bad = self.t / 'bad.asar'
        bad.write_bytes(asar({'dist/wiki/index.html': b'x' * 10})[:-5])   # the last file ends early
        with self.assertRaises(zgw_wiki.Refused):
            zgw_wiki.unpack(self.state, bad)
        self.assertEqual(zgw_wiki.status(self.state)['version'], '9.9.9')
        self.assertEqual(sorted(p.name for p in self.state.iterdir()), [zgw_wiki.FOLDER])


@unittest.skipUnless(mods.system_tar(), 'needs tar.exe or bsdtar')
class ExeTest(Base):
    def seven_zip(self):
        src = self.t / 'pack'
        (src / 'resources').mkdir(parents=True)
        shutil.copy(self.app_asar, src / 'resources' / 'app.asar')
        out = self.t / 'app-64.7z'
        r = subprocess.run([mods.system_tar(), '--format', '7zip', '-cf', str(out), '-C', str(src), 'resources'],
                           capture_output=True)
        if r.returncode or not out.is_file():
            self.skipTest('this tar cannot write 7-Zip archives')
        return out.read_bytes()

    def test_exe_with_the_app_inside(self):
        z = self.seven_zip()
        decoy = zgw_wiki.SIG_7Z + b'\0' * 26   # a signature whose CRC does not match
        exe = self.t / 'setup.exe'
        exe.write_bytes(b'MZ' + os.urandom(3000) + decoy + struct.pack('<I', len(z)) + z + os.urandom(500))
        off, length = zgw_wiki.find_7z(exe)
        self.assertEqual((off, length), (2 + 3000 + len(decoy) + 4, len(z)))
        self.assertEqual(zgw_wiki.unpack(self.state, exe)['pages'], 2)
        self.assertEqual(sorted(p.name for p in self.state.iterdir()), [zgw_wiki.FOLDER])

    def test_the_7z_itself(self):
        z = self.t / 'picked.7z'
        z.write_bytes(self.seven_zip())
        self.assertTrue(zgw_wiki.unpack(self.state, z)['ready'])


class ServeTest(Base):
    def setUp(self):
        super().setUp()
        self.app = server.App(self.state, idle_exit=0.3, first_window=0.5)
        self.app.serve()
        threading.Thread(target=self.app.httpd.serve_forever, kwargs={'poll_interval': 0.05}, daemon=True).start()

    def tearDown(self):
        self.app.httpd.shutdown()
        self.app.httpd.server_close()
        super().tearDown()

    def get(self, path):
        import http.client
        conn = http.client.HTTPConnection('127.0.0.1', self.app.port, timeout=5)
        conn.request('GET', path, headers={'Host': f'127.0.0.1:{self.app.port}'})
        r = conn.getresponse()
        body, headers = r.read(), dict(r.getheaders())
        conn.close()
        return r.status, headers, body

    def wait_job(self, jid):
        for _ in range(200):
            st, job = request(self.app, 'GET', f'/api/jobs?id={jid}', self.app.token)
            if job['state'] != 'running':
                return job
            time.sleep(0.05)
        self.fail('job did not end')

    def test_calls_and_serving(self):
        tok = self.app.token
        self.assertEqual(self.get('/wiki/')[0], 404, 'nothing before a copy exists')
        self.assertEqual(request(self.app, 'GET', '/api/zgwwiki', tok), (200, {'ready': False}))
        self.assertEqual(request(self.app, 'POST', '/api/zgwwiki/add', tok, {'path': str(self.t / 'gone.exe')})[0], 409)
        st, ans = request(self.app, 'POST', '/api/zgwwiki/add', tok, {'path': str(self.app_asar)})
        job = self.wait_job(ans['job'])
        self.assertEqual((job['state'], job['result']['pages']), ('done', 2))
        self.assertTrue(request(self.app, 'GET', '/api/zgwwiki', tok)[1]['ready'])

        st, headers, body = self.get('/wiki/gameplay/food/')
        self.assertEqual((st, headers['Content-Type']), (200, 'text/html; charset=utf-8'))
        self.assertEqual(headers['Access-Control-Allow-Origin'], '*')
        csp = headers['Content-Security-Policy']
        self.assertIn("connect-src 'self'", csp)
        self.assertIn(f'frame-ancestors http://127.0.0.1:{self.app.port}', csp)
        self.assertEqual(self.get('/wiki/gameplay/food')[0], 200)
        self.assertEqual(self.get('/assets/bg/c.webp')[1]['Content-Type'], 'image/webp')
        self.assertEqual(self.get('/wiki-search-index.json')[0], 200)
        for missing in ('/map/', '/assets/gallery/big.webp', '/wiki/../zgw-wiki.json', '/wiki/%2e%2e/zgw-wiki.json',
                        '/assets/..%5c..%5cstate.json', '/zgw-wiki.json', '/wiki/nothing/'):
            self.assertEqual(self.get(missing)[0], 404, missing)
        self.assertEqual(self.get('/app.js')[0], 200, 'the window\'s own files still come first')

        st, ans = request(self.app, 'POST', '/api/zgwwiki/add', tok, {'path': __file__})
        self.assertEqual(self.wait_job(ans['job'])['state'], 'failed')
        self.assertTrue(request(self.app, 'GET', '/api/zgwwiki', tok)[1]['ready'], 'a failed copy keeps the old one')

        self.assertIn(zgw_wiki.LINK_SCRIPT.encode() + b'</head>', body, 'pages hand web links to the window')
        self.assertNotIn(b'zgwWikiOpen', self.get('/assets/bg/c.webp')[2])

        from installer.companion import api_wiki
        opened = []
        real_open = api_wiki.webbrowser.open
        api_wiki.webbrowser.open = opened.append
        try:
            for url in ('https://example.org/guide', 'https://example.org/x', 'https://example.org/guide/'):
                self.assertEqual(request(self.app, 'POST', '/api/zgwwiki/open', tok, {'url': url})[0], 200, url)
            for url in ('https://example.org/other', 'file:///C:/Windows/notepad.exe', 'calc', None,
                        f'http://127.0.0.1:{self.app.port}/wiki/'):
                self.assertEqual(request(self.app, 'POST', '/api/zgwwiki/open', tok, {'url': url})[0], 400, url)
            self.assertEqual(request(self.app, 'POST', '/api/zgwwiki/open', 'wrong', {'url': 'https://example.org/guide'})[0], 403)
        finally:
            api_wiki.webbrowser.open = real_open
        self.assertEqual(opened, ['https://example.org/guide', 'https://example.org/x', 'https://example.org/guide/'])

        self.assertEqual(request(self.app, 'POST', '/api/zgwwiki/remove', tok, {})[1], {'ready': False})
        self.assertEqual(request(self.app, 'POST', '/api/zgwwiki/open', tok, {'url': 'https://example.org/guide'})[0], 400)
        self.assertEqual(self.get('/wiki/')[0], 404)

    def test_wiki_is_a_page(self):
        self.assertIn('wiki', server.PAGES)
        st, body = request(self.app, 'GET', '/')
        self.assertIn(b'page-wiki.js', body)


if __name__ == '__main__':
    unittest.main()
