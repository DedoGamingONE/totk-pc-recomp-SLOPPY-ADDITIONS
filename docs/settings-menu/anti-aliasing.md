# Anti-aliasing tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[← previous tab](lighting.md) · [All tabs](../settings-menu.md) · [next tab →](color.md)

![Anti-aliasing tab](../images/tabs/anti-aliasing.png)

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **Anti-aliasing** | | | | | |
| Game anti-aliasing (FXAA) | [`fxaa`](../../totk.ini.example#L516) | on/off | 1 | The game's own FXAA after the post effects; with DLAA on it is not needed. | GPU cost: very low (~0.1-0.2 ms) — turn Off when using DLAA, SMAA or MSAA to avoid extra blur. |
| Anti-aliasing (SMAA) | [`smaa`](../../totk.ini.example#L525) | choice | off | off, low, medium, high, ultra (runs before HUD) | GPU cost: low (<0.6 ms at 4K with color grading and present on RTX 4090) — best lightweight AA when DLAA is off. |
| Hardware MSAA | [`msaa`](../../totk.ini.example#L527) | choice | off | off, 2x, 4x, 8x (clamped to GPU max samples) | GPU cost: very high (~8.5 ms at 4K 4x on RTX 4090, largest hit in the fork) — prefer DLAA or SMAA unless you have huge headroom. |
| Hardware MSAA | [`msaa`](../../totk.ini.example#L527) | choice | off | off, 2x, 4x, 8x (clamped to GPU max samples) | GPU cost: very high (~8.5 ms at 4K 4x on RTX 4090, largest hit in the fork) — prefer DLAA or SMAA unless you have huge headroom. |
| MSAA shading mode | [`msaa_shading`](../../totk.ini.example#L528) | choice | standard | standard (fast geometric MSAA) or supersample (per-sample SSAA shading) | GPU cost: extreme in Supersample mode (runs fragment shading per sample; 8x SSAA drops 4K RTX 4090 to ~34 fps) — keep Standard. |
| **Supersampling** | | | | | |
| Downscale filter (SSAA) | [`downscaler`](../../totk.ini.example#L530) | choice | lanczos3 | bilinear, catmull_rom, lanczos3 (active when game res > window size) | GPU cost: low (~0.2-0.4 ms when supersampling) — active only when Output resolution exceeds window size; Lanczos3 is sharpest. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
