# Display tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[All tabs](../settings-menu.md) · [next tab →](performance.md)

![Display tab](../images/tabs/display.png)

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| Device Preset | [`gpu_index`](../../totk.ini.example#L301) | row | 0 | Which GPU to use: its index in the log, or part of its name. | GPU cost: depends on the chosen adapter — change only on multi-GPU systems to force the discrete GPU. |
| **Window** | | | | | |
| Window mode | [`fullscreen`](../../totk.ini.example#L277) | choice | 0 | Window client area in screen pixels (640x360 to 7680x4320), and fullscreen: 0 a window, 1 borderless over the screen (quick Alt+Tab), exclusive the game takes the screen for itself and gives it back on Alt+Tab; where the driver refuses that, the window stays borderless. | GPU cost: none — change to switch between a window, borderless and exclusive fullscreen. |
| Window Size | [`window_size`](../../totk.ini.example#L276) | choice | 1920x1080 | Window client area in screen pixels (640x360 to 7680x4320), and fullscreen: 0 a window, 1 borderless over the screen (quick Alt+Tab), exclusive the game takes the screen for itself and gives it back on Alt+Tab; where the driver refuses that, the window stays borderless. | GPU cost: none by itself (present scale only; Output resolution sets 3D cost) — change to resize the window. |
| Presentation | [`vk_present`](../../totk.ini.example#L264) | choice | mailbox | Presentation mode: mailbox (default when the driver offers it, vsync otherwise), fifo (vsync), adaptive (vsync that tears the late frame instead of waiting a whole refresh - FIFO_RELAXED, the usual choice with a FreeSync/G-Sync display) or immediate (no vsync at all). | GPU cost: none — VSync prevents tearing; Mailbox lowers latency; Immediate removes sync wait when tearing is OK. |
| Graphics Card | [`gpu_index`](../../totk.ini.example#L301) | choice | 0 | Which GPU to use: its index in the log, or part of its name. | GPU cost: depends on the chosen adapter — change only on multi-GPU systems to force the discrete GPU. |
| **Output and scaling** | | | | | |
| Output Resolution | [`output_res`](../../totk.ini.example#L317) | choice | 1920x1080 | Game resolution: the size the game draws its picture and interface in (1280x720 to 7680x4320). | GPU cost: very high (scales with pixel count; 1440p is 0.44x of 4K, 1080p 0.25x) — lower first when GPU-bound. |
| Hud Width | [`hud_width`](../settings.md#hud_width) | choice | full | HUD width on a game resolution wider than 16:9: full, the default, puts the HUD at the screen's left and right edges; 21:9 keeps it within the middle 21:9 of the screen and 16:9 within the middle 16:9 (the game's own HUD), so the corners of a 32:9 screen stay clear. | GPU cost: none — constrains HUD width on ultrawide screens without changing 3D rendering. |
| Scaling to the window | [`upscaler`](../../totk.ini.example#L360) | choice | fsr | Scaling to the window when it is larger than the game resolution: fsr (AMD FSR 1) or bilinear, and FSR's sharpening from 0 (off) to 100. | GPU cost: tiny (<0.2 ms at 4K) — FSR 1 is sharper than Bilinear when rendering below output resolution. |
| FSR 1 sharpness | [`sharpness`](../../totk.ini.example#L361) | slider | 80 | Scaling to the window when it is larger than the game resolution: fsr (AMD FSR 1) or bilinear, and FSR's sharpening from 0 (off) to 100. | GPU cost: free (part of the FSR 1 upscaling pass) — adjust to taste when FSR 1 is active. |
| Picture shape | [`aspect`](../../totk.ini.example#L366) | choice | fit | Picture shape when the window's shape differs from the game resolution's (a 16:9 picture in a 21:9 fullscreen window): fit, the default, keeps the shape, with black bars at the sides or above and below, so a 16:9 game in a wider window is no longer stretched as it used to be; stretch fills the window. | GPU cost: none — presentation framing only; keep Fit unless you want the image stretched to fill the window. |
| Movie shape | [`movie_aspect`](../../totk.ini.example#L370) | choice | keep | Shape of the pre-rendered movies (16:9) when the game resolution (output_res) is not 16:9: keep, the default, draws them in their own shape with black bars at the sides or above and below; stretch fills the whole picture, as the game does. | GPU cost: none — affects pre-rendered cutscene framing only. |
| **Set on other pages** | | | | | |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
