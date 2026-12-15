"""Vanilla map. Open only an install's RomFS or a folder the player chose explicitly."""
import functools
import hashlib
import math
import os
import re
import struct
import sys
import tempfile
import shutil
import time
from pathlib import Path

from . import manager, map_formats as formats, map_tiles, paths, saves
from .api_saves import current_profile
from .server import Raw, route

TILE = re.compile(r'UI/Map/MainField/([GSU])_(\d\d)-(\d\d)_02(?:_T+)?(?:_A)*\.bntx\.zs')
LAYERS = {'G': 'Surface', 'S': 'Sky', 'U': 'Depths'}


def locations(rf, messages):
    labels = {}
    for name in ('Location', 'Dungeon'):
        labels.update(formats.msbt(messages[f'LocationMsg/{name}.msbt']))
    found = {}
    for field in ('MainField', 'MinusField'):
        areas = formats.byml(rf.read(f'Banc/{field}/LocationArea/{field}.locationarea.byml.zs'))
        for category, entries in areas.items():
            for e in entries:
                name = e['LocationName'].rsplit('/', 1)[-1].split('.')[0]
                if not labels.get(name):
                    continue
                for uid, (x, y, z) in zip(e['InstanceID'], e['Trans'], strict=True):
                    if not all(math.isfinite(v) for v in (x, y, z)):
                        raise ValueError('Invalid map coordinates.')
                    layer = 'U' if field == 'MinusField' else 'S' if category == 'SkyArchipelago' or y >= 800 else 'G'
                    key = f'{field}/{category}/{uid}'
                    found[key] = dict(id=key, name=labels[name], kind=category, layer=layer, location=name,
                                      x=round(x, 2), y=round(y, 2), z=round(z, 2))
    if not found:
        raise ValueError('The map has no named locations.')
    return sorted(found.values(), key=lambda p: (p['name'], p['id']))


class Atlas:
    def __init__(self, folder):
        self.folder = folder
        self.tiles = {}
        with formats.Romfs(folder) as rf:
            versions = rf.find('Mals/USen.Product.', '.sarc.zs')
            if not versions:
                raise ValueError('The English location messages are missing.')
            # Language packs can retain an earlier revision than the installed game.
            version = versions[-1].split('.')[2]
            markers = locations(rf, formats.sarc(rf.read(versions[-1])))
            digest = hashlib.sha256(repr(('vanilla', version, markers)).encode())
            # Freeze every chosen tile in memory before publishing a new map. A replacement
            # with the same game version cannot reuse the previous map's images.
            for path in rf.find('UI/Map/MainField/'):
                m = TILE.fullmatch(path)
                if m:
                    layer, x, y = m.groups()
                    key = f'{layer}/{int(x)}/{int(y)}'
                    if key not in self.tiles:
                        blocks = map_tiles.texture(rf.read(path))
                        digest.update(path.encode())
                        digest.update(blocks)
                        self.tiles[key] = blocks
        if set(self.tiles) != {f'{layer}/{x}/{y}' for layer in LAYERS for x in range(12) for y in range(10)}:
            raise ValueError('The map needs all three MainField tile sets.')
        map_tiles.decoder()
        self.image = functools.lru_cache(maxsize=96)(lambda key: map_tiles.png(self.tiles[key]))
        self.view = dict(version=version, fingerprint=digest.hexdigest(), markers=markers, layers=LAYERS)


@route('POST', '/api/map/open')
def open_map(app, query, body):
    with app.lock:
        request = app.data['map_request'] = object()
    config = app.state / 'map-source.json'
    chosen = (body or {}).get('folder')
    folder = chosen or (paths.read_json(config) or {}).get('folder')
    if not folder and app.install:
        folder = app.install / 'romfs'
    if not folder or not (Path(folder) / 'index.json').is_file() or not (Path(folder) / 'romfs.bin').is_file():
        return 422, {'error': 'Choose the vanilla romfs folder containing index.json and romfs.bin.'}
    try:
        candidate = Atlas(Path(folder))
    except (OSError, ValueError, KeyError, IndexError, TypeError, RuntimeError, struct.error, OverflowError, AttributeError) as e:
        return 422, {'error': f'Cannot load this vanilla RomFS. {e}'}
    with app.lock:
        if request is not app.data['map_request']:
            return 409, {'error': 'A newer map was requested.'}
        if chosen:
            paths.write_json(config, {'folder': str(candidate.folder.resolve())})
        app.data['atlas'] = candidate
    return 200, candidate.view


@route('GET', '/api/map/tile')
def tile(app, query, body):
    atlas = app.data.get('atlas')
    key = query.get('cell', [''])[0]
    if not atlas or query.get('v', [''])[0] != atlas.view['fingerprint'] or key not in atlas.tiles:
        return 404, {'error': 'Map tile unavailable.'}
    return Raw(data=atlas.image(key), ctype='image/png')


