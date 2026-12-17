# Gameplay & saves tab

This tab sits in the **Play** group of the left rail; **F1** opens the menu.

[← previous tab](color--hdr.md) · [All tabs](../settings-menu.md) · [next tab →](camera--photo.md)

![Gameplay & saves tab](../images/tabs/gameplay--saves.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Gameplay** | | | | |
| Ultrahand part unlimited | [`ultrahand_parts`](../../totk.ini.example#L1249) | on/off | 1 | Ultrahand part unlimited: keeps taking parts past 21 (the cap is 128). |
| Dream Home Limit++ | [`dream_home`](../../totk.ini.example#L1245) | on/off | 0 | Dream Home Limit++ 2.0 (optional local build input, see docs/mods.md). |
| Durability numbers | [`durability_numbers`](../settings.md#durability_numbers) | on/off | 0 | Durability numbers: while the weapon, bow or shield quick-select is open, the hovered item's remaining uses are drawn above the selection frame (hidden while the strip slides). |
| Travel to map stamps | [`map_travel`](../settings.md#map_travel) | on/off | 0 | Travel to map stamps: on the map, hold the left stick click (Left Ctrl) and press A on a stamp or pin to fast-travel there with the game's own warp; Link is set down on the ground below it (a sky island's top, the surface or the Depths floor, by the stamp's map layer). |
| Descend | [`descend`](../settings.md#descend) | on/off | 1 | Descend: while aiming Ascend, a click of the left stick aims down instead, through the roof, floor or ground under Link to the open space below it (Depths over a route down to the Depths). |
| Hide quest hint in speech bubbles | [`hide_dialogue_hint`](../../totk.ini.example#L1271) | on/off | 0 | Hide the red quest icon and its shadow in NPC speech bubbles. |
| Hide item sparkle | [`hide_item_sparkle`](../../totk.ini.example#L1268) | on/off | 0 | Hide item sparkle: the glint on items lying on the ground goes (1 = hidden); the items stay and can still be picked up. |
| Exit to Desktop in the game's menus | [`exit_buttons`](../settings.md#input) | on/off | 0 | Exit to Desktop in the game's own menus, 1.4.3 only. |
| Walk scale | [`walk_scale`](../../totk.ini.example#L930) | slider | 0.51 | The keyboard's sticks are all or nothing, so the game only sees a full tilt from them; while this key is held the keyboard-driven stick values shrink and the keyboard can walk instead of run. |
| **Gameplay tweaks** | | | | |
| Gameplay tweaks | [`gameplay_tweaks_enabled`](../../totk.ini.example#L1078) | on/off | 0 |  |
| Ultrahand wheel rotation | [`gameplay_ultrahand_rotate`](../../totk.ini.example#L1079) | on/off | 1 |  |
| Ultrahand C rotation axis | [`gameplay_ultrahand_c_axis`](../../totk.ini.example#L1080) | on/off | 1 |  |
| Ultrahand rotation sensitivity | [`gameplay_rotation_sensitivity`](../../totk.ini.example#L1088) | slider | 1 |  |
| Ultrahand wheel distance | [`gameplay_ultrahand_distance`](../../totk.ini.example#L1081) | on/off | 1 |  |
| Ultrahand distance sensitivity | [`gameplay_distance_sensitivity`](../../totk.ini.example#L1089) | slider | 1 |  |
| Weapon wheel selection | [`gameplay_weapon_wheel`](../../totk.ini.example#L1082) | on/off | 1 |  |
| Weapon wheel sensitivity | [`gameplay_weapon_sensitivity`](../../totk.ini.example#L1083) | slider | 1 |  |
| Quick menu wheel selection | [`gameplay_item_wheel`](../../totk.ini.example#L1084) | on/off | 1 |  |
| Quick menu wheel sensitivity | [`gameplay_item_sensitivity`](../../totk.ini.example#L1090) | slider | 1 |  |
| Quick menu A / D navigation | [`gameplay_item_ad`](../../totk.ini.example#L1085) | on/off | 1 |  |
| Smooth map zoom | [`gameplay_map_zoom`](../../totk.ini.example#L1086) | on/off | 1 |  |
| Map zoom sensitivity | [`gameplay_map_zoom_sensitivity`](../../totk.ini.example#L1087) | slider | 1 |  |
| **Saves** | | | | |
| Quick save and load | [`quicksave`](../settings.md#quicksave) | on/off | 0 | Quick save and quick load, 1.4.3 only. |
| Save commit backups | [`save_backups`](../../totk.ini.example#L1071) | slider | 3 | Automatic save commit backups kept in <profile>/save-backup/ (1 to 50; default 3). |
| Save boot snapshots | [`save_boot_backups`](../../totk.ini.example#L1074) | slider | 10 | Automatic boot save snapshots kept in <profile>/save-backup/ (0 to 50; default 10, 0 turns them off). |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
