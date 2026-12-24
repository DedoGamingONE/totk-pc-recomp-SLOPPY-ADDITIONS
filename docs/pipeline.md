# The frame, pass by pass

What Tears of the Kingdom draws in one frame as our Vulkan replay sees it, what each target and uniform block holds,
and where the effects we add plug in. Read this before adding or changing a graphics effect. The Maxwell behaviour the
replay must match is in [maxwell.md](maxwell.md); the effects themselves are described for players in
[graphics-suite.md](graphics-suite.md).

Everything here was measured on game 1.2.1 at a 1600x900 scene unless a line says otherwise. A fact that is missing is
unknown, not absent: add it here when you measure it, with how.

## The passes of a frame

In replay order. The recogniser is the function in `runtime/vk_pass.c` that tells the pass from its targets alone; the
profiler row is the name under *Base game* in the pipeline profiler (`perf_overlay = pipeline`).

| # | Pass | Targets | Recogniser | Profiler row |
|---|---|---|---|---|
| 1 | Environment cube | two faces a frame of a 64x64x6 B10G11R11 cube whose mip chain ends at 4x4 (5 levels). The game's other small cubes are not it: the probe it is filtered from (4 levels), the filter's scratch cubes (1 level), the inventory's cube (7 levels) | `vk_pass_is_sky_cube` | Pre-Pass / Cubemaps |
| 2 | Enclosure cube | a 16x16 R16F face of a six-layer image | `vk_pass_is_enclosure` | Pre-Pass / Cubemaps |
| 3 | G-buffer | six or eight colour targets at the scene's size and a D32F depth | `vk_pass_gbuffer` | G-Buffer Opaque |
| 4 | Linear depth | a full-size R32F target without depth (after a six-slot G-buffer) | `vk_pass_is_linear_depth` | Depth Linearize / Downsample |
| 5 | Shadow cascades | four passes, each a layer of one square D16 array | `vk_pass_is_shadow_cascade` | Shadow Cascades |
| 6 | Lighting | eight targets at half the scene's size, the first RGBA8 | `vk_pass_is_lighting` | Half-Res Lighting & Fog |
| 7 | Lighting composite | the scene colour with a D16 depth of its size | `vk_pass_is_composite` | Lighting Composite |
| 6b | Water | the G-buffer of row 3 again (its scene colour, classes, albedo, normal and linear depth), only with water in view, then row 6 a second time; see "Water" | `vk_water.c` `vk_water_plan` | G-Buffer Opaque |
| 8 | Sky, particles, transparents | the scene colour and the G-buffer's depth | none | Forward 3D / Water / VFX |
| 9 | Bloom chain | starts at a quarter of the scene's width or less, into a scene colour target | `vk_pass_is_bloom_start` | Bloom & Post Chain |
| 10 | Tonemap | one draw whose fragment shader is the tonemap (`gfx_shader_is_tonemap`) | the *tonemap mark* draw hook | Tonemap Pass |
| 11 | HUD and menus | the tonemapped picture | `vk_scene_after_tonemap` | HUD & UI |

The game's menus tonemap pictures of their own in frames that draw no world; `vk_scene_world_tonemap` tells the
world's tonemap from those.

## What the targets hold

| Target | Format | Content |
|---|---|---|
| G-buffer slot 0 | RGBA8 | object classes: green 125 or 253 a character, green 32 still pools but also placed objects like palms, bushes, planks and benches (the smoothness tells them apart: 0.94 and more on water, at most 0.71 on the objects in a dry view of Lurelin), red 51 the sea's surface. On a character red is the material type, which the lighting composite draws once per value with a depth test against a D16 copy of it (measured on the ZGW player model: 8 cloth and wood, 9 and 10 metals, 11 hair, 12 skin, 13 the eyes; a villager's eyes are 13 too). Each of those draws lies at depth (8 * type + 127.5) / 255, so its fragment shader can read the type from the fragment depth (`cel_off.frag`) |
| G-buffer slot 1 | RGBA8 sRGB | albedo; alpha (not sRGB-encoded) holds material bits: `& 248` the metallic or SSS amount, `& 2` the SSS (skin) flag |
| G-buffer slot 3 | RGBA8 | the packed shading normal and the smoothness, alpha `& 252` (missing in some eight-slot passes). On characters the smoothness carries strokes painted into the texture (ZGW's skin, some of the game's own skins and cloth): read raw they draw white hatching in a specular or reflection term; see "Adding an effect" |
| Scene colour | B10G11R11 float | linear HDR light; the lighting composites into it and everything up to the bloom draws on it |
| Linear depth | R32F | (view depth − near plane) / (far plane − near plane): 0 at the near plane (1 m in the open world), 1.0 at the far plane (25000 m) and for the sky. The view depth is `d * (zfar - znear) + znear` |
| Hardware depth | D32F | the G-buffer's depth |
| Shadow cascades | D16, a square array of four layers | the sun's (at night the moon's) depth, one layer a cascade |
| Lighting target 0 | RGBA8, half size, rounded down (1066x599 for a 2133x1199 scene) | alpha is the sun's visibility |
| Lighting target 2 | B10G11R11, half size, layer 0 of a two-layer array | the diffuse light that is not the sun's: (ambient + the game's own lamps) times 0.1 + 0.9 x the surface's baked occlusion. The composite multiplies it by the albedo. Ambient is the environment cube's level 3 near the camera and a sky-to-ground blend by the normal far away. Characters have only the lamps here |
| Lamp light | B10G11R11, quarter size, layer 0 of a two-layer array | the diffuse light of the game's own lamps, torches and glowing things, the second target of the quarter-size passes before the lighting pass; the lighting pass adds it to the ambient light |
| Lighting target 5 | B10G11R11, half size | the lit scene: the first lighting pass's is the picture of the bed the water's shader reads |
| Lighting target 7 | R32F, half size | the linear depth, with the water's surface only after the second lighting pass |
| Environment cube | B10G11R11, 64x64x6 | the surroundings as the game's probe sees them (terrain and walls too), centred on Link; levels 0 to 3 are filled, level 4 is not (it reads red); level 3 (8x8) is a good ambient colour |

