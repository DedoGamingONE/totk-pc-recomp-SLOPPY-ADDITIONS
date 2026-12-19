"""The ZGW wiki tab: the wiki pages of the player's own ZGW app, copied out of it and served to the companion window.

The ZGW app is an Electron program whose app.asar holds a static site; its dist/wiki/ folder is the mod's wiki. Nothing
of it ships with the companion: the player picks their copy of the app, and unpack() copies the wiki pages, the
scripts and styles they load and the pictures they show into the companion's data folder. The tab appears once that
copy exists (see web/page-wiki.js).

What the player can pick:
- the portable or setup .exe: an NSIS program that stores the app as one 7-Zip archive (app-64.7z); find_7z()
  finds it by its signature header and checks the header's CRC, and the system's tar.exe (libarchive) unpacks
  resources/app.asar out of it, as the Mods page does for .7z mods;
- that app-64.7z itself, an installed app's resources/app.asar, or the folder of an installed app.

The pages link everything from the site root (/wiki/..., /assets/..., /_astro/...), so server._static serves those
three folders and the few root files from the copy (serve_path). The copy is changed in three ways (_rewrite):
links to the app's other pages (home, map, gallery, settings) lead back to the wiki, a link to a chest on the app's
map (/map/?layer=sky&chest=<hash>) opens the companion's Compendium tab at that chest (page-map.js reads the old map's
arguments), the app's own top menu is hidden, and links to other websites open in a new window instead of the tab.

A link to another website opens in the player's default browser rather than in a window of the companion's own
browser profile: every page is served with LINK_SCRIPT (page_bytes), which hands such a click to the companion window
(web/page-wiki.js); the window calls /api/zgwwiki/open, which opens only addresses the copy's pages link to
(is_wiki_link). The script is added when a page is served, so copies made by an older companion get it too.
"""
import json
import mmap
import os
import re
import shutil
import struct
import subprocess
import time
import zlib
from pathlib import Path

from . import mods

FOLDER = 'zgw-wiki'
MANIFEST = 'zgw-wiki.json'
SIG_7Z = b"7z\xbc\xaf\x27\x1c"
ROOT_FILES = ('wiki-search-index.json', 'favicon.ico', 'favicon-32x32.png', 'apple-touch-icon.png')
SERVED_DIRS = ('wiki', 'assets', '_astro')
MAX_FILE = 64 << 20          # one file of the copy
MAX_TOTAL = 512 << 20        # the whole copy; the 1.0.8 wiki is about 10 MB
ASSET_REF = re.compile(rb'/assets/[A-Za-z0-9._~%/-]+')
OTHER_PAGES = re.compile(r'href="/(?:|map/|gallery/|settings/)"')
MAP_LINK = re.compile(r'<a href="/map/\?([^"]*)"')
EXTERNAL_A = re.compile(r'<a (?![^>]*\btarget=)([^>]*\bhref="https?://[^"]*")')
HIDE_MENU = '<style>.site-nav{display:none!important}</style>'
# In the companion's frame, a click (or middle click) on a link to another website goes to the window as a message:
# the frame has no token to call the companion itself. Outside a frame the links work as the app made them.
LINK_SCRIPT = ('<script>(()=>{if(parent===window)return;const go=e=>{if(e.type==="auxclick"&&e.button!==1)return;'
               'const a=e.target.closest&&e.target.closest("a[href]");'
               'if(!a||!/^https?:$/.test(a.protocol)||a.host===location.host)return;'
               'e.preventDefault();parent.postMessage({zgwWikiOpen:a.href},"*");};'
               'addEventListener("click",go,true);addEventListener("auxclick",go,true);})();</script>')
WEB_HREF = re.compile(r'\bhref="(https?://[^"]*)"')

CTYPES = {'.html': 'text/html; charset=utf-8', '.css': 'text/css; charset=utf-8',
          '.js': 'text/javascript; charset=utf-8', '.json': 'application/json; charset=utf-8',
          '.svg': 'image/svg+xml; charset=utf-8', '.png': 'image/png', '.jpg': 'image/jpeg', '.jpeg': 'image/jpeg',
          '.webp': 'image/webp', '.avif': 'image/avif', '.gif': 'image/gif', '.ico': 'image/x-icon',
          '.woff': 'font/woff', '.woff2': 'font/woff2', '.ttf': 'font/ttf', '.otf': 'font/otf',
          '.mp4': 'video/mp4', '.webm': 'video/webm'}


class Refused(mods.Refused):
    """The picked file is not a ZGW app with a wiki, or the copy could not be made; the message says which."""


# ---- reading the app

