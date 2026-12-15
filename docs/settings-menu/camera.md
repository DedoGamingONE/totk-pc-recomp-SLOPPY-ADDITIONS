# Camera tab

This tab sits in the **Camera** group of the left rail; **F1** opens the menu.

[← previous tab](color.md) · [All tabs](../settings-menu.md) · [next tab →](free-camera.md)

![Camera tab](../images/tabs/camera.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Game camera** | | | | |
| Field of view | [`fov`](../../totk.ini.example#L343) | slider | 100 | Field of view, in percent of the game's own: 70 to 140, 100 (the default) leaves the camera as it is. |
| Keep the 16:9 width | [`vert_plus`](../../totk.ini.example#L348) | on/off | 0 | Vert+ at a game resolution narrower than 16:9 (16:10, 3:2, 4:3): 1 widens the camera's vertical view so the picture shows as much of the world at the sides as 16:9 does, and more above and below. |
| **First person** | | | | |
| First-person camera | [`first_person`](../../totk.ini.example#L1116) | on/off | 0 | First-person camera (game 1.2.1 and 1.4.3): mounts the camera on Link's live Head bone while roaming, riding, climbing, swimming, gliding or locking on, and yields automatically for bow aim, scope, dialogue, menus and cutscenes. |
| First-person FOV | [`first_person_fov`](../../totk.ini.example#L1118) | slider | 75 | First-person vertical field of view in degrees (45..115; 0 keeps the game's own FOV). |
| Eye height offset | [`first_person_height`](../../totk.ini.example#L1120) | slider | 8 | First-person eye height offset from Link's Head bone in cm (-40..40). |
| Eye forward offset | [`first_person_forward`](../../totk.ini.example#L1123) | slider | 10 | First-person eye forward offset along the horizontal view direction in cm (-25..40); looking down adds up to 15 cm so the view clears the chest. |
| Hide Link in first person | [`first_person_hide_player`](../../totk.ini.example#L1125) | on/off | 1 | Hide Link via the engine's camera-proximity hide while first person is active. |
| **Inventory camera** | | | | |
| Inventory camera | [`inv_cam`](../../totk.ini.example#L1131) | on/off | 0 | Inventory camera (game 1.2.1 and 1.4.3): frames the inventory's Link by the item under the cursor: the middle of the weapon, bow or shield he holds or carries, or the place of the armour piece (head, upper body or legs). |
| Camera glide time | [`inv_cam_transition_ms`](../../totk.ini.example#L1133) | slider | 350 | Time a change of shot takes, in milliseconds (0 cuts at once). |
| Show item after | [`inv_cam_hover_delay`](../../totk.ini.example#L1137) | slider | 10 | Seconds an item stays under the cursor before the camera shows it (0: only on L3). |
| Show items at once | [`inv_cam_auto`](../../totk.ini.example#L1135) | on/off | 0 | Show the item's shot as soon as the cursor reaches it, without L3 or the delay. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
