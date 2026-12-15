"""The TotK Companion: a window beside the game for saves, mods, the map and bug reports (docs/companion.md).

It runs outside totk.exe, with the setup's own Python, and needs nothing that Python does not ship:

    server.py     a local web server on 127.0.0.1 (random port, a per-run token on every API call) that serves
                  web/ and answers the pages' JSON calls; one Server-Sent-Events stream pushes to the open window
    browser.py    opens that page as an app window of a Chromium-family browser (Edge, Chrome, Brave, Chromium), each
                  with its own profile folder under the companion's state folder; without one, a default-browser tab
    placement.py  the window's last position and size, checked against the monitors present before it is reused
    instance.py   one companion per user: a second start hands its page to the running one and exits
    paths.py      the companion's own state folder and the install it belongs to

Start: python -m installer.companion [--page NAME] [--install DIR]. The game's F1 menu starts it the way
runtime/update.c starts selfupdate (runtime/companion.c); the AppImage starts it with AppRun --companion.
"""
