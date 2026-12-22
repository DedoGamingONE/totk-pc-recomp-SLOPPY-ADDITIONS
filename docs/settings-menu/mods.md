# Mods tab

This tab sits in the **Content** group of the left rail; **F1** opens the menu.

[← previous tab](camera--photo.md) · [All tabs](../settings-menu.md) · [next tab →](texture-packs.md)

![Mods tab](../images/tabs/mods.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Installed mods** | | | | |
| Mods list at start | [`mods_overlay`](../../totk.ini.example#L1178) | on/off | 1 | 1, the default: from the start through the title screen until 10 seconds into the game, the top right corner lists the switched-on mods in load order with the files each one serves, and in amber the ones the game could not use (the Mods tab says why). |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
