# Quality of life tab

This tab sits in the **Play** group of the left rail; **F1** opens the menu.

[← previous tab](gameplay--saves.md) · [All tabs](../settings-menu.md) · [next tab →](controls.md)

![Quality of life tab](../images/tabs/quality-of-life.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Exploration** | | | | |
| Descend | [`descend`](../settings.md#descend) | on/off | 1 | Descend: while aiming Ascend, a click of the left stick aims down instead, through the roof, floor or ground under Link to the open space below it (Depths over a route down to the Depths). |
| Travel to map stamps | [`map_travel`](../settings.md#map_travel) | on/off | 0 | Travel to map stamps: on the map, hold the left stick click (Left Ctrl) and press A on a stamp or pin to fast-travel there with the game's own warp; Link is set down on the ground below it (a sky island's top, the surface or the Depths floor, by the stamp's map layer). |
| **Building** | | | | |
| Ultrahand part unlimited | [`ultrahand_parts`](../../totk.ini.example#L1389) | on/off | 1 | Ultrahand part unlimited: keeps taking parts past 21 (the cap is 128). |
| Dream Home Limit++ | [`dream_home`](../../totk.ini.example#L1385) | on/off | 0 | Dream Home Limit++ 2.0 (optional local build input, see docs/mods.md). |
| **Equipment** | | | | |
| Durability numbers | [`durability_numbers`](../settings.md#durability_numbers) | on/off | 0 | Durability numbers: while the weapon, bow or shield quick-select is open, the hovered item's remaining uses are drawn above the selection frame (hidden while the strip slides). |
| Armor sets | [`armor_sets`](../settings.md#armor_sets) | on/off | 0 | Armor sets: what Link wears (head, body, legs) is saved as one of nine sets in the menu (Gameplay > Armor sets) and put on again with armor_next_key / armor_next_pad, with no game menu; armor_back_key puts back the outfit before. |
| Set bonus needs | [`full_set_bonus`](../settings.md#full_set_bonus) | choice | 0 | Set bonus needs: how far each of the three pieces of a series must be upgraded for its set bonus. |
| **Convenience** | | | | |
| Faster quick menus | [`fast_quick_menu`](../settings.md#fast_quick_menu) | on/off | 0 | Faster quick menus: the weapon, bow, shield and material menus open without their opening animation, and they and the ability wheel close as soon as the d-pad is let go, without waiting for the equip to finish, close to Breath of the Wild's speed. |
| Exit to Desktop in the game's menus | [`exit_buttons`](../settings.md#input) | on/off | 0 | Exit to Desktop in the game's own menus, 1.4.3 only. |
| **Visual clutter** | | | | |
| Hide quest hint in speech bubbles | [`hide_dialogue_hint`](../../totk.ini.example#L1439) | on/off | 0 | Hide the red quest icon and its shadow in NPC speech bubbles. |
| Hide item sparkle | [`hide_item_sparkle`](../../totk.ini.example#L1430) | on/off | 0 | Hide item sparkle: the glint on items lying on the ground goes (1 = hidden); the items stay and can still be picked up. |
| **HUD elements** | | | | |
| Hide clock | [`hud_hide_clock`](../../totk.ini.example#L327) | on/off | 0 | Hide the clock (time of day) in the bottom-right corner. |
| Hide weather | [`hud_hide_weather`](../../totk.ini.example#L329) | on/off | 0 | Hide the weather forecast icons next to the clock. |
| Hide minimap | [`hud_hide_minimap`](../../totk.ini.example#L331) | on/off | 0 | Hide the minimap. |
| Hide noise meter | [`hud_hide_noise`](../../totk.ini.example#L333) | on/off | 0 | Hide the noise meter, the gauge of how much noise Link makes. |
| Hide sensor | [`hud_hide_sensor`](../../totk.ini.example#L335) | on/off | 0 | Hide the Purah Pad sensor icon and its pulse. |
| Hide hearts | [`hud_hide_hearts`](../../totk.ini.example#L337) | on/off | 0 | Hide the heart gauge in the top-left corner. |
| Hide temperature gauge | [`hud_hide_temperature`](../../totk.ini.example#L339) | on/off | 0 | Hide the temperature gauge. |
| Hide weapon, shield and material icons | [`hud_hide_gear`](../../totk.ini.example#L341) | on/off | 0 | Hide the d-pad weapon, shield and material icons in the top-left corner. |
| Hide power icon | [`hud_hide_ability`](../../totk.ini.example#L343) | on/off | 0 | Hide the current ability (power) icon by the L button in the top-left corner. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
