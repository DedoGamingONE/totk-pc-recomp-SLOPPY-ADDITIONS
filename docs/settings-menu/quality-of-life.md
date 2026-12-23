# Quality of life tab

This tab sits in the **Play** group of the left rail; **F1** opens the menu.

[← previous tab](gameplay--saves.md) · [All tabs](../settings-menu.md) · [next tab →](inventory.md)

![Quality of life tab](../images/tabs/quality-of-life.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Exploration** | | | | |
| Descend | [`descend`](../settings.md#descend) | on/off | 1 | Descend: while aiming Ascend, a click of the left stick aims down instead, through the roof, floor or ground under Link to the open space below it (Depths over a route down to the Depths). |
| Travel to map stamps | [`map_travel`](../settings.md#map_travel) | on/off | 0 | Travel to map stamps: on the map, hold the left stick click (Left Ctrl) and press A on a stamp or pin to fast-travel there with the game's own warp; Link is set down on the ground below it (a sky island's top, the surface or the Depths floor, by the stamp's map layer). |
| Quick fast travel | [`quick_travel`](../settings.md#quick_travel) | on/off | 0 | Quick fast travel: the animations before and after a fast travel's load play about five times shorter, so Link leaves and arrives in about a second each instead of about five. |
| **Building** | | | | |
| Ultrahand part unlimited | [`ultrahand_parts`](../../totk.ini.example#L1475) | on/off | 1 | Ultrahand part unlimited: keeps taking parts past 21 (the cap is 128). |
| Free Autobuild | [`free_autobuild`](../../totk.ini.example#L1479) | on/off | 0 | Free Autobuild: supplies missing blueprint parts with zero Zonaite cost, even when you have 0 Zonaite. |
| Dream Home Limit++ | [`dream_home`](../../totk.ini.example#L1471) | on/off | 0 | Dream Home Limit++ 2.0 (optional local build input, see docs/mods.md). |
| **Convenience** | | | | |
| Exit to Desktop in the game's menus | [`exit_buttons`](../settings.md#input) | on/off | 0 | Exit to Desktop in the game's own menus, 1.4.3 only. |
| **Visual clutter** | | | | |
| Hide quest hint in speech bubbles | [`hide_dialogue_hint`](../../totk.ini.example#L1545) | on/off | 0 | Hide the red quest icon and its shadow in NPC speech bubbles. |
| Hide item sparkle | [`hide_item_sparkle`](../../totk.ini.example#L1536) | on/off | 0 | Hide item sparkle: the glint on items lying on the ground goes (1 = hidden); the items stay and can still be picked up. |
| **HUD elements** | | | | |
| Hide clock | [`hud_hide_clock`](../../totk.ini.example#L333) | on/off | 0 | Hide the clock (time of day) in the bottom-right corner. |
| Hide weather | [`hud_hide_weather`](../../totk.ini.example#L335) | on/off | 0 | Hide the weather forecast icons next to the clock. |
| Hide minimap | [`hud_hide_minimap`](../../totk.ini.example#L337) | on/off | 0 | Hide the minimap. |
| Hide noise meter | [`hud_hide_noise`](../../totk.ini.example#L339) | on/off | 0 | Hide the noise meter, the gauge of how much noise Link makes. |
| Hide sensor | [`hud_hide_sensor`](../../totk.ini.example#L341) | on/off | 0 | Hide the Purah Pad sensor icon and its pulse. |
| Hide hearts | [`hud_hide_hearts`](../../totk.ini.example#L343) | on/off | 0 | Hide the heart gauge in the top-left corner. |
| Hide temperature gauge | [`hud_hide_temperature`](../../totk.ini.example#L345) | on/off | 0 | Hide the temperature gauge. |
| Hide weapon, shield and material icons | [`hud_hide_gear`](../../totk.ini.example#L347) | on/off | 0 | Hide the d-pad weapon, shield and material icons in the top-left corner. |
| Hide power icon | [`hud_hide_ability`](../../totk.ini.example#L349) | on/off | 0 | Hide the current ability (power) icon by the L button in the top-left corner. |
| **Pickup popups** | | | | |
| Hide rupee popup | [`hide_rupee_popup`](../../totk.ini.example#L357) | on/off | 0 | 1 = the rupee counter does not pop up in the top-right corner when your rupees change. |
| Hide Poe popup | [`hide_poe_popup`](../../totk.ini.example#L359) | on/off | 0 | 1 = the Poe counter does not pop up in the top-right corner when your Poes change, as for rupees. |
| Hide item pickup popup | [`hud_hide_pickup`](../../totk.ini.example#L351) | on/off | 0 | Hide the item name and picture shown after a pickup. |
| Hide all counters | [`hud_hide_counter`](../../totk.ini.example#L353) | on/off | 0 | Hide the top-right counter for everything: rupees, Poes, Korok seeds, keys, points and minigame scores, also in shops. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
