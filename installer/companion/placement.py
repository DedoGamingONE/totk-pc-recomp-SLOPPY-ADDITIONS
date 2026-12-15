"""The companion window's position and size: stored when the player moves or resizes it, reused at the next start
only where a monitor still shows it.

window.json in the state folder: {"x": .., "y": .., "w": .., "h": ..} in screen pixels (the browser's
window.screenX/screenY/outerWidth/outerHeight, which Chromium reports in the same desktop coordinates its
--window-position flag takes). A stored rect is usable when its title bar (the top TITLE pixels) overlaps a monitor's
work area by at least GRAB pixels across, so the player can always grab and move it. Otherwise (the monitor it was on
is unplugged or moved, the resolution dropped) it goes to the middle of the primary monitor, at most 90 % of its size.

Monitors: Windows EnumDisplayMonitors through ctypes. Elsewhere none are known: the window manager places the window,
and only the size is kept (Wayland ignores a requested position anyway).
"""
import sys

from . import paths

NAME = 'window.json'
DEFAULT = (1100, 760)
MIN = (480, 360)
TITLE = 32
GRAB = 120


def load(state):
    data = paths.read_json(state / NAME) or {}
    try:
        r = tuple(int(data[k]) for k in ('x', 'y', 'w', 'h'))
    except (KeyError, TypeError, ValueError):
        return None
    return r if r[2] >= MIN[0] and r[3] >= MIN[1] else None


def save(state, rect):
    x, y, w, h = (int(v) for v in rect)
    if w < MIN[0] or h < MIN[1] or w > 20000 or h > 20000 or abs(x) > 100000 or abs(y) > 100000:
        return False
    if load(state) == (x, y, w, h):
        return True
    paths.write_json(state / NAME, {'x': x, 'y': y, 'w': w, 'h': h})
    return True


def monitors():
    """[(left, top, right, bottom, primary)] work areas of the monitors present; [] when unknown."""
    if sys.platform != 'win32':
        return []
    try:
        import ctypes
        from ctypes import wintypes
        user32 = ctypes.windll.user32

        class MONITORINFO(ctypes.Structure):
            _fields_ = [('cbSize', wintypes.DWORD), ('rcMonitor', wintypes.RECT), ('rcWork', wintypes.RECT),
                        ('dwFlags', wintypes.DWORD)]

        found = []
        proc_t = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HMONITOR, wintypes.HDC, ctypes.POINTER(wintypes.RECT),
                                    wintypes.LPARAM)

        def each(hmon, hdc, rect, data):
            info = MONITORINFO()
            info.cbSize = ctypes.sizeof(MONITORINFO)
            if user32.GetMonitorInfoW(hmon, ctypes.byref(info)):
                w = info.rcWork
                found.append((w.left, w.top, w.right, w.bottom, bool(info.dwFlags & 1)))
            return True

        user32.EnumDisplayMonitors(None, None, proc_t(each), 0)
        return found
    except (OSError, AttributeError, ValueError):
        return []


def visible(rect, mons):
    x, y, w, h = rect
    for left, top, right, bottom, _ in mons:
        across = min(x + w, right) - max(x, left)
        down = min(y + TITLE, bottom) - max(y, top)
        if across >= GRAB and down >= TITLE // 2:
            return True
    return False


def resolve(stored, mons):
    """(x, y, w, h) to open with; x and y are None when the window manager should place it."""
    if not mons:
        w, h = stored[2:] if stored else DEFAULT
        return None, None, w, h
    if stored and visible(stored, mons):
        return stored
    left, top, right, bottom, _ = next((m for m in mons if m[4]), mons[0])
    aw, ah = right - left, bottom - top
    w, h = stored[2:] if stored else DEFAULT
    w, h = max(MIN[0], min(w, aw * 9 // 10)), max(MIN[1], min(h, ah * 9 // 10))
    return left + (aw - w) // 2, top + (ah - h) // 2, w, h