Water is in the G-buffer as a flat mirror and the game shades it again in pass 8: keep an effect of the scene stage off
the water classes.

Every image the game renders stays in `VK_IMAGE_LAYOUT_GENERAL`, so an effect samples or writes a target without a
layout change, between barriers.

**Targets share memory.** The game lays targets it does not need at the same time over each other in one pool, and the
replay's images lie there too. The normals (slot 3) are the case that matters: the half-size RGBA16F target of the
particles, and the half-size scene colour after it, start at the same address, and at a 1600x900 scene they cover the
normals' first 512 rows (frame dump at Lurelin in heavy rain, 1.2.1, 2026-12-23). The scene stage runs where the pass
after the composite begins, and in rain that pass is those particles: there the upper part of the normals read as zero,
with a hard horizontal edge at row 512. The last sure moment to read them is the composite's start (`vk_wet_plan` keeps a
copy from there).

## Water

The sea, lakes and rivers are part of the deferred scene, not transparents (frame dumps at Lurelin, 1600x900, heavy rain
and clear, 1.2.1, 2026-12-23). In order:

1. The G-buffer and the first half-size lighting pass, without the water.
2. The water into the same G-buffer: a pass of 32 draws and one of 10, all with the fragment shader `bfa23547c3a731c4`
   (vertex shaders `61abd2549cff3cdc`, `b7d0cd299f416738`, `f1b21d0211aa632c`, tessellated patches for the sea). It writes
   the class red 51, its own colour with foam into the albedo, its normal into slot 3 (smoothness in the alpha), its
   linear depth, and into the scene colour the lit bed below times what the water lets through. The bed is lighting
   target 5 of step 1; what gets through falls with the distance the eye looks through water, from the bed's linear depth.
3. The second half-size lighting pass (3 draws), which lights the water from that normal and albedo.
4. The composite, which lights the water at full size like any surface: sun glint, reflections, fog.

So the scene colour already holds the water at the scene stage, and what is changed in the G-buffer between steps 2 and
3 is lit by the game itself (`vk_water.c`). The material block of the water draws (c11, 0x290 bytes) scales its normals
(rows 14, 18, 19) and shapes the absorption (rows 29, 30); the normals come from an array texture read four times, two
phases that fade into each other along the flow. Rain rings: before the G-buffer the game draws ring-shaped quads into a
256x256 RGBA8 target and copies them to an RG8 map.

## The uniform blocks

`runtime/vk_frame.h` names the rows and `vk_frame_read` decodes them once per scene into a `VkFrame`; an effect reads
`j->fr` (`VkExecJob.fr`) and never a row number. The blocks are arrays of four-float rows.

**The camera block** (fragment uniform slot 1, 0x940 bytes; `c4` in the translated shaders):

| Rows | Content | `VkFrame` |
|---|---|---|
| 0 to 2 | world to view, 3x4 | `view`, `cam_world`, `cam_fwd` |
| 3 to 6 | world to clip | `view_proj` |
| 7 to 10 | view to clip; `[7].x` and `[8].y` are the projection's scales | `proj`, `px`, `py` |
| 14 | x near, y far | `znear`, `zfar` |
| 42 to 57 | a matrix of four rows (x, y, depth, w) for each shadow cascade: the view-space point (x, y, -depth, 1) to the cascade's map, uv = rows 0 and 1 over w, already 0 to 1 | `shadow_m` |
| 44 | the first cascade's depth row; negated, the view-space direction toward the sun | `sun_view`, `sun_world`, `sun_cube` |
| 58 | xyz: the view depths where cascades 1, 2 and 3 begin | `shadow_split` |