def live_position(path, now):
    try:
        if not 0 <= now - path.stat().st_mtime <= 5:
            return None
        pos = paths.read_json(path)
        coords = {k: float(pos[k]) for k in ('x', 'y', 'z')}
        if all(math.isfinite(v) for v in coords.values()):
            return dict(coords, layer=pos.get('layer'))
    except (OSError, ValueError, TypeError, KeyError, OverflowError):
        pass
    return None


def live_paths():
    """Temporary feed and the game's persistent setting. Keep the legacy /tmp file read-only here."""
    if sys.platform == 'win32':
        base = os.environ.get('LOCALAPPDATA')
        if not base:
            raise OSError('LOCALAPPDATA is unavailable.')
        feed = Path(base) / 'TotK Recomp' / 'live-position.json'
        return feed, feed
    runtime = os.environ.get('XDG_RUNTIME_DIR')
    feed = Path(runtime or '/tmp') / 'totk-recomp-live-position.json'
    if runtime:
        return feed, feed
    if not os.environ.get('HOME'):
        raise OSError('No user directory is available for Live.')
    return Path(os.environ['HOME']) / '.local/state/totk-recomp/live-position.json', feed


def renew_live(app, feed, client, follow):
    # Each open map renews its own interest. The game checks the timestamp independently, so no timer
    # in the server can keep tracking alive after a browser crash. Only remove our own last request.
    path = feed.with_suffix('.json.request')
    with app.lock:
        now = time.monotonic()
        clients = app.data.setdefault('live_clients', {})
        for old in [k for k, seen in clients.items() if now - seen >= 5]:
            del clients[old]
        if not follow:
            clients.pop(client, None)
            if not clients:
                last = app.data.pop('live_request', None)
                if last and path.is_file() and path.read_bytes() == last[1]:
                    path.unlink(missing_ok=True)
            return
        clients[client] = now
        last = app.data.get('live_request')
        if last and now - last[0] < 1:
            return
        data = struct.pack('<8sQ', b'TOTKLIV1', time.time_ns() // 1_000_000)
        path.parent.mkdir(parents=True, exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=path.parent, prefix='.live-')
        try:
            with os.fdopen(fd, 'wb') as out:
                out.write(data)
            os.replace(tmp, path)
            app.data['live_request'] = (now, data)
        finally:
            Path(tmp).unlink(missing_ok=True)


@route('GET', '/api/map/live')
@route('POST', '/api/map/live')
def live(app, query, body):
    try:
        feed, legacy = live_paths()
        if body is not None:
            if not isinstance(body, dict) or type(body.get('follow')) is not bool or not isinstance(body.get('client'), str) \
                    or not re.fullmatch('[a-f0-9]{32}', body['client']):
                return 400, {'error': 'Invalid Live request.'}
            renew_live(app, feed, body['client'], body['follow'])
            if not body['follow']:
                return 200, {'position': None}
        now = time.time()
        pos = live_position(feed, now)
        if pos is None and feed != legacy:
            pos = live_position(legacy, now)
        return 200, {'position': pos}
    except OSError as e:
        return 503, {'error': f'Cannot request a live position. {e}'}


@route('POST', '/api/map/progress')
def progress(app, query, body):
    """Report only explicit visit booleans. A missing flag says nothing about a place."""
    atlas = app.data.get('atlas')
    if not atlas or body.get('v') != atlas.view['fingerprint']:
        return 409, {'error': 'Reopen the map.'}
    profile = current_profile(app)[0]
    user, backup, slot = body.get('user'), body.get('backup'), body.get('slot')
    if not profile or (slot is not None and not re.fullmatch(r'slot_[0-9]{2}', slot)):
        return 422, {'error': 'Choose a save slot.'}
    tmp = saves.temp_dir(app.state)
    try:
        if backup:
            if not saves.parse_backup_name(backup):
                return 422, {'error': 'Invalid backup.'}
            root = profile / 'save-backup' / backup
            manager.check_backup(root)
        elif re.fullmatch('[a-f0-9]{32}', user or ''):
            root = saves.snapshot(profile, user, tmp / 'copy', only=lambda p: p.endswith('/progress.sav'))
        else:
            return 422, {'error': 'Choose a user.'}
        slots = sorted(p.parent.name for p in root.glob('slot_*/progress.sav')
                       if re.fullmatch(r'slot_[0-9]{2}', p.parent.name))
        if not slots:
            return 422, {'error': 'This save has no slots.'}
        data = saves.read_progress(root / (slot or slots[0]) / 'progress.sav')
        if not data.known:
            return 422, {'error': 'Unknown save layout.'}
        flags = {}
        for m in atlas.view['markers']:
            visited = data.get('IsVisitLocation.' + m['location'])
            if isinstance(visited, bool):
                flags[m['id']] = visited
        return 200, {'flags': flags, 'slots': slots}
    except (OSError, ValueError, saves.Unavailable, manager.Refused):
        return 422, {'error': 'Progress unavailable for this slot.'}
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
