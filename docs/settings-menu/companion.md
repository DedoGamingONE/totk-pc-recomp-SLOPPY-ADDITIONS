# Companion tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](general.md) · [All tabs](../settings-menu.md) · [next tab →](sound.md)

![Companion tab](../images/tabs/companion.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Companion app** | | | | |
| **Interactive map** | | | | |
| Link coordinates | [`coords`](../../totk.ini.example#L288) | on/off | off | Live player position (x, y, z) in the top left corner, refreshed five times a second; made for live view support in the updated ZGW companion app map editions. |
| Coordinates feed | [`coords_feed`](../../totk.ini.example#L292) | on/off | 0 | Writes the live player position (x, y, z) five times a second to live-position.json in the port's local app data folder (%LOCALAPPDATA%\TotK Recomp on Windows), for the updated ZGW companion app map editions' Live tab; nothing is drawn on screen. |
| **Tools** | | | | |
| **Support** | | | | |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
