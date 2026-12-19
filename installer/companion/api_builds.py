"""The Builds tab's calls (builds.py does the work): the featured build list, sending one build to the game's
autobuild folder, and opening a build's Discord post in the player's browser."""
import webbrowser
from pathlib import Path

from . import builds
from .server import route


@route('GET', '/api/builds')
def _list(app, query, body):
    force = (query.get('reload') or [''])[0] == '1'
    try:
        items = builds.fetch(force=force)
    except builds.Unavailable as e:
        return 503, {'error': str(e)}
    has_install = bool(app.install and Path(app.install).is_dir())
    return 200, {'builds': items, 'can_send': has_install}


@route('POST', '/api/builds/send')
def _send(app, query, body):
    if not app.install or not Path(app.install).is_dir():
        return 409, {'error': 'the companion was started without a game folder; copy the code instead'}
    try:
        path = builds.send(app.install, str((body or {}).get('id', '')))
    except builds.Refused as e:
        return 409, {'error': str(e)}
    except OSError as e:
        return 500, {'error': f'the file could not be written ({e})'}
    return 200, {'path': path}


@route('POST', '/api/builds/open')
def _open(app, query, body):
    b = builds.find(str((body or {}).get('id', '')))
    if not b or not b['post']:
        return 400, {'error': 'that build has no post link'}
    webbrowser.open(b['post'])
    return 200, {'ok': True}
