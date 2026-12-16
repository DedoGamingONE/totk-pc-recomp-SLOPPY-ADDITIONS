# Lighting tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[← previous tab](screen.md) · [All tabs](../settings-menu.md) · [next tab →](anti-aliasing.md)

![Lighting tab](../images/tabs/lighting.png)

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **Shadows** | | | | | |
| Shadow Resolution | [`shadow_res`](../../totk.ini.example#L429) | choice | game | Sun shadow map size: game (the game's own, which changes with the view and drops to about 400 near the ground, so leaf shadows look blocky and jump) or a fixed 256, 512, 768, 1024, 1536 or 2048. | GPU cost: moderate (higher fixed map sizes cost more shadow fill and VRAM) — 1024-2048 fixes blocky close shadows on mid/high GPUs. |
| Shadow Scale | [`shadow_scale`](../../totk.ini.example#L435) | choice | 1 | Shadow map resolution: the game's sun cascades are 960x960 (and its static shadow maps 1440 and 720) whatever the game resolution; 2 to 4 draws them that many times larger on each side, for sharper shadows. | GPU cost: moderate to high (2x is 4x shadow pixels, 4x is 16x) — 2x is the sweet spot; avoid 3x-4x on handhelds or 8 GB GPUs. |
| Shadow Range | [`shadow_range`](../../totk.ini.example#L438) | choice | 100 | Sun shadow cascade range in percent of the game's (its cascades end at 20, 40, 80 and 160 m), 50 to 400: higher moves the steps where shadows turn softer further away, and spreads the shadow map over more ground. | GPU cost: low (same shadow map stretched further, slightly more caster draws) — raise to push cascade seams further out. |
| Soft shadows | [`pcss`](../../totk.ini.example#L467) | slider | 0 | Soft sun shadows (PCSS), percent of the default penumbra width (0 to 200; 0 = the game's own four-tap filter): sharp where an object meets the ground and softer the further its shadow falls. | GPU cost: moderate (~0.5-1.5 ms at 4K) — adds distance-soft sun shadows; leave 0 on handhelds or if GPU-bound. |
| Contact shadows | [`contact_shadows`](../../totk.ini.example#L462) | slider | 0 | Screen-space contact shadows, strength in percent (0 = off): after the game lights its scene, each pixel traces a short way toward the sun through the depth buffer and darkens where something close blocks it, adding the small shadows at feet, under stones and in grass that the shadow maps miss. | GPU cost: low to moderate (~0.3-0.8 ms at 4K) — adds fine foot/grass shadows; keep Off on low-power GPUs. |
| **Ambient occlusion** | | | | | |
| Ambient occlusion (XeGTAO) | [`gtao_quality`](../../totk.ini.example#L531) | choice | off | off, low, medium, high, ultra | GPU cost: ~1.0 ms at 4K full-res (RTX 4090) — leave Off on handhelds; Medium/High adds depth in corners and foliage. |
| GTAO strength | [`gtao_strength`](../../totk.ini.example#L532) | slider | 100 | 0 to 200 % | GPU cost: none (tunes the active XeGTAO pass) — adjust strength or radius to taste once XeGTAO is enabled. |
| GTAO world radius | [`gtao_radius`](../../totk.ini.example#L533) | slider | 1.0 | 0.2 to 3.0 m | GPU cost: none (tunes the active XeGTAO pass) — adjust strength or radius to taste once XeGTAO is enabled. |
| **Screen-space reflections** | | | | | |
| Screen-space reflections (SSR) | [`ssr_quality`](../../totk.ini.example#L543) | choice | off | off, low, medium, high | GPU cost: heavy (~3.7 ms at 4K together with SSGI on RTX 4090) — keep Off on handhelds/mid GPUs; lower first if FPS drops. |
| SSR strength | [`ssr_strength`](../../totk.ini.example#L544) | slider | 65 | 0 to 100 % | GPU cost: none (tunes the active SSR pass) — adjust reflection intensity once SSR is enabled. |
| **Screen-space global illumination** | | | | | |
| Screen-space GI (SSGI) | [`ssgi_quality`](../../totk.ini.example#L545) | choice | off | off, low, medium, high | GPU cost: heavy (~3.7 ms at 4K together with SSR on RTX 4090) — high GPU hit; keep Off unless you have strong GPU headroom. |
| SSGI bounce intensity | [`ssgi_bounce`](../../totk.ini.example#L546) | slider | 100 | 0 to 200 % | GPU cost: none (tunes the active SSGI pass) — adjust bounce intensity once SSGI is enabled. |
| **Atmosphere** | | | | | |
| Sun rays | [`sun_shafts`](../../totk.ini.example#L552) | slider | 0 | Sun shafts, strength in percent (0 = off): beams of light and shade in the air where trees, cliffs and clouds stand in front of the sun. | GPU cost: tiny (~0.05 ms on a fast GPU) — worked out at a quarter of the game's resolution. |
| Light beams | [`light_beams`](../../totk.ini.example#L557) | slider | 0 | Light beams, strength in percent (0 = off): sunlight made visible in the air where trees, cliffs and roofs shade part of it, worked out from the game's own shadow maps at a quarter of the scene's size. | GPU cost: low — worked out at a quarter of the game's resolution. |
| Motion blur | [`motion_blur`](../../totk.ini.example#L562) | slider | 0 | Camera motion blur, in percent of the way the picture moved between two frames (0 = off, 50 = a film camera's half-open shutter): the world blurs along the camera's movement in turns and fast runs. | GPU cost: tiny (~0.07 ms on a fast GPU) — two passes at the game's resolution. |
| **Hardware ray tracing** | | | | | |
| Hardware ray tracing (broken) | [`hwrt`](../../totk.ini.example#L566) | choice | off | off, rtao, shadows, both (requires restart; zero overhead when off) | GPU cost: ~1.6 ms at 4K (RTX 4090), but shadows still flicker in 1.4.3 — leave Off for normal play. |
| Hardware RT strength | [`hwrt_strength`](../../totk.ini.example#L567) | slider | 100 | 0 to 150 % (live) | GPU cost: none (tunes the active hardware RT pass) — applies only while Hardware ray tracing is enabled. |
| RT shadow softness | [`hwrt_softness`](../../totk.ini.example#L568) | slider | 35 | 0 to 100 % sun penumbra softness (live) | GPU cost: none (tunes the active hardware RT pass) — applies only while Hardware ray tracing is enabled. |
| RT world static cache | [`rt_static_cache`](../../totk.ini.example#L596) | on/off | 1 | 1=persistent 64 m world-space static BLAS cell cache for behind-camera RT geometry (live) | GPU cost: saves CPU/BLAS build cost (uses extra VRAM) — keep On whenever Hardware ray tracing is enabled. |
| Hardware ray tracing (broken) | [`hwrt`](../../totk.ini.example#L566) | choice | off | off, rtao, shadows, both (requires restart; zero overhead when off) | GPU cost: ~1.6 ms at 4K (RTX 4090), but shadows still flicker in 1.4.3 — leave Off for normal play. |
| **Style** | | | | | |
| Cel shading | [`cel_shading`](../../totk.ini.example#L529) | on/off | 1 | Cel shading (1 = on, the game's stylized toon shading; 0 = off, smooth PBR lighting). | GPU cost: none — artistic toggle only; turn Off only if you want smooth non-toon shading. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