**The light block** (fragment slot 6, 0x11c0 bytes; `c9`):

| Rows | Content | `VkFrame` |
|---|---|---|
| 4 | the sun's world direction, pointing away from it | not kept: `sun_world` comes from the shadow cascade |
| 5 | the sun's light | `sun_color` |
| 16 to 18 | a distance fog layer: `[16]` rgb colour and w opacity; ramp `pow(clamp(d * [18].x + [17].w), [18].y)` with d the view distance | `VK_C9_FOG_FAR` |
| 19 to 21 | the other distance fog layer, same shape: `[19]` colour and opacity, ramp from `[21].x`, `[20].w`, `[21].y` | `VK_C9_FOG_NEAR` |
| 26, 27 | the sky haze, which fades the land into the sky's colour (a texture looked up by view direction): `[27].z * (1 - pow(1 - clamp(d * [26].x - [26].y), [27].x))`; `[27].y` and `[27].w` shape the texture lookup | `VK_C9_FOG_SKY` |
| 28 to 30 | the height fog: `[30]` colour and opacity, `[29]` its ramp over world height, `[28]` its fade-in over distance | `VK_C9_FOG_HEIGHT` |
| 68, 69 | a second height layer: `[68]` colour and opacity, `[69]` its ramp | `VK_C9_FOG_LOW` |
| 44, 48, 50, 52, 56, 57 | shadow fade and bias parameters of the game's lighting shader (`[50].y` is its compare bias) | not named yet |

A fragment uniform slot N of the composite's draws is the translated shaders' `c(N + 3)`. The fog rows also carry the
cave fog and the murk under water: scaling them changes all three. The game binds the light block at slot 6 of every
stage and at other slots of a few passes, always at one address per view; forward-drawn things take their fog from
rows 16 to 18 in the vertex shader.

The game changes its fog with the weather it picks when a save loads: on the same save the opacities `[16].w` and
`[30].w` were 0.04 to 0.20 and 0.06 to 0.28 from one start to the next, and cloud shadows come and go. Two starts are
not comparable for anything that touches fog or light. Compare inside one run: `TOTK_AB=<seconds>` with the setting
switched by `rt_ab()`, and a picture series (`TOTK_SHOTS=w<lo>-<hi>:1`).

Directions and the environment cube: the cube takes a world direction with z negated (`VkFrame.sun_cube` is the sun's
direction ready for it).

**The environment block** (fragment uniform slot 10, 0x3a0 bytes on 1.2.1, 0x370 on 1.4.3; `c13`), read by `vk_frame_read_env`:

| Row | Content | `VkFrame` |
|---|---|---|
| 1, w | the rain falling now: 0.8 in heavy rain, 0.725 in rain and in a sunshower, 0 in snow, cloudy and clear weather; changes at once with the weather | `rain`, scaled to 1 in heavy rain |
| 14, w | the wetness the game keeps for its own surfaces: 1 in heavy rain, then falling by about 0.015 a second, in lighter rain too | `wet` |
| 49 (46 on 1.4.3) | the curve a surface's baked occlusion goes through | `occ_curve` |

Measured at Lurelin on both versions by switching `world_weather` in one run (2026-12-24).

