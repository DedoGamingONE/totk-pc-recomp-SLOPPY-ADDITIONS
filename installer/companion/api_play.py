"""The Play page's calls (play.py does the work)."""
import threading

from . import api_map, play, profiles
from .api_mods import _guard, _install
from .server import route

_starting = threading.Lock()


def _forget_choice(app):
    """The other pages follow totk.ini again after a switch, not a profile picked on the Saves page before it."""
    app.data.pop('profile', None)
    app.profile = None


@route('GET', '/api/play')
@_guard
def _view(app, query, body):
    proc = app.data.get('game')
    ended = proc.poll() if proc else None
    out = play.view(_install(app))
    out['running'] = out['running'] or bool(proc and ended is None)   # started, its lock not taken yet
    return 200, dict(out, exit_code=ended)


@route('POST', '/api/play/start')
@_guard
def _start(app, query, body):
    install = _install(app)
    with _starting:   # the game takes its lock a moment after it starts: a second click in between starts nothing
        proc = app.data.get('game')
        if proc and proc.poll() is None:
            raise play.Refused('The game is already running.')
        app.data['game'] = play.start(install)
    return 200, {'ok': True}


@route('POST', '/api/play/select')
@_guard
def _select(app, query, body):
    play.select(_install(app), str(body.get('id', '')))
    _forget_choice(app)
    return 200, {'ok': True}


@route('POST', '/api/play/create')
@_guard
def _create(app, query, body):
    install, copy = _install(app), body.get('saves') == 'copy'
    pid = play.create(install, body.get('name'), copy_saves=copy, with_mods=body.get('mods') != 'none')
    if copy:   # the copied playthrough keeps its map marks; a new game starts without any
        with app.lock:
            api_map.copy_marks(app.state, profiles.profile_of(install), install / play.FOLDER / pid)
    return 200, {'id': pid}


@route('POST', '/api/play/rename')
@_guard
def _rename(app, query, body):
    play.rename(_install(app), str(body.get('id', '')), body.get('name'))
    return 200, {'ok': True}


@route('POST', '/api/play/remove')
@_guard
def _remove(app, query, body):
    return 200, {'moved_to': play.remove(_install(app), str(body.get('id', '')))}
