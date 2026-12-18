"""One companion per user: instance.json in the state folder names the running server (port, token, pid). A second
start (F1 in the game, the shortcut) asks it to show a page and exits; a stale file (the process is gone, or the port
answers without the token) is replaced.
"""
import http.client
import json

from . import paths

NAME = 'instance.json'


def read(state):
    data = paths.read_json(state / NAME)
    if not data or not isinstance(data.get('port'), int) or not isinstance(data.get('token'), str):
        return None
    return data


def write(state, port, token, pid):
    paths.write_json(state / NAME, {'port': port, 'token': token, 'pid': pid})


def clear(state, token):
    """Remove instance.json when it still names this run (a newer companion may have replaced it)."""
    data = read(state)
    if data and data['token'] == token:
        try:
            (state / NAME).unlink()
        except OSError:
            pass


def call(port, token, method, path, body=None, timeout=2.0):
    """(status, object) of one API call to a companion on port; (0, None) when nothing answers."""
    try:
        conn = http.client.HTTPConnection('127.0.0.1', port, timeout=timeout)
        data = json.dumps(body).encode() if body is not None else None
        conn.request(method, path, body=data, headers={'X-Companion-Token': token, 'Content-Type': 'application/json'})
        r = conn.getresponse()
        raw = r.read()
        conn.close()
        try:
            return r.status, json.loads(raw) if raw else None
        except ValueError:
            return r.status, None
    except (OSError, http.client.HTTPException):
        return 0, None


def hand_over(state, page):
    """Ask a running companion to show page. Its pid when it took it, else None (start a new one)."""
    data = read(state)
    if not data:
        return None
    status, answer = call(data['port'], data['token'], 'GET', '/api/ping')
    if status != 200 or not answer or answer.get('app') != 'totk-companion':
        return None
    from . import browser
    browser.allow_foreground(data.get('pid', 0))
    status, _ = call(data['port'], data['token'], 'POST', '/api/show', {'page': page})
    return data.get('pid', 0) if status == 200 else None
