# Gameplay & saves tab

This tab sits in the **Play** group of the left rail; **F1** opens the menu.

[← previous tab](color--hdr.md) · [All tabs](../settings-menu.md) · [next tab →](camera--photo.md)

![Gameplay & saves tab](../images/tabs/gameplay--saves.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Gameplay** | | | | |
| Ultrahand part unlimited | [`ultrahand_parts`](../../totk.ini.example#L1307) | on/off | 1 | Ultrahand part unlimited: keeps taking parts past 21 (the cap is 128). |
| Dream Home Limit++ | [`dream_home`](../../totk.ini.example#L1303) | on/off | 0 | Dream Home Limit++ 2.0 (optional local build input, see docs/mods.md). |
| Durability numbers | [`durability_numbers`](../settings.md#durability_numbers) | on/off | 0 | Durability numbers: while the weapon, bow or shield quick-select is open, the hovered item's remaining uses are drawn above the selection frame (hidden while the strip slides). |
| Set bonus needs | [`full_set_bonus`](../settings.md#full_set_bonus) | choice | 0 | Set bonus needs: how far each of the three pieces of a series must be upgraded for its set bonus. |
| Armor sets | [`armor_sets`](../settings.md#armor_sets) | on/off | 0 | Armor sets: what Link wears (head, body, legs) is saved as one of nine sets in the menu (Gameplay > Armor sets) and put on again with armor_next_key / armor_next_pad, with no game menu; armor_back_key puts back the outfit before. |
| Travel to map stamps | [`map_travel`](../settings.md#map_travel) | on/off | 0 | Travel to map stamps: on the map, hold the left stick click (Left Ctrl) and press A on a stamp or pin to fast-travel there with the game's own warp; Link is set down on the ground below it (a sky island's top, the surface or the Depths floor, by the stamp's map layer). |
| Descend | [`descend`](../settings.md#descend) | on/off | 1 | Descend: while aiming Ascend, a click of the left stick aims down instead, through the roof, floor or ground under Link to the open space below it (Depths over a route down to the Depths). |
| Hide quest hint in speech bubbles | [`hide_dialogue_hint`](../../totk.ini.example#L1357) | on/off | 0 | Hide the red quest icon and its shadow in NPC speech bubbles. |
| Hide item sparkle | [`hide_item_sparkle`](../../totk.ini.example#L1348) | on/off | 0 | Hide item sparkle: the glint on items lying on the ground goes (1 = hidden); the items stay and can still be picked up. |
| Faster quick menus | [`fast_quick_menu`](../settings.md#fast_quick_menu) | on/off | 0 | Faster quick menus: the weapon, bow, shield and material menus open without their opening animation, and they and the ability wheel close as soon as the d-pad is let go, without waiting for the equip to finish, close to Breath of the Wild's speed. |
| Exit to Desktop in the game's menus | [`exit_buttons`](../settings.md#input) | on/off | 0 | Exit to Desktop in the game's own menus, 1.4.3 only. |
| Walk scale | [`walk_scale`](../../totk.ini.example#L947) | slider | 0.51 | The keyboard's sticks are all or nothing, so the game only sees a full tilt from them; while this key is held the keyboard-driven stick values shrink and the keyboard can walk instead of run. |
| **Gameplay tweaks** | | | | |
| Gameplay tweaks | [`gameplay_tweaks_enabled`](../../totk.ini.example#L1111) | on/off | 0 |  |
| Ultrahand wheel rotation | [`gameplay_ultrahand_rotate`](../../totk.ini.example#L1112) | on/off | 1 |  |
| Ultrahand C rotation axis | [`gameplay_ultrahand_c_axis`](../../totk.ini.example#L1113) | on/off | 1 |  |
| Ultrahand rotation sensitivity | [`gameplay_rotation_sensitivity`](../../totk.ini.example#L1121) | slider | 1 |  |
| Ultrahand wheel distance | [`gameplay_ultrahand_distance`](../../totk.ini.example#L1114) | on/off | 1 |  |
| Ultrahand distance sensitivity | [`gameplay_distance_sensitivity`](../../totk.ini.example#L1122) | slider | 1 |  |
| Weapon wheel selection | [`gameplay_weapon_wheel`](../../totk.ini.example#L1115) | on/off | 1 |  |
| Weapon wheel sensitivity | [`gameplay_weapon_sensitivity`](../../totk.ini.example#L1116) | slider | 1 |  |
| Quick menu wheel selection | [`gameplay_item_wheel`](../../totk.ini.example#L1117) | on/off | 1 |  |
| Quick menu wheel sensitivity | [`gameplay_item_sensitivity`](../../totk.ini.example#L1123) | slider | 1 |  |
| Quick menu A / D navigation | [`gameplay_item_ad`](../../totk.ini.example#L1118) | on/off | 1 |  |
| Smooth map zoom | [`gameplay_map_zoom`](../../totk.ini.example#L1119) | on/off | 1 |  |
| Map zoom sensitivity | [`gameplay_map_zoom_sensitivity`](../../totk.ini.example#L1120) | slider | 1 |  |
| **Saves** | | | | |
| Quick save and load | [`quicksave`](../settings.md#quicksave) | on/off | 0 | Quick save and quick load, 1.4.3 only. |
| Save commit backups | [`save_backups`](../../totk.ini.example#L1104) | slider | 3 | Automatic save commit backups kept in <profile>/save-backup/ (1 to 50; default 3). |
| Save boot snapshots | [`save_boot_backups`](../../totk.ini.example#L1107) | slider | 10 | Automatic boot save snapshots kept in <profile>/save-backup/ (0 to 50; default 10, 0 turns them off). |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