def find_7z(path):
    """(offset, length) of the 7-Zip archive inside an NSIS .exe, or None.

    A 7-Zip file starts with a 32-byte header: the signature, two version bytes, the CRC32 of the next 20 bytes, and
    the offset and size of the archive's closing header. A signature whose CRC matches and whose archive fits in the
    file is the archive; the largest such one is the app (an installer can carry small ones of its own)."""
    best = None
    with open(path, 'rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        size = len(m)
        i = m.find(SIG_7Z)
        while i != -1:
            head = m[i:i + 32]
            if len(head) == 32 and struct.unpack('<I', head[8:12])[0] == zlib.crc32(head[12:32]):
                off, n = struct.unpack('<QQ', head[12:28])
                length = 32 + off + n
                if i + length <= size and (best is None or length > best[1]):
                    best = (i, length)
            i = m.find(SIG_7Z, i + 1)
    return best


def _copy_range(src, offset, length, dest):
    with open(src, 'rb') as f, open(dest, 'wb') as out:
        f.seek(offset)
        left = length
        while left:
            b = f.read(min(left, 8 << 20))
            if not b:
                raise Refused('the app file ends early; it may be damaged')
            out.write(b)
            left -= len(b)


def _asar_from_7z(archive, work):
    tar = mods.system_tar()
    if not tar:
        raise Refused('reading the ZGW app needs tar.exe (Windows 10 1803 or later) or bsdtar')
    r = subprocess.run([tar, '-xf', str(archive), '-C', str(work), 'resources/app.asar'], capture_output=True,
                       text=True, timeout=1800, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    asar = work / 'resources' / 'app.asar'
    if r.returncode or not asar.is_file() or asar.is_symlink():
        raise Refused('this archive holds no ZGW app (resources/app.asar)')
    return asar


def locate_asar(picked, work):
    """The app.asar of what the player picked, unpacked into work when it sits inside an .exe or .7z."""
    p = Path(picked)
    if p.is_dir():
        for cand in (p / 'resources' / 'app.asar', p / 'app.asar'):
            if cand.is_file():
                return cand
        raise Refused('this folder holds no ZGW app (resources/app.asar)')
    if not p.is_file():
        raise Refused('the file is gone')
    with open(p, 'rb') as f:
        head = f.read(16)
    if head[:6] == SIG_7Z:
        return _asar_from_7z(p, work)
    if head[:2] == b'MZ':
        found = find_7z(p)
        if not found:
            raise Refused('this program holds no ZGW app: pick the ZGW portable or setup .exe')
        archive = work / 'app.7z'
        _copy_range(p, *found, archive)
        asar = _asar_from_7z(archive, work)
        archive.unlink()
        return asar
    if len(head) == 16 and struct.unpack('<I', head[:4])[0] == 4:
        return p
    raise Refused('pick the ZGW app: its .exe, its app.asar or its folder')


class Asar:
    """Read-only access to an Electron archive: a JSON header of nested {"files": {...}} entries, then the files'
    bytes at base + offset. Files Electron keeps outside the archive ("unpacked") and links are left out."""

    def __init__(self, path):
        self.f = open(path, 'rb')
        head = self.f.read(16)
        if len(head) < 16:
            raise Refused('the app.asar is empty')
        pickle_size, json_size = struct.unpack('<I', head[4:8])[0], struct.unpack('<I', head[12:16])[0]
        if json_size > 256 << 20:
            raise Refused('the app.asar header is too large')
        try:
            self.header = json.loads(self.f.read(json_size))
        except ValueError:
            raise Refused('the app.asar header cannot be read')
        self.base = 8 + pickle_size
        self.files = {}
        self._walk(self.header, '')

    def _walk(self, node, prefix):
        for name, entry in (node.get('files') or {}).items():
            if not name or name in ('.', '..') or '/' in name or '\\' in name or ':' in name:
                continue
            path = prefix + name
            if 'files' in entry:
                self._walk(entry, path + '/')
            elif 'offset' in entry and not entry.get('unpacked') and 'link' not in entry:
                self.files[path] = (int(entry['offset']), int(entry['size']))

    def read(self, path):
        off, size = self.files[path]
        if size > MAX_FILE:
            raise Refused(f'{path} is too large')
        self.f.seek(self.base + off)
        data = self.f.read(size)
        if len(data) != size:
            raise Refused('the app.asar ends early; it may be damaged')
        return data

    def close(self):
        self.f.close()


def _rewrite(html):
    html = OTHER_PAGES.sub('href="/wiki/"', html)
    html = MAP_LINK.sub(r'<a target="_top" href="/#/map?\1"', html)
    html = EXTERNAL_A.sub(r'<a target="_blank" rel="noopener noreferrer" \1', html)
    return html.replace('</head>', HIDE_MENU + '</head>', 1)


def _wanted(asar):
    """The copy's files (archive path under dist/ -> bytes): the wiki pages and root files, the scripts and styles,
    then every /assets/ file they name."""
    names = [n for n in asar.files if n.startswith(('dist/wiki/', 'dist/_astro/'))]
    names += ['dist/' + n for n in ROOT_FILES if 'dist/' + n in asar.files]
    if 'dist/wiki/index.html' not in asar.files:
        raise Refused('this app has no wiki (dist/wiki/index.html); pick ZGW 1.0.8 or later')
    out, total = {}, 0
    queue = list(names)
    while queue:
        name = queue.pop()
        if name in out:
            continue
        data = asar.read(name)
        total += len(data)
        if total > MAX_TOTAL:
            raise Refused('the wiki is larger than expected; not copied')
        out[name] = data
        if name.endswith(('.html', '.css', '.js', '.json')):
            for ref in set(ASSET_REF.findall(data)):
                cand = 'dist' + ref.decode('ascii', 'replace').split('?')[0]
                if cand in asar.files and cand not in out:
                    queue.append(cand)
    return out


def _app_version(asar):
    try:
        meta = json.loads(asar.read('package.json'))
        return str(meta.get('version') or '') or None
    except (KeyError, ValueError, Refused):
        return None


def unpack(state, picked, progress=lambda done, total: None):
    """Copy the wiki out of the picked ZGW app into state/zgw-wiki, replacing an earlier copy only when this one is
    complete. Returns the status() of the new copy."""
    state = Path(state)
    state.mkdir(parents=True, exist_ok=True)
    work = state / (FOLDER + '.work')
    new, old, live = state / (FOLDER + '.new'), state / (FOLDER + '.old'), state / FOLDER
    for d in (work, new, old):
        shutil.rmtree(d, ignore_errors=True)
    work.mkdir()
    try:
        progress(0, 3)
        asar = Asar(locate_asar(picked, work))
        try:
            progress(1, 3)
            files = _wanted(asar)
            version = _app_version(asar)
        finally:
            asar.close()
        progress(2, 3)
        for name, data in files.items():
            rel = name[len('dist/'):]
            if rel.endswith('.html'):
                data = _rewrite(data.decode('utf-8', 'replace')).encode('utf-8')
            target = new / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
        pages = sum(1 for n in files if n.startswith('dist/wiki/') and n.endswith('/index.html'))
        meta = {'version': version, 'pages': pages, 'files': len(files), 'bytes': sum(map(len, files.values())),
                'unpacked': time.strftime('%Y-%m-%d %H:%M')}
        (new / MANIFEST).write_text(json.dumps(meta, indent=1), encoding='utf-8')
        if live.exists():
            live.rename(old)
        new.rename(live)
        shutil.rmtree(old, ignore_errors=True)
        progress(3, 3)
        return status(state)
    finally:
        shutil.rmtree(work, ignore_errors=True)
        shutil.rmtree(new, ignore_errors=True)


def status(state):
    """{ready: False} without a copy, else the copy's manifest with ready: True."""
    try:
        meta = json.loads((Path(state) / FOLDER / MANIFEST).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return {'ready': False}
    return {'ready': (Path(state) / FOLDER / 'wiki' / 'index.html').is_file(), **meta}


def remove(state):
    shutil.rmtree(Path(state) / FOLDER, ignore_errors=True)
    return status(state)


def serve_path(state, url_path):
    """The copy's file for a request path, or None when the path is not the wiki's or the file is missing."""
    base = (Path(state) / FOLDER).resolve()
    target = (base / url_path.lstrip('/')).resolve()
    if base not in target.parents:
        return None
    rel = target.relative_to(base).parts   # checked after resolving, so /wiki/../ cannot reach the manifest
    if not (rel[0] in SERVED_DIRS or (len(rel) == 1 and rel[0] in ROOT_FILES)):
        return None
    if target.is_dir():
        target = target / 'index.html'
    return target if target.is_file() else None


def page_bytes(path):
    """A served file's bytes; pages get LINK_SCRIPT before </head>."""
    data = Path(path).read_bytes()
    if Path(path).suffix.lower() == '.html':
        data = data.replace(b'</head>', LINK_SCRIPT.encode() + b'</head>', 1)
    return data


_links = {}   # state folder -> (manifest mtime, the copy's web addresses)


def _same(url):
    from urllib.parse import unquote
    return unquote(url).rstrip('/')


def is_wiki_link(state, url):
    """True when url is a web address one of the copy's pages links to: /api/zgwwiki/open opens nothing else."""
    if not isinstance(url, str) or not url.startswith(('http://', 'https://')):
        return False
    base = Path(state) / FOLDER
    try:
        stamp = (base / MANIFEST).stat().st_mtime_ns
    except OSError:
        return False
    cached = _links.get(str(base))
    if not cached or cached[0] != stamp:
        import html
        found = set()
        for page in (base / 'wiki').rglob('*.html'):
            try:
                text = page.read_text(encoding='utf-8', errors='replace')
            except OSError:
                continue
            found.update(_same(html.unescape(h)) for h in WEB_HREF.findall(text))
        cached = _links[str(base)] = (stamp, found)
    return _same(url) in cached[1]


def content_type(path):
    return CTYPES.get(Path(path).suffix.lower(), 'application/octet-stream')
