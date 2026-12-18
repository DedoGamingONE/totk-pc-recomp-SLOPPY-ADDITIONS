"""The ZGW wiki tab's calls (zgw_wiki.py does the work): its status, copying the wiki out of the app the player
picked (a job: unpacking the .exe takes a few seconds), and removing the copy.

zgw_wiki is imported by each call, not here: a companion start touches nothing that names ZGW
(tests/companion_map_test.py, test_clean_start_touches_no_mod_files)."""
from pathlib import Path

from .api_mods import _job
from .server import route


@route('GET', '/api/zgwwiki')
def _status(app, query, body):
    from . import zgw_wiki
    return 200, zgw_wiki.status(app.state)


@route('POST', '/api/zgwwiki/add')
def _add(app, query, body):
    path = (body or {}).get('path')
    if not path or not Path(path).exists():
        return 409, {'error': 'pick the ZGW app first'}
    from . import zgw_wiki

    def work(progress):
        result = zgw_wiki.unpack(app.state, path, progress)   # zgw_wiki.Refused is a mods.Refused: the job shows its words
        app.publish('zgwwiki', result)
        return result
    return _job(work, 'Copying the ZGW wiki')


@route('POST', '/api/zgwwiki/remove')
def _remove(app, query, body):
    from . import zgw_wiki
    result = zgw_wiki.remove(app.state)
    app.publish('zgwwiki', result)
    return 200, result
