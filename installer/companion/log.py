"""The companion's log: companion.log in the state folder (paths.state_dir).

The companion runs under pythonw, which has no console, so a failure at start would otherwise leave no trace: the game
only logs that it started the process. Each start appends what it did (the page, the browser it picked and how the
window opened, the fallback to the default browser) and any error with its traceback. Lines never hold the page URL,
which carries the run's token. The file is cut to its newest half once it passes MAX bytes.
"""
import time
import traceback
from pathlib import Path

NAME = 'companion.log'
MAX = 256 * 1024


def path(state):
    return Path(state) / NAME


def write(state, message):
    """Append one timestamped line; a log that cannot be written is left alone."""
    p = path(state)
    try:
        if p.is_file() and p.stat().st_size > MAX:
            keep = p.read_bytes()[-MAX // 2:]
            p.write_bytes(keep[keep.find(b'\n') + 1:])
        with open(p, 'a', encoding='utf-8') as f:
            f.write(f'{time.strftime("%Y-%m-%d %H:%M:%S")} {message}\n')
    except OSError:
        pass


def error(state, what):
    """Log the exception being handled, with its traceback."""
    write(state, f'{what}:\n{traceback.format_exc().rstrip()}')