To find a row: dump a frame (`TOTK_DUMP=w<ms>`, [agents/running.md](agents/running.md)), take the pass's fragment
shader from the shader cache, and read it with `spirv-cross --hlsl --shader-model 50` (the GLSL back end refuses the
game's shadow sampling).

## Changing what the game itself computes

An effect adds a pass; a control changes the numbers the game's own shaders read. The replay binds uniform blocks from
a copy taken when a submission starts (`vk_usnap.c` `vk_usnap_begin`), and `vk_frame_edit` edits the light block in
that copy by the rows of `edits[]` in `runtime/vk_frame.c`: a float of the block times a setting's factor. Guest memory
stays the game's, every pass that binds the block sees the change (the lighting passes and the forward passes alike),
there is no GPU cost, and the setting is live. The *Fog* setting (`fog`) works this way.

A new control of this kind is a row in `edits[]` once the row of the block is known. What to check: the block is found
by the address bound at slot 6, so a pass that binds another block with its own copy of the numbers is not reached;
every term the shaders add is in the table (a 0 % that leaves something behind means a term is missing: the sky haze
was found that way); and the rows hold on both game versions (the fog rows read the same on 1.2.1 and 1.4.3).

## Where our effects run

All of them are rows of `vk_fx_hooks` in `runtime/vk_pass.c`, taken in the same order by the sequential replay, the
chunked replay's scan and the job runner.

| Point | When | Scene colour holds | What runs there |
|---|---|---|---|
| Contact shadows | right after the composite, before the scene stage | opaque geometry, lit | `vk_contact.c` |
| Water (`VK_JOB_WATER`) | between the water's G-buffer pass and the second lighting pass; without water in view, right before the composite | the bed seen through the water | `vk_water.c` |
| Normals kept (`VK_JOB_WET_KEEP`) | right before the composite, while surfaces are wet | the bed seen through the water | the copy of the normals `vk_wet.c` reads at the scene stage |
| Scene stage (`VK_JOB_SCENE_FX`) | right after the composite | opaque geometry, lit | the rows of `stages[]` in `vk_scene.c`: MSAA edge resolve, hardware ray tracing, ambient occlusion, placed lights, screen-space reflections and GI, wet surfaces, depth of field |
| Late stage (`VK_JOB_SCENE_LATE`) | at the first pass of the bloom chain | the finished scene: sky, water, transparents | the rows of `late[]` in `vk_scene.c`: light beams, sun rays, motion blur |
| Scaling | where the game scales the scene | | DLSS and FSR (`vk_dlaa.c`) |
| Tonemap | the game's tonemap draw | | HDR tonemap swap, the colour grade's stand-in |
| Before the HUD | when the tonemap's pass ends | the tonemapped picture | colour grade stage 2 with the film look (SDR only) |
| HUD | each HUD draw | | HUD hide |

The game makes its bloom from the scene colour at the late stage's point, so light added at the scene stage blooms and
light added at the late stage does not.

Below native (a scene smaller than the output: a DLSS or FSR mode, or the game's own 5/6) the tonemap and the FXAA run
at the scene size before the scaling pass, on 1.2.1 and 1.4.3 alike (frame dumps at DLSS Quality, 2560x1440, Hateno
hill, issue 317): the tonemap (fragment shader `38c57aecdb73d1b8`) writes a scratch target of the scene's size and the
FXAA (`74315e0de33fa4ec`) draws it back into the light target without depth, which the upscaler then reads. While an
upscaler scales, or with `fxaa = 0`, that FXAA draw gets a plain copy in its place (`vk_dlaa.c` `vk_dlaa_skip_draw`).

A job carries what its stage may read (`VkExecJob` in `runtime/vk_exec.h`): the scene colour, the linear and hardware
depth, albedo, normal, object classes, the lighting target, the environment cube when it is fresh, the shadow cascades
(late stage, and the stage before the composite when the game drew them this frame), the reprojection into the previous scene, and the `VkFrame`.

## Adding an effect

1. Pick the stage by what the scene colour must hold (table above) and add a row to `stages[]` or `late[]` in
   `vk_scene.c`: a `wanted` function (the setting is on) and an `exec` that returns at once when it is not.
2. Read inputs from the job and `j->fr`. An input the job lacks is captured in `vk_scene_plan` from the pass that
   renders it and added to `VkExecJob`; a target the chunked replay resolves late also needs a line in `vk_fx_revive`.
3. A uniform row that is not named: add it to `vk_frame.h` and the tables above.
4. Give it a profiler scope (`runtime/vk_prof.h`, `SCOPE_META` in `vk_prof.c`) and measure it with
   `perf_overlay = pipeline`: the `vk_prof: at exit` lines give its average and peak.
5. The setting: `runtime/cfg.c` (`known[]` in strcmp order, the section map, the defaults), `runtime/ui/menu.cpp`,
   `runtime/ui_text.c` and `.h`, `totk.ini.example`, a cost note in `runtime/ui/gfx_costs.h` (only for a setting on a
   Graphics tab), then `python tools/menu_map.py --write docs/settings-menu.md`.
6. An effect that reads the smoothness (slot 3 alpha) treats painted character surfaces as rough: where slot 0 marks a
   character (green 125 or 253) and slot 1's alpha has neither metallic bits (`& 248`) nor the SSS flag (`& 2`), take
   smoothness 0.22 (roughness 0.78). `ssrt_apply.comp` `main` does this for the reflections, keeping glossy floors and
   ice; `cel_off.frag` `main` uses the same value for every such pixel, and the menu's character view gets its own
   clamp from `vk_cel.c` `soften_cel_spirv`.
7. Check with replay workers 0 and 4, once with `TOTK_VK_VALIDATION=1`, and give it a debug view that shows the
   effect alone: cloud cover differs from one start to the next, so two screenshots of the whole picture prove little.

## Not known yet

- Which of the lighting pass's eight targets holds the fog.
- Row 10 of the light block, a copy of row 30 that no shader of the frames read so far uses.
- What the game's compute dispatches that sample the shadow array do (possibly its own volume fog).
- The remaining rows of both blocks, and the blocks of the passes after the composite.
- Whether the shadow rows and the light block hold on game 1.4.3 (the view, projection and sun rows do: the
  effects that read them run there).
