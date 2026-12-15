"""The companion's state folder and the install folder it serves.

State (window placement, the running instance, the browser profile, later the profile choice and caches):
Windows %LOCALAPPDATA%\\TotK Recomp\\companion, elsewhere $XDG_STATE_HOME/totk-recomp/companion (default
~/.local/state/totk-recomp/companion), the same base as installer/recent.py. TOTK_COMPANION_HOME names another folder
(tests, a second companion for a private build). Nothing in it belongs to a game save.
"""
import json
import os
import sys
from pathlib import Path

ENV_HOME = 'TOTK_COMPANION_HOME'


def state_dir():
    override = os.environ.get(ENV_HOME)
    if override:
        return Path(override)
    if sys.platform == 'win32':
        base = os.environ.get('LOCALAPPDATA') or str(Path.home() / 'AppData' / 'Local')
        return Path(base) / 'TotK Recomp' / 'companion'
    base = os.environ.get('XDG_STATE_HOME') or str(Path.home() / '.local' / 'state')
    return Path(base) / 'totk-recomp' / 'companion'


def read_json(path):
    """The object in path, or None when the file is missing, unreadable or not a JSON object."""
    try:
        data = json.loads(Path(path).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None
    return data if isinstance(data, dict) else None


def write_json(path, data):
    """Replace path atomically with data (a crash leaves the old file or the new one, never half of one)."""
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + '.tmp')
    tmp.write_text(json.dumps(data, indent=1, ensure_ascii=False) + '\n', encoding='utf-8')
    os.replace(tmp, path)


def is_install(folder):
    """Whether folder is a game install: the setup's totk-install.json, or a game executable beside a profile."""
    try:
        f = Path(folder)
        return (f / 'totk-install.json').is_file() or (f / 'totk.exe').is_file() or (f / 'totk').is_file()
    except (OSError, ValueError):
        return False


def install_of(start):
    """The install folder start belongs to: start itself or the nearest parent that is one (the build kit is
    <install>/build-kit, installer/layout.py KIT). None when there is none, as for a setup folder."""
    p = Path(start).resolve()
    for cand in (p, *p.parents):
        if is_install(cand):
            return cand
    return None
