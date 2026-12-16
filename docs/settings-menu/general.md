# General tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](sound.md) · [All tabs](../settings-menu.md) · [next tab →](advanced.md)

![General tab](../images/tabs/general.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Running** | | | | |
| Fps Limit | [`fps_limit`](../../totk.ini.example#L17) | choice | 60 | Frame rate limit: 30, 40, 45, 60, 72, 80, 90, 120, 144, any integer from 30 to 240, or display (the refresh rate of the window's monitor, at most 240). |
| Frame generation | [`frame_gen`](../settings.md#frame_gen) | choice | off | Frame generation: off, or fsr3 (AMD FSR 3 frame interpolation). |
| Frame queue | [`frame_queue`](../../totk.ini.example#L28) | on/off | 0 | Frame queue: the game starts a frame while the previous one waits for its display time, so a frame that runs long still makes its turn. |
| Console mode | [`operation_mode`](../../totk.ini.example#L671) | choice | docked | System mode reported to the game: docked or handheld. |
| Keep running out of focus | [`assume_focus`](../../totk.ini.example#L274) | on/off | 1 | 1, the default: the game keeps running while you are in another window; the keyboard stays quiet until the window is in front again. |
| Frame rate in the background | [`bg_fps`](../../totk.ini.example#L25) | choice | 0 | Frame limit while another window is in front or the game is minimised: 0 (off, the default) keeps fps_limit, or 10, 15, 20, 30 (5 to 60 here) to save power and leave the desktop the PC. |
| Save commit backups | [`save_backups`](../../totk.ini.example#L1020) | slider | 3 | Automatic save commit backups kept in <profile>/save-backup/ (1 to 50; default 3). |
| Save boot snapshots | [`save_boot_backups`](../../totk.ini.example#L1023) | slider | 10 | Automatic boot save snapshots kept in <profile>/save-backup/ (0 to 50; default 10, 0 turns them off). |
| Link coordinates | [`coords`](../../totk.ini.example#L284) | on/off | off | Live player position (x, y, z) in the top left corner, refreshed five times a second; made for live view support in the updated ZGW companion app map editions. |
| Coordinates feed | [`coords_feed`](../../totk.ini.example#L288) | on/off | 0 | Writes the live player position (x, y, z) five times a second to live-position.json in the port's local app data folder (%LOCALAPPDATA%\TotK Recomp on Windows), for the updated ZGW companion app map editions' Live tab; nothing is drawn on screen. |
| **Language** | | | | |
| Game Lang | [`lang`](../../totk.ini.example#L669) | choice | en-US | Language: a Windows locale such as de-DE, or a Switch code (en-US, ja, zh-Hant, ...). |
| Menu language | [`menu_lang`](../../totk.ini.example#L674) | choice | en | Language of the settings menu and the overlay: en, ru, pt-BR, zh-Hans, de, fr, es, it, nl, ja, ko or vi. |
| **Presence** | | | | |
| Discord Rich Presence | [`discord_rpc`](../../totk.ini.example#L680) | on/off | 0 | Rich Presence: "Playing TotK Recomp" with the play time in your Discord status while the game runs, through the local IPC of a running Discord client. |
| **Menu background** | | | | |
| Menu theme | [`menu_theme`](../../totk.ini.example#L655) | choice | default | Settings menu colour palette: default (black pyramid: charcoal stone on royal blue with gold accents), zonai (deep slate with emerald and gold), sheikah (midnight navy with cyan and amber), blood_moon (obsidian with crimson and warm ivory), light (warm parchment with dark ink), rk (the Ryan Keijzer channel logo: outline black and hair brown with the logo's teal), or custom (your own colours from menu_colors). |
| Background image | [`menu_bg`](../../totk.ini.example#L647) | choice | off | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| Fit | [`menu_bg_fit`](../../totk.ini.example#L648) | choice | cover | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| Darken | [`menu_bg_dim`](../../totk.ini.example#L649) | slider | 40 | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| Blur | [`menu_bg_blur`](../../totk.ini.example#L650) | slider | 0 | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| Menu Font | [`menu_font`](../settings.md#paths-and-files) | choice |  | The font that draws the menu: a .ttf or .otf file from the fonts folder next to totk.exe, by file name (or pick it on the General tab). |
| **Companion** | | | | |
| **Updates** | | | | |
| Automatic updates | [`auto_update`](../../totk.ini.example#L693) | on/off | 0 | 1: each start asks GitHub for a newer release of this port and downloads its small update in the background; the start after that installs it (the setup window rebuilds the game, then starts it again). |
| **Build** | | | | |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
