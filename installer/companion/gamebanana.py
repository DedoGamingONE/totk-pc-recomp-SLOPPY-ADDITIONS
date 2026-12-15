"""GameBanana's public API (apiv11, no account, no key) for the Mods page: the TotK mod feed, a search, one mod's
files, and a download that is checked against the size and MD5 GameBanana lists. Only files GameBanana's own scan
marks clean are downloaded. All network code of the port is here, in the companion: totk.exe has none.
"""
import hashlib
import json
import re
import urllib.parse
import urllib.request
from pathlib import Path

API = 'https://gamebanana.com/apiv11'
GAME = 7617   # The Legend of Zelda: Tears of the Kingdom on GameBanana
SORTS = ('default', 'new', 'updated')
TIMEOUT = 20
MAX_FILE = 16 << 30


class Unavailable(Exception):
    pass


def _agent():
    from .server import version
    return f'TotK-Recomp-Companion/{version()}'


def _get(path, params=None, opener=urllib.request.urlopen):
    url = f'{API}/{path}' + ('?' + urllib.parse.urlencode(params) if params else '')
    req = urllib.request.Request(url, headers={'User-Agent': _agent(), 'Accept': 'application/json'})
    try:
        with opener(req, timeout=TIMEOUT) as r:
            return json.loads(r.read(8 << 20).decode('utf-8'))
    except (OSError, ValueError) as e:
        raise Unavailable(f'GameBanana did not answer ({e})') from None


def _image(rec, size='220'):
    for img in ((rec.get('_aPreviewMedia') or {}).get('_aImages') or []):
        f = img.get(f'_sFile{size}') or img.get('_sFile100') or img.get('_sFile')
        base = img.get('_sBaseUrl', '')
        if f and base.startswith('https://images.gamebanana.com/'):
            return f'{base}/{f}'
    return None


def _card(rec):
    return {'id': rec.get('_idRow'), 'name': rec.get('_sName', ''),
            'url': f'https://gamebanana.com/mods/{int(rec.get("_idRow", 0))}',
            'image': _image(rec), 'by': (rec.get('_aSubmitter') or {}).get('_sName', ''),
            'updated': rec.get('_tsDateModified') or rec.get('_tsDateAdded'),
            'likes': rec.get('_nLikeCount'), 'category': (rec.get('_aRootCategory') or {}).get('_sName', '')}


def feed(page=1, sort='default', query='', opener=urllib.request.urlopen):
    page = max(1, min(int(page), 500))
    if query:
        d = _get('Util/Search/Results', {'_sModelName': 'Mod', '_sOrder': 'best_match', '_idGameRow': GAME,
                                          '_sSearchString': query[:100], '_nPage': page}, opener)
    else:
        d = _get(f'Game/{GAME}/Subfeed', {'_nPage': page, '_sSort': sort if sort in SORTS else 'default',
                                           '_csvModelInclusions': 'Mod'}, opener)
    meta = d.get('_aMetadata') or {}
    return {'mods': [_card(r) for r in d.get('_aRecords') or [] if r.get('_sModelName', 'Mod') == 'Mod'],
            'complete': bool(meta.get('_bIsComplete')), 'count': meta.get('_nRecordCount')}


def _plain(html, cap=600):
    text = re.sub(r'<br\s*/?>|</p>|</li>', '\n', html or '', flags=re.I)
    text = re.sub(r'<[^>]+>', '', text)
    text = re.sub(r'&nbsp;', ' ', text)
    text = re.sub(r'&amp;', '&', re.sub(r'&lt;', '<', re.sub(r'&gt;', '>', text)))
    text = re.sub(r'\n\s*\n+', '\n', text).strip()
    return text[:cap] + ('…' if len(text) > cap else '')


def mod(mod_id, opener=urllib.request.urlopen):
    mod_id = int(mod_id)
    d = _get(f'Mod/{mod_id}', {'_csvProperties': '_sName,_aFiles,_sText,_aSubmitter,_aPreviewMedia,_tsDateModified,'
                                                  '_nLikeCount,_aGame'}, opener)
    if (d.get('_aGame') or {}).get('_idRow') != GAME:
        raise Unavailable('this GameBanana item is not a TotK mod')
    files = []
    for f in d.get('_aFiles') or []:
        clean = f.get('_sAvResult') == 'clean' and f.get('_sAnalysisResult') == 'ok'
        name = f.get('_sFile', '')
        files.append({'id': f.get('_idRow'), 'file': name, 'size': f.get('_nFilesize'),
                      'version': f.get('_sVersion', ''), 'description': f.get('_sDescription', ''),
                      'md5': f.get('_sMd5Checksum', ''), 'clean': clean,
                      'kind_ok': name.lower().endswith(('.zip', '.7z', '.rar', '.tkcl')),
                      'archived': bool(f.get('_bIsArchived'))})
    card = _card(dict(d, _idRow=mod_id))
    card.update(files=files, text=_plain(d.get('_sText')))
    return card


def download(mod_info, file_id, dest_dir, progress=lambda done, total: None, opener=urllib.request.urlopen):
    """Download one listed file of mod_info into dest_dir; refuse what is not scanned clean or does not match."""
    f = next((x for x in mod_info['files'] if x['id'] == file_id), None)
    if not f:
        raise Unavailable('no such file on this mod')
    if not f['clean']:
        raise Unavailable('GameBanana has not scanned this file as clean; open the mod page instead')
    if not f['kind_ok']:
        raise Unavailable('not an archive the companion can install (.zip, .7z, .rar or .tkcl)')
    if not re.fullmatch('[a-fA-F0-9]{32}', f['md5'] or ''):
        raise Unavailable('GameBanana did not supply a valid checksum')
    if not f['size'] or f['size'] > MAX_FILE:
        raise Unavailable('the file size GameBanana lists is missing or too big')
    name = re.sub(r'[^A-Za-z0-9._ -]', '_', Path(f['file']).name) or 'download'
    dest = Path(dest_dir) / name
    req = urllib.request.Request(f'https://gamebanana.com/dl/{int(file_id)}', headers={'User-Agent': _agent()})
    md5, done = hashlib.md5(), 0
    try:
        with opener(req, timeout=TIMEOUT) as r, open(dest, 'wb') as out:
            host = urllib.parse.urlparse(r.geturl()).hostname or ''
            if urllib.parse.urlparse(r.geturl()).scheme != 'https' or not (host == 'gamebanana.com' or host.endswith('.gamebanana.com')):
                raise Unavailable(f'the download went to {host}, not GameBanana')
            while True:
                chunk = r.read(1 << 20)
                if not chunk:
                    break
                done += len(chunk)
                if done > f['size']:
                    raise Unavailable('the download is bigger than GameBanana lists')
                md5.update(chunk)
                out.write(chunk)
                progress(done, f['size'])
    except OSError as e:
        dest.unlink(missing_ok=True)
        raise Unavailable(f'the download stopped ({e})') from None
    except Unavailable:
        dest.unlink(missing_ok=True)
        raise
    if done != f['size'] or (f['md5'] and md5.hexdigest() != f['md5'].lower()):
        dest.unlink(missing_ok=True)
        raise Unavailable('the download does not match the size and checksum GameBanana lists')
    return dest
