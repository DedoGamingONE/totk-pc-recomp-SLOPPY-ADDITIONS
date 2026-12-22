# Inventory+ tab

This tab sits in the **Play** group of the left rail; **F1** opens the menu.

[← previous tab](quality-of-life.md) · [All tabs](../settings-menu.md) · [next tab →](controls.md)

![Inventory+ tab](../images/tabs/inventory.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| Inventory+ | [`inventory_plus`](../../totk.ini.example#L1422) | on/off | 1 | Inventory+ (menu page Inventory+): one switch over the inventory options below (inv_cam, durability_numbers, fast_quick_menu, mute_pouch_full_cue, full_set_bonus, armor_sets, armor_browser, armor_preview). |
| **Inventory camera** | | | | |
| Inventory camera | [`inv_cam`](../../totk.ini.example#L1428) | on/off | 0 | Inventory camera (game 1.2.1 and 1.4.3): frames the inventory's Link by the item under the cursor: the middle of the weapon, bow or shield he holds or carries, or the armour piece he has on in that slot, by its own size. |
| Camera glide time | [`inv_cam_transition_ms`](../../totk.ini.example#L1430) | slider | 350 | Time a change of shot takes, in milliseconds (0 cuts at once). |
| Show item after | [`inv_cam_hover_delay`](../../totk.ini.example#L1434) | slider | 10 | Seconds an item stays under the cursor before the camera shows it (0: only on L3). |
| Show items at once | [`inv_cam_auto`](../../totk.ini.example#L1432) | on/off | 0 | Show the item's shot as soon as the cursor reaches it, without L3 or the delay. |
| Head armor zoom | [`inv_cam_head_zoom`](../../totk.ini.example#L1437) | slider | 100 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Head armor height | [`inv_cam_head_height`](../../totk.ini.example#L1438) | slider | 0 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Body armor zoom | [`inv_cam_body_zoom`](../../totk.ini.example#L1439) | slider | 100 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Body armor height | [`inv_cam_body_height`](../../totk.ini.example#L1440) | slider | 0 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Leg armor zoom | [`inv_cam_legs_zoom`](../../totk.ini.example#L1441) | slider | 100 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| Leg armor height | [`inv_cam_legs_height`](../../totk.ini.example#L1442) | slider | 0 | Armour shots: zoom in percent (50 to 200, higher is closer) and how far above or below the middle of the piece the camera points, in centimetres (-40 to 40), for head, body and leg armour. |
| **Inventory layout** | | | | |
| Layout | [`ui_layout`](../settings.md#automated-tests-and-test-hooks) | choice |  | Layout of the game's own menus (game 1.2.1 and 1.4.3): the name of a preset, a file <name>.txt in the folder layouts of the save profile, that moves and resizes panels such as the inventory's item grid. |
| **Quick-select menus** | | | | |
| Durability numbers | [`durability_numbers`](../settings.md#durability_numbers) | on/off | 0 | Durability numbers: while the weapon, bow or shield quick-select is open, the hovered item's remaining uses are drawn above the selection frame (hidden while the strip slides). |
| Faster quick menus | [`fast_quick_menu`](../settings.md#fast_quick_menu) | on/off | 0 | Faster quick menus: the weapon, bow, shield and material menus open without their opening animation, and they and the ability wheel close as soon as the d-pad is let go, without waiting for the equip to finish, close to Breath of the Wild's speed. |
| Mute pouch-full cue | [`mute_pouch_full_cue`](../../totk.ini.example#L861) | on/off | 0 | Mute the refusal sound when an item cannot be picked up because its pouch is full (1 = muted), the weapon, bow and shield pouches included. |
| **Armor** | | | | |
| Set bonus needs | [`full_set_bonus`](../settings.md#full_set_bonus) | choice | 0 | Set bonus needs: how far each of the three pieces of a series must be upgraded for its set bonus. |
| Try on armor | [`armor_preview`](../settings.md#automated-tests-and-test-hooks) | on/off | 0 | Try on armour: on the armour tab the inventory's Link shows the piece under the cursor, or the set or piece picked in the armor browser's rows, before it is equipped. |
| Armor browser | [`armor_browser`](../settings.md#automated-tests-and-test-hooks) | on/off | 0 | Armor browser groups owned pieces by series in Inventory+ and searches names and effects. |
| Armor sets | [`armor_sets`](../settings.md#armor_sets) | on/off | 0 | Armor sets: what Link wears (head, body, legs) is saved as one of up to 50 sets in the menu (Inventory+ > Armor). |
| **Quick sets (next-set key)** | | | | |
| **More sets** | | | | |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
