# Gameplay & saves tab

This tab sits in the **Play** group of the left rail; **F1** opens the menu.

[← previous tab](color--hdr.md) · [All tabs](../settings-menu.md) · [next tab →](quality-of-life.md)

![Gameplay & saves tab](../images/tabs/gameplay--saves.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Gameplay** | | | | |
| Walk scale | [`walk_scale`](../../totk.ini.example#L1002) | slider | 0.51 | The keyboard's sticks are all or nothing, so the game only sees a full tilt from them; while this key is held the keyboard-driven stick values shrink and the keyboard can walk instead of run. |
| Weapon durability | [`durability_mult`](../settings.md#durability_mult) | slider | 1 | Weapon durability: weapons, bows and shields wear out this many times slower (1 to 10; the menu slider moves in steps of 0.5) and still break. |
| **Saves** | | | | |
| Quick save and load | [`quicksave`](../settings.md#quicksave) | on/off | 0 | Quick save and quick load, 1.4.3 only. |
| Save commit backups | [`save_backups`](../../totk.ini.example#L1177) | slider | 3 | Automatic save commit backups kept in <profile>/save-backup/ (1 to 50; default 3). |
| Save boot snapshots | [`save_boot_backups`](../../totk.ini.example#L1180) | slider | 10 | Automatic boot save snapshots kept in <profile>/save-backup/ (0 to 50; default 10, 0 turns them off). |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
