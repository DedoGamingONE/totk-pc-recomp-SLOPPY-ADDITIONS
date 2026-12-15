# TotK Companion

A window beside the game for your saves, backups, mods, the map and bug reports. It runs outside `totk.exe`, works
with the game closed, and can stay on a second monitor while you play. The game holds no network code for it: the
companion is a separate program, and nothing it does changes a frame of the game.

## Opening it

- **With the game closed:** Start menu › **TotK Companion** (made by the setup next to the game's own entry; on Linux
  the applications menu entry of the same name).
- **From the game:** F1 › General › Companion › **Open the Companion**. Later pages add their own rows (Report a
  problem opens that page directly).
- **By hand:** `<install>\build-kit\python\pythonw.exe -m installer.companion [--page NAME]`, or
  `TotK-Setup-x86_64.AppImage --companion` on Linux.

Opening it again while it runs shows the page you asked for in the window you already have; there is never a second
window. Closing the window ends the companion about half a minute later.

## The window

The companion opens as an app window of a Chromium-family browser: Microsoft Edge on Windows (part of Windows 10 and
11), else Chrome, Brave or Chromium. It uses its own browser profile, under the companion's data folder, so it never
sees your browsing data and your browser never sees it. Without any of those browsers it opens as a tab of your default
browser: every page works there, only the window position is not remembered.

It remembers where you put the window and how large it was. If that place is gone at the next start (the monitor was
unplugged, the resolution dropped) the window opens in the middle of the main monitor instead. On Linux the window
manager places the window; only its size is kept.

## Data it keeps

Windows: `%LOCALAPPDATA%\TotK Recomp\companion`; Linux: `~/.local/state/totk-recomp/companion`
(`$XDG_STATE_HOME`). `window.json` (placement), `instance.json` (the running companion's port and token), `browser\`
(the window's browser profile). Deleting the folder resets the companion; it holds nothing of your saves.

## For developers

The code is `installer/companion/` (see its `__init__.py`). Why this design, and what it replaced: the companion plan's
host decision (a browser in app mode served by the setup's own Python, rather than WebView2): no new package in the
setup's Python, one host for Windows and the AppImage, and the map's Leaflet page runs unchanged.

- The server listens on 127.0.0.1 only, on a random port. Every request must carry `Host: 127.0.0.1:<port>`, and every
  `/api/` call this run's token (header `X-Companion-Token`, or `?t=` for the event stream and downloads). POSTs
  must be `application/json`.
- A page is `web/page-<name>.js` (`Companion.page(name, {title, order, render})`) plus its calls, registered with
  `@server.route(method, path)` in a module `installer/companion/__init__` imports.
- Tests: `python tests/companion_test.py` (no browser, no game files). `python -m installer.companion --selftest`
  starts the server, calls it with and without the token and stops.
- `TOTK_COMPANION_HOME` moves the data folder; `TOTK_COMPANION_BROWSER` picks the browser (a path, `default` for a
  tab, `none` for no window).
