# Controls tab

This tab sits in the **Play** group of the left rail; **F1** opens the menu.

[← previous tab](quality-of-life.md) · [All tabs](../settings-menu.md) · [next tab →](keybinds.md)

![Controls tab](../images/tabs/controls.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Controller** | | | | |
| Gamepad only | [`gamepad_only`](../settings.md#input) | on/off | 0 | Ignore physical keyboard and mouse gameplay input while a gamepad is connected. |
| Button layout | [`pad_layout`](../../totk.ini.example#L902) | choice | auto | Which gamepad button is Switch A: nintendo (by position: east A, south B, west Y, north X), xbox (south A, east B, west X, north Y, as an Xbox pad labels them; cross A on a PlayStation pad), western (south A, east B as with xbox, west Y, north X as on a Switch: attack on the left button, X on Xbox and square on PlayStation) or auto (nintendo for a pad with Nintendo labels, xbox for the others). |
| Button prompts | [`prompts`](../../totk.ini.example#L914) | choice | nintendo | The buttons the game's prompts show: nintendo (the game's own), xbox (LB RB LT RT, Menu, View and a d-pad cross, and A B X Y as labelled on the button pad_layout presses: with nintendo, A shows as B and X as Y; with western, X shows as Y), playstation (○ × △ □, L1 R1 L2 R2, Options and Share, on the button pad_layout presses: with nintendo, A shows as ○; with western, Y shows as □), or pc (the key or mouse button the keyboard defaults press each button with: E, Shift, Space, left click, Q, R, right click, F, Tab, M, 1 to 4, W A S D, Ctrl, C, and the mouse for the right stick, whatever pad_layout). |
| **Analog sticks** | | | | |
| Left stick dead zone | [`lstick_deadzone`](../../totk.ini.example#L924) | slider | 8 | The dead zone of one stick, in place of stick_deadzone for that stick (0 to 50; unset = stick_deadzone). |
| Right stick dead zone | [`rstick_deadzone`](../../totk.ini.example#L925) | slider | 8 | The dead zone of one stick, in place of stick_deadzone for that stick (0 to 50; unset = stick_deadzone). |
| Stick camera speed | [`stick_sens`](../../totk.ini.example#L921) | slider | 1 | Right-stick camera speed (0.1 to 3): multiplies the game's own camera turn rates, top speed included, at each of the five camera sensitivities in the game's Options. |
| **Motion and rumble** | | | | |
| Motion controls | [`motion`](../../totk.ini.example#L849) | on/off | 1 | Gamepad motion controls (0 = off) and vibration (0 = off). |
| Gyro bias calibration | [`gyro_calibration`](../../totk.ini.example#L855) | on/off | 1 | Gyro bias calibration (1 = on): the Controls tab's "Calibrate gyro" row measures the controller's resting drift over two seconds and subtracts it from the gyro readings, which removes the yaw drift; an attempt where the controller moved is rejected and the row says so. |
| Gyro drift learning at rest | [`gyro_auto_bias`](../../totk.ini.example#L861) | on/off | 0 | Gyro drift at rest (1 = on, off by default): whenever the controller lies still (on a table, not held) for half a second, the game learns the drift left in its gyro, after the calibration above if there is one, and subtracts it, as the Switch's hid service does for its own controllers. |
| Upright aim on a tilted handheld | [`gyro_roll_free`](../../totk.ini.example#L867) | on/off | 0 | Upright aim on a tilted handheld (1 = on, off by default): the game splits motion aiming into up/down and sideways by gravity, so on a handheld held rolled (one grip lower) tilting the screen up or down also moves the aim sideways. |
| Vibration strength | [`rumble_strength`](../../totk.ini.example#L879) | slider | 130 | Rumble strength in percent (0 to 300; 0 = off) and the exponent on the amplitude (0.2 to 1.5; lower = weak pulses stronger, 1 = linear). |
| Vibration curve | [`rumble_curve`](../../totk.ini.example#L880) | slider | 0.6 | Rumble strength in percent (0 to 300; 0 = off) and the exponent on the amplitude (0.2 to 1.5; lower = weak pulses stronger, 1 = linear). |
| Trigger vibration (Xbox) | [`rumble_triggers`](../../totk.ini.example#L881) | on/off | 0 | Rumble strength in percent (0 to 300; 0 = off) and the exponent on the amplitude (0.2 to 1.5; lower = weak pulses stronger, 1 = linear). |
| HD rumble (Switch controllers) | [`rumble_hd`](../../totk.ini.example#L885) | on/off | 1 | HD rumble: a Switch Pro Controller or a single Joy-Con plays the game's own vibration (both bands, with their frequencies), as on the Switch; rumble_strength scales it, 130 being the Switch's own strength, and rumble_curve does not apply. |
| **Mouse and pointer** | | | | |
| Mouse camera | [`mouse_mode`](../../totk.ini.example#L929) | choice | direct | Mouse camera mode: direct (default) or stick. |
| Mouse capture | [`mouse_camera`](../../totk.ini.example#L983) | choice | on | Mouse camera: on (the default) turns the camera with the mouse and keeps the cursor inside the window while it is in front; off never captures the cursor and has no mouse camera, whatever mouse_sens and the gameplay tweaks ask, so the pointer stays free for other programs (a companion app beside the game); auto frees the cursor while the gamepad is in use and captures it again on a key press or a click in the window (that click does not reach the game; moving the mouse alone does not capture it). |
| Mouse camera sensitivity | [`mouse_sens`](../../totk.ini.example#L991) | slider | 1 | Mouse camera sensitivity (0 to 10; 0 = no mouse camera and no cursor capture). |
| Mouse in the game's menus | [`menu_cursor`](../../totk.ini.example#L934) | on/off | 1 | The mouse in the game's menus, 1.4.3 only (title, inventory, System tab, Options, shops, dialogue choices): while a menu has the game's focus box the pointer shows, the item under it takes the focus, a left click is A on it and a right click is B. |
| Left click on the map | [`map_click`](../../totk.ini.example#L938) | on/off | 0 | The left mouse button on the Purah Pad's map, 1.4.3 only. |
| Clicks in dialogue | [`dialogue_click`](../../totk.ini.example#L945) | on/off | 0 | The mouse buttons in dialogue, 1.4.3 only. |
| Game pointer | [`pointer_image`](../../totk.ini.example#L949) | on/off | 0 | The mouse pointer over the game window while the cursor is not captured (the game's menus, the settings menu, after Esc). |
| **Gameplay tweaks** | | | | |
| Gameplay tweaks | [`gameplay_tweaks_enabled`](../../totk.ini.example#L1190) | on/off | 0 |  |
| Ultrahand wheel rotation | [`gameplay_ultrahand_rotate`](../../totk.ini.example#L1191) | on/off | 1 |  |
| Ultrahand C rotation axis | [`gameplay_ultrahand_c_axis`](../../totk.ini.example#L1192) | on/off | 1 |  |
| Ultrahand rotation sensitivity | [`gameplay_rotation_sensitivity`](../../totk.ini.example#L1200) | slider | 1 |  |
| Ultrahand wheel distance | [`gameplay_ultrahand_distance`](../../totk.ini.example#L1193) | on/off | 1 |  |
| Ultrahand distance sensitivity | [`gameplay_distance_sensitivity`](../../totk.ini.example#L1201) | slider | 1 |  |
| Weapon wheel selection | [`gameplay_weapon_wheel`](../../totk.ini.example#L1194) | on/off | 1 |  |
| Weapon wheel sensitivity | [`gameplay_weapon_sensitivity`](../../totk.ini.example#L1195) | slider | 1 |  |
| Quick menu wheel selection | [`gameplay_item_wheel`](../../totk.ini.example#L1196) | on/off | 1 |  |
| Quick menu wheel sensitivity | [`gameplay_item_sensitivity`](../../totk.ini.example#L1202) | slider | 1 |  |
| Quick menu A / D navigation | [`gameplay_item_ad`](../../totk.ini.example#L1197) | on/off | 1 |  |
| Smooth map zoom | [`gameplay_map_zoom`](../../totk.ini.example#L1198) | on/off | 1 |  |
| Map zoom sensitivity | [`gameplay_map_zoom_sensitivity`](../../totk.ini.example#L1199) | slider | 1 |  |
| **DualSense (PS5)** | | | | |
| Adaptive triggers | [`dualsense_triggers`](../settings.md#dualsense) | on/off | 0 | DualSense adaptive triggers (PS5 DualSense only; no effect on Xbox, Switch or other controllers). |
| Adaptive trigger strength | [`dualsense_trigger_strength`](../settings.md#dualsense) | slider | 70 | DualSense adaptive trigger resistance strength in percent (0 to 100; 0 turns off resistance). |
| Lightbar colour | [`dualsense_led`](../settings.md#dualsense) | choice | default | DualSense lightbar colour (PS5 DualSense only): default leaves the controller LED untouched; off turns it off; green, blue, gold or crimson sets the lightbar colour. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
