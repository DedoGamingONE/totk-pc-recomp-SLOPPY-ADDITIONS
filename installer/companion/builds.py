"""The Builds tab's list: the Zonai builds shared in the Discord server's #autobuild-codes. The server's checker bot,
run by the maintainer, publishes every post whose code passed the game's own reader and part check as builds.json in
a GitHub gist, the ones staff tagged Featured first.

The list is fetched over HTTPS, kept for ten minutes, and checked again here: each entry must carry a share code of
the form the game reads, short texts and a small JPEG thumbnail, or it is dropped. Send to game writes the code as a
.txt file into the install's autobuild folder, which the game's Autobuild tab lists (runtime/ui/autobuild_page.cpp);
the game checks it once more when the player adds it.
"""
import base64
import json
import re
import time
import urllib.request
from pathlib import Path

LIST_URL = 'https://gist.githubusercontent.com/EmperorRK/bd6d8dc1b657d625aaa555e5e51c4db1/raw/builds.json'
POST_PREFIX = 'https://discord.com/channels/1581004066295779392/'
TIMEOUT = 20
MAX_LIST = 8 << 20
MAX_THUMB = 96 << 10
CACHE_S = 600
CODE_RE = re.compile(r'AUTOBUILD1:[A-Za-z0-9+/]+={0,2}')
ID_RE = re.compile(r'[0-9]{5,25}')
_cache = {'at': 0.0, 'list': None}


class Unavailable(Exception):
    pass


class Refused(Exception):
    pass


def _agent():
    from .server import version
    return f'TotK-Recomp-Companion/{version()}'


def _text(v, cap):
    v = v if isinstance(v, str) else ''
    v = ''.join(ch for ch in v if ch.isprintable())
    return v[:cap]


def clean(doc):
    """The entries of a fetched builds.json that pass every check, in its order."""
    out = []
    if not isinstance(doc, dict) or doc.get('format') != 1 or not isinstance(doc.get('builds'), list):
        return out
    for b in doc['builds'][:500]:
        if not isinstance(b, dict):
            continue
        code = b.get('code') if isinstance(b.get('code'), str) else ''
        bid = str(b.get('id', ''))
        if not CODE_RE.fullmatch(code) or len(code) > 16384 or not ID_RE.fullmatch(bid):
            continue
        thumb = b.get('thumb_jpeg') if isinstance(b.get('thumb_jpeg'), str) else ''
        try:
            raw = base64.b64decode(thumb, validate=True) if thumb else b''
        except ValueError:
            raw = b''
        if len(raw) > MAX_THUMB or not raw.startswith(b'\xff\xd8\xff'):
            thumb = ''
        post = b.get('post') if isinstance(b.get('post'), str) else ''
        parts = b.get('parts')
        out.append({'id': bid, 'title': _text(b.get('title'), 80) or 'Untitled build', 'author': _text(b.get('author'), 40),
                    'parts': parts if isinstance(parts, int) and 1 <= parts <= 21 else 0,
                    'summary': _text(b.get('summary'), 600), 'game': _text(b.get('game'), 12),
                    'zgw': b.get('zgw') is True, 'featured': b.get('featured') is True, 'code': code, 'thumb': thumb,
                    'post': post if post == POST_PREFIX + bid else ''})
    return out


def fetch(force=False, opener=urllib.request.urlopen, now=time.monotonic):
    if not force and _cache['list'] is not None and now() - _cache['at'] < CACHE_S:
        return _cache['list']
    req = urllib.request.Request(LIST_URL, headers={'User-Agent': _agent(), 'Accept': 'application/json'})
    try:
        with opener(req, timeout=TIMEOUT) as r:
            data = r.read(MAX_LIST + 1)
        if len(data) > MAX_LIST:
            raise ValueError('the list is too large')
        builds = clean(json.loads(data.decode('utf-8')))
    except (OSError, ValueError) as e:
        raise Unavailable(f'the build list did not load ({e})') from None
    _cache.update(at=now(), list=builds)
    return builds


def find(bid):
    for b in _cache['list'] or []:
        if b['id'] == bid:
            return b
    return None


def file_name(build):
    stem = re.sub(r'[^A-Za-z0-9 _-]+', '', build['title']).strip().replace(' ', '_')[:48] or 'build'
    return f'{stem}-{build["id"]}.txt'


def send(install, bid):
    """Writes the build's code into <install>/autobuild (the game's default build files folder). The file's path."""
    b = find(bid)
    if not b:
        raise Refused('that build is not in the list; reload the tab')
    folder = Path(install) / 'autobuild'
    folder.mkdir(exist_ok=True)
    path = folder / file_name(b)
    tmp = path.with_suffix('.tmp')
    tmp.write_text(b['code'] + '\n', encoding='ascii')
    tmp.replace(path)
    return str(path)
