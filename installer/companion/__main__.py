"""python -m installer.companion [--page NAME] [--install DIR] [--profile DIR] [--new] [--selftest]

--page      the page to show: home, saves, report, mods, map, editor (default home)
--install   the game install folder; default: the install this kit sits in (<install>/build-kit), else the last
            install the setup made (installer/recent.py)
--profile   the save profile folder; default: found from the install (installer/companion/profiles.py)
--new       start a new companion even when one runs (tests)
--selftest  start the server without a window, call it once and stop; exit code 0 when it answered

A running companion gets the page instead (instance.py) and this process exits at once.

Under pythonw nothing shows an error, so every start writes what it did to companion.log in the state folder (log.py),
and a start that fails shows a message box naming that file.
"""
import argparse
import os
import sys
import threading
from pathlib import Path

from . import browser, instance, log, paths, placement, server

# Seconds an app window may take to load the page before it also opens in the default browser: a browser that starts
# but never shows its window (a broken or removed Edge, a browser process stuck on the companion's profile) otherwise
# leaves the player with nothing.
APP_FALLBACK = 20


def default_install():
    here = paths.install_of(Path(__file__).resolve().parent)
    if here:
        return here
    try:
        from .. import recent
        dest = recent.load().get('dest')
    except Exception:
        dest = None
    return Path(dest) if dest and paths.is_install(dest) else None


def main(argv=None):
    ap = argparse.ArgumentParser(prog='python -m installer.companion')
    ap.add_argument('--page', default='home')
    ap.add_argument('--install')
    ap.add_argument('--profile')
    ap.add_argument('--new', action='store_true')
    ap.add_argument('--selftest', action='store_true')
    a = ap.parse_args(argv)
    state = paths.state_dir()
    state.mkdir(parents=True, exist_ok=True)
    if a.selftest:
        return selftest(state)
    try:
        return run(a, state)
    except Exception as e:
        log.error(state, 'the companion stopped')
        tell_failure(state, e)
        return 1


def run(a, state):
    log.write(state, f'start: page {a.page}, version {server.version()}, Python {sys.version.split()[0]}, '
                     f'{sys.executable}')
    if not a.new:
        pid = instance.hand_over(state, a.page)
        if pid is not None:
            log.write(state, f'handed the page to the running companion (pid {pid})')
            return 0
    install = Path(a.install).resolve() if a.install else default_install()
    app = server.App(state, install=install, profile=a.profile)
    app.serve()
    instance.write(state, app.port, app.token, os.getpid())
    log.write(state, f'serving on port {app.port} (pid {os.getpid()}), install {install}')

    def note(msg):
        log.write(state, msg)

    def opener(page):
        rect = placement.resolve(placement.load(state), placement.monitors())
        how = browser.open_window(app.url(page), state / 'browser', rect, note)
        if how == 'app':
            seen = app.connections

            def fallback():
                if app.connections == seen:
                    note(f'the app window did not load the page in {APP_FALLBACK} s; opening the default browser')
                    browser.open_tab(app.url(page), note)

            t = threading.Timer(APP_FALLBACK, fallback)
            t.daemon = True
            t.start()
        return how

    app.opener = opener
    try:
        opener(a.page)
        app.run_until_idle()
        log.write(state, 'stopped: no window open' if app.ever_connected else 'stopped: no window ever loaded the page')
    finally:
        instance.clear(state, app.token)
    return 0


def tell_failure(state, e):
    """Show the error: on the console when there is one, else (pythonw) in a message box."""
    text = f'The TotK Companion could not start.\n\n{type(e).__name__}: {e}\n\nDetails: {log.path(state)}'
    if sys.stderr:
        print(text, file=sys.stderr)
        return
    if sys.platform == 'win32':
        try:
            import ctypes
            ctypes.windll.user32.MessageBoxW(None, text, server.TITLE, 0x10)   # MB_ICONERROR
        except (OSError, AttributeError):
            pass


def selftest(state):
    app = server.App(state, idle_exit=0, first_window=0)
    app.serve()
    import threading
    threading.Thread(target=app.httpd.serve_forever, daemon=True).start()
    status, answer = instance.call(app.port, app.token, 'GET', '/api/ping')
    bad, _ = instance.call(app.port, 'wrong', 'GET', '/api/ping')
    app.httpd.shutdown()
    ok = status == 200 and answer.get('app') == 'totk-companion' and bad == 403
    if sys.stdout:
        print('companion selftest:', 'ok' if ok else f'failed ({status}, {bad})')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
