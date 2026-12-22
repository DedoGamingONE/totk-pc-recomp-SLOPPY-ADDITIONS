# General tab

This tab sits in the **System** group of the left rail; **F1** opens the menu.

[← previous tab](cheats.md) · [All tabs](../settings-menu.md) · [next tab →](companion.md)

![General tab](../images/tabs/general.png)

| Row | ini key | Control | Default | What it does |
|---|---|---|---|---|
| **Language** | | | | |
| Game language | [`lang`](../../totk.ini.example#L779) | choice | en-US | Language: a Windows locale such as de-DE, or a Switch code (en-US, ja, zh-Hant, ...). |
| Menu language | [`menu_lang`](../../totk.ini.example#L785) | choice | en | Language of the settings menu and the overlay: en, ru, pt-BR, zh-Hans, de, fr, es, it, nl, ja, ko or vi, or the @language of a translation file in the lang folder (docs/translating.md). |
| **Community translations** | | | | |
| **Menu background** | | | | |
| Menu theme | [`menu_theme`](../../totk.ini.example#L765) | choice | default | Settings menu colour palette: default (black pyramid: charcoal stone on royal blue with gold accents), zonai (deep slate with emerald and gold), sheikah (midnight navy with cyan and amber), blood_moon (obsidian with crimson and warm ivory), light (warm parchment with dark ink), rk (the Ryan Keijzer channel logo: outline black and hair brown with the logo's teal), or custom (your own colours from menu_colors). |
| Background image | [`menu_bg`](../../totk.ini.example#L757) | choice | off | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| Fit | [`menu_bg_fit`](../../totk.ini.example#L758) | choice | cover | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| Darken | [`menu_bg_dim`](../../totk.ini.example#L759) | slider | 40 | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| Blur | [`menu_bg_blur`](../../totk.ini.example#L760) | slider | 0 | Settings menu background: a picture of your own behind the menu (F1 / Esc) while it is open. |
| Menu font | [`menu_font`](../settings.md#paths-and-files) | choice |  | The font that draws the menu: a .ttf or .otf file from the fonts folder next to totk.exe, by file name (or pick it on the General tab). |
| **Running** | | | | |
| Keep running out of focus | [`assume_focus`](../../totk.ini.example#L281) | on/off | 1 | 1, the default: the game keeps running while you are in another window; the keyboard stays quiet until the window is in front again. |
| **Integrations** | | | | |
| Discord Rich Presence | [`discord_rpc`](../../totk.ini.example#L791) | on/off | 0 | Rich Presence: "Playing TotK Recomp" with the play time in your Discord status while the game runs, through the local IPC of a running Discord client. |
| **Updates** | | | | |
| Automatic updates | [`auto_update`](../../totk.ini.example#L807) | on/off | 0 | 1: each start asks GitHub for a newer release of this port and downloads its small update in the background; the start after that installs it (the setup window rebuilds the game, then starts it again). |
| **Build** | | | | |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
