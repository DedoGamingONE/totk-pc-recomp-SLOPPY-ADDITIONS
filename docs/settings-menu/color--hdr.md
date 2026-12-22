# Color & HDR tab

This tab sits in the **Graphics** group of the left rail; **F1** opens the menu.

[← previous tab](materials.md) · [All tabs](../settings-menu.md) · [next tab →](gameplay--saves.md)

![Color & HDR tab](../images/tabs/color--hdr.png)

| Row | ini key | Control | Default | What it does | GPU cost |
|---|---|---|---|---|---|
| **HDR output** | | | | | |
| HDR output | [`hdr`](../../totk.ini.example#L769) | on/off | 0 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). | GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen. |
| Peak brightness | [`hdr_peak_nits`](../../totk.ini.example#L770) | slider | 1000 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). | GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen. |
| Game brightness | [`hdr_game_nits`](../../totk.ini.example#L771) | slider | 203 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). | GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen. |
| HUD and menu brightness | [`hdr_ui_nits`](../../totk.ini.example#L772) | slider | 203 | HDR output: hdr = 1 sends the picture as HDR10 (needs HDR on in Windows, "Use HDR", or a Wayland compositor with colour management; without it the picture stays SDR). | GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen. |
| Highlight hue correction | [`hdr_hue`](../../totk.ini.example#L775) | slider | 70 | Highlight hue correction in percent (0 to 100): bright colours such as fire turn towards white as in the game's SDR picture, matching the light they cast; 0 keeps them fully saturated. | GPU cost: near-zero (uses a 10-bit PQ swapchain) — enable only on an HDR display; tune peak/paper-white nits to match your screen. |
| **Status** | | | | | |
| Bypass grade (A/B) | [`color_bypass`](../../totk.ini.example#L399) | on/off | 0 | Last selected profile. | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| **Presets** | | | | | |
| Color profile | [`color_preset`](../../totk.ini.example#L398) | choice | default | Last selected profile. | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| **Tone curve** | | | | | |
| Tonemap curve | [`color_curve`](../../totk.ini.example#L405) | choice | game | game, filmic, agx | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Use game's built-in color grade | [`color_game_grade`](../../totk.ini.example#L406) | on/off | 1 | 1 = apply the game's built-in saturation grade, 0 = bypass | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Exposure (scene) | [`color_sdr_exposure`](../../totk.ini.example#L409) | slider | 0 | -2.0 to 2.0 EV (scene-linear) | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Temperature (scene) | [`color_sdr_scene_temp`](../../totk.ini.example#L410) | slider | 0 | -50 to 50 (scene-linear white balance) | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Tint (scene) | [`color_sdr_scene_tint`](../../totk.ini.example#L411) | slider | 0 | -50 to 50 (scene-linear green/magenta tint) | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Exposure (scene) | [`color_hdr_exposure`](../../totk.ini.example#L472) | slider | 0 | HDR profile parity (-2.0 to 2.0 EV) | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Temperature (scene) | [`color_hdr_temp`](../../totk.ini.example#L473) | slider | 0 | -50 to 50 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Tint (scene) | [`color_hdr_tint`](../../totk.ini.example#L474) | slider | 0 | -50 to 50 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| **Tone** | | | | | |
| Black point | [`color_sdr_black`](../../totk.ini.example#L412) | slider | 0 | -10 to 20 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| White point | [`color_sdr_white`](../../totk.ini.example#L413) | slider | 100 | 80 to 110 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Contrast | [`color_sdr_contrast`](../../totk.ini.example#L414) | slider | 100 | 50 to 200 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Contrast pivot | [`color_sdr_pivot`](../../totk.ini.example#L415) | slider | 0.50 | 0.30 to 0.70 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Shadows | [`color_sdr_shadows`](../../totk.ini.example#L416) | slider | 0 | -50 to 50 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Highlights | [`color_sdr_highlights`](../../totk.ini.example#L417) | slider | 0 | -50 to 50 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| S-curve | [`color_sdr_scurve`](../../totk.ini.example#L418) | slider | 0 | 0 to 100 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Gamma | [`color_sdr_gamma`](../../totk.ini.example#L419) | slider | 1.00 | 0.50 to 2.00 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Brightness | [`color_sdr_brightness`](../../totk.ini.example#L420) | slider | 0 | -30 to 30 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Contrast | [`color_hdr_contrast`](../../totk.ini.example#L475) | slider | 100 | 50 to 200 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Contrast pivot | [`color_hdr_pivot`](../../totk.ini.example#L476) | slider | 0.50 | 0.30 to 0.70 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Gamma | [`color_hdr_gamma`](../../totk.ini.example#L477) | slider | 1.00 | 0.50 to 2.00 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| **Color** | | | | | |
| Saturation | [`color_sdr_saturation`](../../totk.ini.example#L423) | slider | 100 | 0 to 200 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Vibrance | [`color_sdr_vibrance`](../../totk.ini.example#L424) | slider | 0 | -100 to 100 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Chroma | [`color_sdr_chroma`](../../totk.ini.example#L425) | slider | 100 | 0 to 200 %: OkLab chroma, same hue and lightness, eased into the gamut | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Hue shift | [`color_sdr_hue`](../../totk.ini.example#L426) | slider | 0 | -30 to 30 deg | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Temperature (trim) | [`color_sdr_temp`](../../totk.ini.example#L421) | slider | 0 | -50 to 50 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Tint (trim) | [`color_sdr_tint`](../../totk.ini.example#L422) | slider | 0 | -50 to 50 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Red gain | [`color_sdr_gain_r`](../../totk.ini.example#L427) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Green gain | [`color_sdr_gain_g`](../../totk.ini.example#L428) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Blue gain | [`color_sdr_gain_b`](../../totk.ini.example#L429) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Monochrome | [`color_sdr_mono`](../../totk.ini.example#L430) | on/off | 0 | 0 or 1 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Saturation | [`color_hdr_saturation`](../../totk.ini.example#L478) | slider | 100 | 0 to 200 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Vibrance | [`color_hdr_vibrance`](../../totk.ini.example#L479) | slider | 0 | -100 to 100 % | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Chroma | [`color_hdr_chroma`](../../totk.ini.example#L480) | slider | 100 | 0 to 200 %: OkLab chroma, same hue and lightness | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Hue shift | [`color_hdr_hue`](../../totk.ini.example#L481) | slider | 0 | -30 to 30 deg | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Red gain | [`color_hdr_gain_r`](../../totk.ini.example#L482) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Green gain | [`color_hdr_gain_g`](../../totk.ini.example#L483) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Blue gain | [`color_hdr_gain_b`](../../totk.ini.example#L484) | slider | 1.00 | 0.80 to 1.20 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| Monochrome | [`color_hdr_mono`](../../totk.ini.example#L485) | on/off | 0 | 0 or 1 | GPU cost: very low (<0.6 ms at 4K for the whole color grading + SMAA + present pass on RTX 4090) — adjust freely. |
| **Colour ranges** | | | | | |
| Red hue | [`color_red_hue`](../../totk.ini.example#L452) | slider | 0 | Colour ranges (SDR only): the hue and strength of one colour at a time, blended into its neighbours; brightness and greys stay. | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Red saturation | [`color_red_sat`](../../totk.ini.example#L453) | slider | 100 | 0 to 200 %: 0 removes this colour | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Yellow hue | [`color_yellow_hue`](../../totk.ini.example#L454) | slider | 0 | -45 to 45 deg | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Yellow saturation | [`color_yellow_sat`](../../totk.ini.example#L455) | slider | 100 | 0 to 200 % | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Green hue | [`color_green_hue`](../../totk.ini.example#L456) | slider | 0 | -45 to 45 deg | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Green saturation | [`color_green_sat`](../../totk.ini.example#L457) | slider | 100 | 0 to 200 % | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Cyan hue | [`color_cyan_hue`](../../totk.ini.example#L458) | slider | 0 | -45 to 45 deg | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Cyan saturation | [`color_cyan_sat`](../../totk.ini.example#L459) | slider | 100 | 0 to 200 % | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Blue hue | [`color_blue_hue`](../../totk.ini.example#L460) | slider | 0 | -45 to 45 deg | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Blue saturation | [`color_blue_sat`](../../totk.ini.example#L461) | slider | 100 | 0 to 200 % | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Magenta hue | [`color_magenta_hue`](../../totk.ini.example#L462) | slider | 0 | -45 to 45 deg | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| Magenta saturation | [`color_magenta_sat`](../../totk.ini.example#L463) | slider | 100 | 0 to 200 % | GPU cost: tiny (one step in the existing color pass, skipped while every range is neutral) — safe on any GPU. |
| **Split toning and fade** | | | | | |
| Shadow tint | [`color_split_shadows`](../../totk.ini.example#L466) | slider | 0 | Split toning (SDR only): one tint for the dark parts of the picture, one for the bright ones. | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Shadow colour | [`color_split_shadow_hue`](../../totk.ini.example#L467) | slider | 220 | 0 to 360 deg: its colour | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Highlight tint | [`color_split_highlights`](../../totk.ini.example#L468) | slider | 0 | 0 to 100 %: strength of the highlight tint; 0 off | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Highlight colour | [`color_split_highlight_hue`](../../totk.ini.example#L469) | slider | 40 | 0 to 360 deg: its colour | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Tint balance | [`color_split_balance`](../../totk.ini.example#L470) | slider | 0 | -100 to 100: below 0 the midtones take the shadow tint, above 0 the highlight one | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Fade | [`color_fade`](../../totk.ini.example#L471) | slider | 0 | 0 to 100 %: lifts black to grey like an old print (SDR only) | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| **3D LUT (.cube)** | | | | | |
| 3D LUT (.cube) | [`color_lut`](../../totk.ini.example#L431) | choice | none | filename inside color-luts/ (.cube 33^3 or 65^3) | GPU cost: tiny (one 3D texture lookup in the existing color pass) — Tetrahedral is slightly smoother than Trilinear at near-zero cost. |
| LUT strength | [`color_lut_strength`](../../totk.ini.example#L432) | slider | 100 | 0 to 100 % | GPU cost: tiny (one 3D texture lookup in the existing color pass) — Tetrahedral is slightly smoother than Trilinear at near-zero cost. |
| LUT interpolation | [`color_lut_interp`](../../totk.ini.example#L433) | choice | tetrahedral | tetrahedral or trilinear | GPU cost: tiny (one 3D texture lookup in the existing color pass) — Tetrahedral is slightly smoother than Trilinear at near-zero cost. |
| **Clarity** | | | | | |
| Clarity | [`color_clarity`](../../totk.ini.example#L434) | slider | 0 | 0 to 100 % | GPU cost: low (~0.2-0.4 ms when above 0%; larger radius samples more pixels) — leave 0% on weak GPUs if you want max FPS. |
| Clarity radius | [`color_clarity_radius`](../../totk.ini.example#L435) | slider | 2.0 | 1.0 to 8.0 px | GPU cost: low (~0.2-0.4 ms when above 0%; larger radius samples more pixels) — leave 0% on weak GPUs if you want max FPS. |
| Clarity threshold | [`color_clarity_thresh`](../../totk.ini.example#L436) | slider | 5 | 0 to 20 % | GPU cost: low (~0.2-0.4 ms when above 0%; larger radius samples more pixels) — leave 0% on weak GPUs if you want max FPS. |
| Clarity limit | [`color_clarity_limit`](../../totk.ini.example#L437) | slider | 18 | 1 to 18 %: the most clarity changes a pixel; lower avoids halos on strong edges | GPU cost: low (~0.2-0.4 ms when above 0%; larger radius samples more pixels) — leave 0% on weak GPUs if you want max FPS. |
| **Automatic colour correction** | | | | | |
| Auto black point | [`color_auto_black`](../../totk.ini.example#L439) | slider | 0 | Automatic colour correction (SDR only): measured each frame and eased over color_auto_time seconds. | GPU cost: tiny (one small measuring pass of ~9,000 samples a frame) — safe on any GPU. |
| Auto white balance | [`color_auto_white`](../../totk.ini.example#L440) | slider | 0 | 0 to 100 %: makes the brightest colour neutral (white balance) | GPU cost: tiny (one small measuring pass of ~9,000 samples a frame) — safe on any GPU. |
| Auto midtones | [`color_auto_mid`](../../totk.ini.example#L441) | slider | 0 | 0 to 100 %: removes the colour cast left in the midtones | GPU cost: tiny (one small measuring pass of ~9,000 samples a frame) — safe on any GPU. |
| Adapt time | [`color_auto_time`](../../totk.ini.example#L442) | slider | 0.5 | 0.1 to 5 s: how long the correction takes to follow a change of scene | GPU cost: tiny (one small measuring pass of ~9,000 samples a frame) — safe on any GPU. |
| **Bloom** | | | | | |
| Bloom | [`color_bloom`](../../totk.ini.example#L444) | slider | 0 | Bloom (SDR only): a glow around bright parts, before the HUD, on top of the game's own bloom (scenery_bloom). | GPU cost: low (~0.1-0.3 ms at 1080p, more at 4K and with a wider glow) — fine on most GPUs. |
| Bloom threshold | [`color_bloom_threshold`](../../totk.ini.example#L445) | slider | 33 | 0 to 100 %: brightness above which the picture glows | GPU cost: low (~0.1-0.3 ms at 1080p, more at 4K and with a wider glow) — fine on most GPUs. |
| Bloom width | [`color_bloom_width`](../../totk.ini.example#L446) | slider | 30 | 5 to 60: spread in pixels of a 1080p picture | GPU cost: low (~0.1-0.3 ms at 1080p, more at 4K and with a wider glow) — fine on most GPUs. |
| **Film look** | | | | | |
| Vignette | [`color_vignette`](../../totk.ini.example#L447) | slider | 0 | 0 to 100 %: darker corners, as through a lens (SDR only) | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Film grain | [`color_grain`](../../totk.ini.example#L448) | slider | 0 | 0 to 100 %: moving film grain (SDR only) | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| Chromatic aberration | [`color_chromatic`](../../totk.ini.example#L449) | slider | 0 | 0 to 100 %: colour fringes toward the corners (SDR only) | GPU cost: tiny (a few more lines in the existing color pass) — safe on any GPU. |
| **Output and HDR** | | | | | |
| SDR output depth | [`color_output_depth`](../../totk.ini.example#L407) | choice | auto | auto (10-bit SDR when available), 8bit, 10bit | GPU cost: none (10-bit output and dithering are virtually free) — keep Auto/Ordered to reduce sky banding. |
| Output dither | [`color_dither`](../../totk.ini.example#L408) | choice | ordered | off, ordered, triangular | GPU cost: none (10-bit output and dithering are virtually free) — keep Auto/Ordered to reduce sky banding. |

---

Regenerate with `python tools/menu_map.py --write docs/settings-menu.md`; `--check` fails when a page is stale.
