"""The Report a problem page's calls: a preview of every file the zip will hold, then the zip itself."""
from . import report
from .server import route


def _files(app):
    return report.collect(app.install, report.default_redactor(app.install))


@route('GET', '/api/report/preview')
def _preview(app, query, body):
    files = _files(app)
    return 200, {'install': str(app.install) if app.install else None,
                 'files': [{'name': n, 'bytes': len(t.encode('utf-8')), 'head': '\n'.join(t.splitlines()[:40])}
                           for n, t in files]}


@route('POST', '/api/report/save')
def _save(app, query, body):
    folder = report.destination() or app.state / 'reports'
    path = report.write(report.build(_files(app)), folder)
    if (body or {}).get('reveal', True):
        report.reveal(path)
    return 200, {'path': str(path), 'bytes': path.stat().st_size}
