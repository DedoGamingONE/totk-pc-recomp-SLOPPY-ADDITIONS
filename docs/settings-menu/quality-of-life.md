# Quality of life tab

This tab sits in the **Extras** group of the left rail; **F1** opens the menu.

[← previous tab](cheats.md) · [All tabs](../settings-menu.md)

![Quality of life tab](../images/tabs/quality-of-life.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Ultrahand part unlimited | [`ultrahand_parts`](../../totk.ini.example#L1199) | on/off | 1 | Ultrahand part unlimited: keeps taking parts past 21 (the cap is 128). |
| Dream Home Limit++ | [`dream_home`](../../totk.ini.example#L1195) | on/off | 0 | Dream Home Limit++ 2.0 (optional local build input, see docs/mods.md). |
| Durability numbers | [`durability_numbers`](../settings.md#durability_numbers) | on/off | 0 | Durability numbers: while the weapon, bow or shield quick-select is open, the hovered item's remaining uses are drawn above the selection frame (hidden while the strip slides). |
| Travel to map stamps | [`map_travel`](../settings.md#map_travel) | on/off | 0 | Travel to map stamps: on the map, hold the left stick click (Left Ctrl) and press A on a stamp or pin to fast-travel there with the game's own warp; Link is set down on the ground below it (a sky island's top, the surface or the Depths floor, by the stamp's map layer). |
| Descend | [`descend`](../settings.md#descend) | on/off | 1 | Descend: while aiming Ascend, a click of the left stick aims down instead, through the roof, floor or ground under Link to the open space below it (Depths over a route down to the Depths). |
| Hide quest hint in speech bubbles | [`hide_dialogue_hint`](../../totk.ini.example#L1221) | on/off | 0 | Hide the red quest icon and its shadow in NPC speech bubbles. |
| Hide item sparkle | [`hide_item_sparkle`](../../totk.ini.example#L1218) | on/off | 0 | Hide item sparkle: the glint on items lying on the ground goes (1 = hidden); the items stay and can still be picked up. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
