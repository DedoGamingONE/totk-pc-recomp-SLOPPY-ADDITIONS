"""Open the companion page as an app window: a Chromium-family browser with --app (no tabs, no address bar) and its
own profile folder (<state>/browser), so it never touches the player's browsing profile and keeps its own window.

Search order: TOTK_COMPANION_BROWSER (a path; "default" for a tab of the default browser; "none" to open nothing, for
tests and a headless start), then Edge, Chrome, Brave and Chromium. Windows finds them through the App Paths registry
keys and their standard folders; elsewhere on PATH. Edge is on every Windows 10 20H2 and later and on Windows 11 unless
the player removed it. Without any of them the page opens in the default browser as a normal tab: everything works
there, only the window placement is not remembered. When the app window starts but never loads the page (a broken or
stuck browser), __main__.APP_FALLBACK seconds later the page opens in the default browser as well.
"""
import os
import shutil
import subprocess
import sys
import webbrowser
from pathlib import Path

ENV = 'TOTK_COMPANION_BROWSER'
WIN_EXES = ('msedge.exe', 'chrome.exe', 'brave.exe')
WIN_FOLDERS = (r'Microsoft\Edge\Application\msedge.exe', r'Google\Chrome\Application\chrome.exe',
               r'BraveSoftware\Brave-Browser\Application\brave.exe', r'Chromium\Application\chrome.exe')
POSIX_EXES = ('microsoft-edge', 'microsoft-edge-stable', 'google-chrome', 'google-chrome-stable', 'brave-browser',
              'brave', 'chromium', 'chromium-browser')


def _app_path(exe):
    try:
        import winreg
    except ImportError:
        return None
    for hive in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        try:
            with winreg.OpenKey(hive, r'SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths' + '\\' + exe) as k:
                value = winreg.QueryValue(k, None)
        except OSError:
            continue
        if value and Path(value.strip('"')).is_file():
            return Path(value.strip('"'))
    return None


def find():
    """The app-window browser to use: a Path, 'default' or 'none'."""
    choice = os.environ.get(ENV, '').strip()
    if choice in ('default', 'none'):
        return choice
    if choice:
        return Path(choice) if Path(choice).is_file() else 'default'
    if sys.platform == 'win32':
        # each browser by its App Paths key, then its standard folders; Edge first, the browser Windows ships
        for exe, rel in zip(WIN_EXES + ('',), WIN_FOLDERS):
            p = _app_path(exe) if exe else None
            if p:
                return p
            for var in ('ProgramFiles(x86)', 'ProgramFiles', 'LOCALAPPDATA'):
                base = os.environ.get(var)
                if base and (Path(base) / rel).is_file():
                    return Path(base) / rel
        return 'default'
    for exe in POSIX_EXES:
        p = shutil.which(exe)
        if p:
            return Path(p)
    return 'default'


def app_args(exe, url, profile_dir, rect):
    x, y, w, h = rect
    args = [str(exe), f'--app={url}', f'--user-data-dir={profile_dir}', '--no-first-run', '--no-default-browser-check',
            '--disable-features=Translate', f'--window-size={w},{h}', '--class=TotKCompanion']
    if x is not None:
        args.append(f'--window-position={x},{y}')
    return args


def open_window(url, profile_dir, rect, note=lambda msg: None):
    """Open url; returns how: 'app', 'tab' or 'none'. note(text) hears what was tried (never the url: it holds the
    token)."""
    exe = find()
    if exe == 'none':
        note('browser: none (TOTK_COMPANION_BROWSER=none), no window opened')
        return 'none'
    if exe != 'default':
        kw = {'stdin': subprocess.DEVNULL, 'stdout': subprocess.DEVNULL, 'stderr': subprocess.DEVNULL}
        if sys.platform == 'win32':
            kw['creationflags'] = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP
        else:
            kw['start_new_session'] = True
        try:
            Path(profile_dir).mkdir(parents=True, exist_ok=True)
            proc = subprocess.Popen(app_args(exe, url, profile_dir, rect), **kw)
            note(f'browser: app window with {exe} (pid {proc.pid}), window {rect[2]}x{rect[3]} at {rect[0]},{rect[1]}')
            return 'app'
        except OSError as e:
            note(f'browser: {exe} did not start ({e}); trying the default browser')
    return open_tab(url, note)


def open_tab(url, note=lambda msg: None):
    """Open url in the default browser; 'tab' or 'none'."""
    try:
        ok = webbrowser.open(url, new=1)
    except Exception as e:   # webbrowser raises what its browser classes raise
        note(f'browser: the default browser did not open ({type(e).__name__}: {e})')
        return 'none'
    note('browser: a tab of the default browser' if ok else 'browser: no default browser opened the page')
    return 'tab' if ok else 'none'


def raise_window(title_prefix):
    """Bring the companion's window to the front (Windows; best effort, Windows may only flash its taskbar button)."""
    if sys.platform != 'win32':
        return False
    try:
        import ctypes
        from ctypes import wintypes
        user32 = ctypes.windll.user32
        found = []
        proc_t = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

        def each(hwnd, _):
            n = user32.GetWindowTextLengthW(hwnd)
            if n and user32.IsWindowVisible(hwnd):
                buf = ctypes.create_unicode_buffer(n + 1)
                user32.GetWindowTextW(hwnd, buf, n + 1)
                if buf.value.startswith(title_prefix):
                    found.append(hwnd)
                    return False
            return True

        user32.EnumWindows(proc_t(each), 0)
        if not found:
            return False
        if user32.IsIconic(found[0]):
            user32.ShowWindow(found[0], 9)   # SW_RESTORE
        return bool(user32.SetForegroundWindow(found[0]))
    except (OSError, AttributeError):
        return False


def allow_foreground(pid):
    """Let process pid take the foreground (a second start hands over to the first; Windows only)."""
    if sys.platform == 'win32':
        try:
            import ctypes
            ctypes.windll.user32.AllowSetForegroundWindow(int(pid))
        except (OSError, AttributeError, ValueError):
            pass
