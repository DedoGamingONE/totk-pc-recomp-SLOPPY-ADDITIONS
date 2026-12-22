# The in-game menu

`F1` opens the port's own settings menu. It is an overlay drawn over the game, not part of TotK, so it works on the
loading screen as well as in play.

The layout is always the same: the page rail down the left, in four groups (`L`/`R` or `Q`/`E` step through the
pages), the page's rows in the middle, and a paragraph explaining the focused row in the right-hand pane. **The right
pane is the documentation**: most rows have three or four sentences there, so focusing a row is usually faster than
looking it up.

**Finding a setting.** Press `Ctrl+F` or click **Find a setting** at the top right and type a few letters. Results come
from every page, as the rows are drawn now, with their current values and the page and section each one lives on. The
search takes words in any order, the start of a word, small typos (`frmae rate`) and common names that are not in the
label (`fps`, `vsync`, `dlss`, `photo mode`, `F6`, a page's former name such as `screen`). `Enter` opens the first
result; `Esc` clears the field. Pages with three sections or more start with **Jump to section**: `A` lists the
sections, left and right go to the previous or next one.

**Rows that lead somewhere.** A row whose value ends in `›` opens the page that owns the setting, on that row (Display
shows the frame-rate limit that Performance sets). `Esc` or `B` goes back to where the jump started; with nothing left
to go back to, it closes the menu. Each page remembers the row it was left on.

On a **selector** with more than two choices, press `A` or `Enter` or click the row to open the list. Move with the
D-pad or arrow keys, then press `A` or `Enter` to choose. Press `Esc` to close the list and stay in the menu. You can
also step through the choices with left and right on the row itself.

To set a **slider** precisely, focus the row and start typing, or click the value. Press `Enter` to apply the number
or `Esc` to keep the old value. Display also accepts a custom window size and game resolution, and Image quality an
exact 3D render scale.

Rows carry a note under the title when it matters:

| Note | Meaning |
|---|---|
| `after restart` | Read once at start. Changing it does nothing until the game restarts. |
| `restart needed` | The same, once the value differs from the one the game started with: `Restart now` applies it. |
| `changed` | The row is set away from its default. Rows at their default carry no mark. |
| `set by environment variable` | A `TOTK_*` environment variable is overriding `totk.ini`, so the row is greyed out and cannot be changed here. This also happens under scripted runs, which set many of them. |

`Continue`, `Restart now` and `Quit game` sit at the bottom of every page. `Restart now` closes the game and starts it
again with the same command line, for the rows marked `after restart`; like `Quit game` it asks first (with `Continue`
focused, and `Esc` or `B` closing the question), and progress since the last save is lost. The game keeps running
behind the menu.

## The pages

Sixteen pages in four groups, one per line down the left edge, so every page is visible at any window width. The
window is three columns: the rail, the rows of the current page, and the description of the focused row. The port and
game version is not on the title line; it is a row in General. [Every row and default](settings-menu.md)

| Group | Page | Holds |
|---|---|---|
| Graphics | **Display** | the recommended preset for this PC, window, presentation, graphics card, game resolution, HUD width and scaling to the window |
| | **Performance** | frame-rate limit, frame generation, frame queue, Low Latency, background frame rate, console mode, the overlay and profiler |
| | **Image quality** | the 3D scene upscaler and render scale, anti-aliasing and what MSAA costs, supersampling, texture filtering, draw distance and grass range |
| | **Lighting** | shadows, reflections, atmosphere, fog, bloom, clouds, ray tracing and cel shading |
| | **Color & HDR** | HDR output first, then the colour grading, LUT and film look (see below) |
| Play | **Gameplay & saves** | Ultrahand, Descend, item sparkle and quest hints, walking, gameplay tweaks, quick save and save backups |
| | **Inventory+** | [armour browser](inventory-plus.md), saved outfits, set bonus, inventory camera, durability numbers, quick menus and the pouch-full cue |
| | **Camera & photo** | the game's camera, first person and the free camera with its film tools |
| | **Controls** | controller, sticks, motion and rumble, mouse, DualSense |
| | **Keybinds** | port hotkeys, fixed shortcuts and Switch button remapping |
| Content | **Mods** | the installed mod list, each mod's options, the port's own patches and the rebuild |
| | **Texture packs** | installed packs first, then the 4K pack's download page and its import |
| | **Cheats** | the port's own switches, then the cheats from enabled mods |
| | **Amiibo** | the amiibo browser and scanning |
| | **Autobuild** | shared Zonai builds: paste a share code or add a `.cai` / `.txt` file, copy or save a History card ([autobuild-codes.md](autobuild-codes.md)) |
| System | **Sound** | output, mix and the cue mutes |
| | **General** | languages, menu theme and background, running in the background, integrations, Companion, updates and build |
| | **Advanced** | scheduling, shaders, textures, render fixes, Vulkan, diagnostics |

## Display

**Recommended for this PC** opens the list of device presets; its description lists every value the preset for this
computer would set, with the current one in brackets. **Window:** Window mode (windowed / borderless / exclusive fullscreen), Window size, Presentation (mailbox / FIFO
/ immediate / adaptive), Graphics card. **Output and scaling:** Game resolution, HUD width, Scaling to the window (FSR 1
/ bilinear), FSR sharpness, Picture shape, Movie shape. **Set on other pages** shows the frame-rate limit, HDR and the
upscaler and opens the page that sets each.

## Performance

**Frame rate:** Frame rate limit (the usual rates, the monitor's rate or an exact typed rate from 30 to 240), Frame
generation, Frame queue, Low Latency, Frame rate in the background, Console mode (docked / handheld). **Overlay and
profiler:** the overlay (cycles `off → fps → full → pipeline` on `F10`) and, with the overlay on `pipeline`, the
profiler view, *Pin profiler baseline* and *Export pipeline CSV*; then the community benchmark (`Ctrl+F11`).

## Image quality

**Scene upscaling:** the scene upscaler, DLSS model, character trails, fixed exposure, particles after DLAA, 3D render
scale and Dynamic resolution. **Anti-aliasing** opens with what MSAA costs, because that is the one setting here that
can halve a frame rate: at 3840x2160 it was measured at **8.5 ms of a 20.7 ms frame**, 56 % of everything the custom
stack adds, and 8x with supersampled shading took the same scene from 52.3 to 33.6 fps. Then game FXAA, SMAA, hardware
MSAA and its shading mode, and **Supersampling** (the downscale filter). **Textures and distance:** Texture filtering,
LOD bias, Draw distance (off, 1.20×, 1.35×, 1.50×; restart), Grass range, Steady resolution under load.

**Dynamic resolution** normally lets the game lower the scene resolution under load. While DLSS, FSR 3.1
or FSR 4 upscales the scene, the game keeps it at 100% of the selected input size even if the switch is on.
This keeps the input steady without changing your output resolution.

## Lighting

Open **F1 → Lighting** to adjust shadows, ambient occlusion, screen-space reflections, global illumination
and cel shading. [All Lighting rows and defaults](settings-menu/lighting.md)

- **Atmosphere** controls Sun rays, Light beams and Motion blur. Each starts off.
- **[Placed lights](settings-gallery.md#placed-lights)** sets the colour, brightness, reach and shadows
  for the next light. Press **F3** to place or remove one. Rebind it or assign a controller shortcut in **Keybinds**.
- **Fog, light and bloom → Fog** changes haze immediately, including in caves and under water.
  The other controls in this section apply after restart. For brighter caves without changing daylight,
  raise **Cave light**.
- **Clouds** changes cover, opacity, size, speed and height after restart. Set **Cloud speed** to 0%
  to stop the clouds, or turn on **Clouds among the sky islands** to raise the cloud layer.

**Hardware ray tracing (experimental)** is off by default and shown only on a graphics card with ray tracing. Its
row picks a level: **Low** gives sun shadows contact detail and placed lights real shadows, **Medium** adds ambient
occlusion and dims places the sky does not reach, **High** adds light that bounces off sunlit surfaces. Turning it
on needs a restart; after that the levels switch at once. The rows under it change the parts one by one.
[What it does and what is still open](graphics-suite.md#hardware-ray-tracing-experimental).

A fixed shadow map and the grass range share one heap budget — see
[graphics-suite.md](graphics-suite.md#settings) for the ceiling and what happens when a pair does not fit.

## Color & HDR

**Film look** adds three SDR controls. Vignette darkens corners, Film grain adds moving texture and
Chromatic aberration separates colours near the edges. Each starts at 0% and goes up to 100%.

HDR output and its brightness rows come first; peak brightness shows while HDR is on or wanted. Then the scene-stage colour grading, in seven sections. The grade rows follow the output: with HDR
off the page shows the SDR grade, with HDR on (`hdr = 1`) the HDR grade, so a label such as "Contrast" or "Gamma"
appears once and acts on the output in use. The SDR and HDR values are separate ini keys (`color_sdr_*`,
`color_hdr_*`), kept while the other output is shown.

**Status:** Scene grade (whether the grade pass runs) and Active profile / output, Bypass grade (A/B), Reset profile to
game default. **Presets:** Color profile, a User preset row when `color-presets/` holds any (Setup puts eight colour looks there: Hyrule Vivid,
Cinematic, Golden Hour, Nordic Matte, Storybook, Bleach Bypass, Twilight, Noir), Save user preset, Copy SDR
grading to HDR. **Tonemap:** in SDR, Tonemap curve (game / filmic / AgX) and Use game's built-in colour grade; in both,
Exposure, Temperature and Tint. **Tone:** in SDR, Black point, White point, Contrast, Contrast pivot, Shadows,
Highlights, S-curve, Gamma, Brightness; in HDR, Contrast, Contrast pivot and Gamma. **Color:** Saturation, Vibrance,
Chroma, Hue shift, Temperature and Tint trim, Red / Green / Blue gain, Monochrome. **3D LUT (.cube):** the `.cube` file,
strength, interpolation, LUT info, reload (re-reads `color-luts/`); SDR only. **Clarity:** clarity, radius, threshold;
SDR only. **Film look:** vignette, film grain, chromatic aberration; SDR only. **Output:** SDR output depth (8 / 10-bit) and dither.

## Gameplay & saves

Use [Armor sets](settings-gallery.md#armor-sets) to save up to nine outfits. **Set bonus needs**
changes the upgrade requirement after a restart.

Descend and the higher Ultrahand limit are on by default (the limit works on 1.2.1 and 1.4.3). Durability numbers, Hide
item sparkle and Hide quest hint start off. Builds with [Dream Home Limit++](mods.md#dream-home-limit-on-121-and-143)
also show a row for it. Back up your save before enabling it. *Exit to Desktop in the game's menus* (1.4.3) and *Walk
scale* follow, then the **Gameplay tweaks** (Ultrahand rotation and distance, the weapon and quick-menu wheels, map
zoom). **Saves:** Quick save and load (game 1.4.3, with its `F6` / `F7` keys shown in a row that opens Keybinds), and
*Save commit backups* and *Save boot snapshots*, how many automatic save backups stay in `save-backup` (3 and 10).

| row | what it does |
|---|---|
| Ultrahand part limit | raises Ultrahand's cap from 21 parts to 128. The cap is enforced by five separate gates in the game (attach gate, bond-list cap, safety valve, bind-point reject, overflow walk), all patched together; measured sites are in `recomp/patches-v121.txt`. Off is vanilla. A build past roughly 40 parts is untested |
| Durability numbers | while the weapon (right), bow (right while aiming) or shield (left) quick-select is open, draws the hovered item's remaining uses above the selection frame, hidden while the strip slides and shown again once the cursor locks on the next item. The equipped item's count comes live from the durability read hook, and any other hovered item's from GameData by its offset from the equipped slot. Game versions 1.2.1 and 1.4.3; nothing is drawn while infinite durability is on. Off (the default) is the stock strip |
| Descend | While aiming Ascend, press Left stick click to aim down. A greyed-out row explains what prevents it from running and names any mod that replaces it. [Troubleshooting](controls.md#descend-with-remapped-controls) |
| Hide item sparkle | Removes the glint on items on the ground after restart. You can still pick them up. |
| Hide quest hint in speech bubbles | Removes the red quest icon from NPC speech bubbles. Off by default. |
## Camera & photo

The game's own camera first: **Field of view** and **Keep the 16:9 width**, then **First person** (game 1.2.1 and 1.4.3,
off by default). First person puts the camera at Link's eyes and hides his body; the normal camera returns for bow
aim, the Purah Pad scope, dialogue, menus, cutscenes and the free camera. Its sliders set the field of view (75° by
default), the eye height and how far forward the eye sits. [Screenshot](settings-gallery.md#first-person-camera)

**Inventory camera** (game 1.2.1 and 1.4.3, off by default) centres equipment and frames it by size.
Armour selection moves the view to the head, torso or legs.
**L3** (Left Ctrl) switches between the item's shot and the whole of Link; *Camera glide time*, *Show item after* and
*Show items at once* set how it moves. [Screenshot](settings-gallery.md#inventory-camera)

### Free camera

The camera that leaves Link behind. Its rows follow the game camera's on the same page; **Jump to section** reaches them in two presses. The bindings and how the camera patch works are in [controls.md](controls.md#free-camera).

**Status and mode.** A live telemetry row (state, position, yaw/pitch/roll, FOV, speed) and *Cycle camera mode*, which
steps **Off → Free Fly → Lock View**. Free Fly takes the game's input so Link stands still while the camera flies; Lock
View leaves the camera where it was and gives the input back. Then *Reset camera pose*, which also clears the roll and
FOV overrides.

**Lens and framing.** Roll / Dutch angle (−180° to +180°, D-pad left/right or `1`/`3` by default), reset roll, Live FOV
override (15° to 120°, live on the mouse wheel or D-pad up/down), and Hide game HUD — dropped after tonemapping, so the
menu stays visible. *Framing guides* draw thirds, golden ratio or a centre cross while flying, *Dolly zoom* keeps Link's
size while you zoom, and *Hand-held sway* lets the camera drift a little.

**Photos.** *Photo buttons* (A takes a photo, Y the next colour look, X the next guide, in flight), size (window or game
resolution), shape, self-timer, *Clean photos*, *Hide HUD for the photo* and *Open the photo folder*. See
[controls.md](controls.md#screenshots).

**Flight and feel.** Orbit mode (circle Link instead of flying) with *Turntable speed*, *Travel with Link*, *Keep aiming
at Link*, *Level flight*, smoothing / inertia (0–95 %), move speed scale,
turn speed scale, invert pitch.

**Saved views.** Five camera positions with angle and zoom, kept in `freecam-views.txt`: choose one, go to it, or save
the current view there.

**Time scale.** Slow-motion speed (15 %–200 %) and its scope (free camera only, or always). The display rate is capped
automatically so Havok physics stay stable at low time scales.

**Keyframe spline paths.** Add keyframe (position, yaw, pitch, roll and FOV, up to 64), remove last, clear, play / stop
(Catmull-Rom, at least two keys), duration, loop, ease in / out, save to `freecam-paths/`, and load a saved `.path`.

**Photo-mode depth of field.** Enable, focus mode, focus distance, aperture (f-stop), max blur radius, near-field blur,
bokeh highlight gain. Press **F5** or choose **Measure focus distance** to switch to Manual and hold the distance
to the centre of the frame. **Reset focus distance** restores 8 m. Change the shortcut or assign a controller
combination on [Keybinds](#keybinds).

## Controls

Input devices, plus a row that opens **Keybinds**.

**Controller:** Gamepad only (keyboard and mouse ignored while a controller is connected), Button layout (Nintendo,
Xbox, Western or automatic), Button prompts. **Motion:** motion controls, gyro bias calibration, calibrate gyro,
gyro drift learning at rest. **Vibration:** strength, curve, trigger vibration (Xbox). **Mouse:** mouse capture (off frees the cursor for other programs while you play with a gamepad), mouse camera,
sensitivity, mouse in the game's menus, left click on the map, clicks in dialogue, game pointer. **Sticks:** left and right dead zone, stick camera speed.
**DualSense (PS5):** adaptive triggers (off by default) and their strength, the lightbar colour and the controller's
battery level. Other controllers ignore these rows.

## Keybinds

All remappable bindings and port hotkeys in one place (`runtime/ui/binds_page.cpp`, `tab_keybinds` in `runtime/ui/menu.cpp`):

- **Port hotkeys:** Screenshot button & key, Free camera button & key, Bypass grade (A/B) button & key, Quick save &
  quick load keys, Cursor release key, Walk key, plus *Reset hotkeys to defaults*. Cross-hotkey and Switch-binding
  conflicts are flagged under the row.
- **Fixed shortcuts:** Read-only reference for Settings menu (`F1`/`Esc`, `Minus+Plus`), Performance overlay (`F10`,
  `L3+R3`), Fullscreen (`F11`), and Flight recorder (`F8`).
- **Switch bindings:** Per-action remapping for all Switch buttons, stick directions and shake (two key cells and one
  controller cell per row), plus *Reset all buttons*.

## Amiibo, Autobuild, Mods, Texture packs, Cheats

**Amiibo** is drawn as its own panes rather than option rows (`runtime/ui/amiibo_page.cpp`); its files live in `amiibo/`. **Autobuild** is drawn the same way (`runtime/ui/autobuild_page.cpp`); its files live in `autobuild/`. **Mods** opens
with *Open mods folder*, then the installed list with *Rebuild the game now* ([mods.md](mods.md)). A `.tkcl` mod with
options shows **Configure options** with how many it has and whether any were changed; its single choices say
*Chosen* or *Choose one*, and *Restore author defaults* puts them back. The built-in **Flowing garments** (game 1.4.3,
off by default) is listed with the port's own patches. **Texture packs** lists the installed packs first when there
are any; a pack that another mod overrides has a row that opens that mod in the list. It also shows
whether the HDPacks 4K texture pack is installed, opens its Nexus Mods download page, imports the downloaded archive
into the mods folder, lists every texture pack with its switch and memory cost, and repeats the texture compression
choice ([mods.md](mods.md#hd-texture-packs)). The [1440p copy](settings-gallery.md#make-a-1440p-copy)
option appears when the 4K pack is installed.

**Cheats** opens with [World](settings-gallery.md#time-and-weather) for time, weather and sky colour, then the port's own switches — one code patch set each, greyed out when this game version's build has no sites for it
([cheats-native.md](cheats-native.md)) — then lists the cheats in enabled mods with a rebuild prompt when a code cheat
needs the game re-lifted ([cheats.md](cheats.md)).

## Sound

**Volume** adjusts the master level from 0 to 200% and starts at 100%. Music, SFX and Voice each have a separate
0–100% slider. Five switches mute the pickup chime, talk cue, action cue, pouch-full cue and dialogue clicks
individually after a restart. **Mute in the background** (on by default) fades the sound out while another window is
in front. Choose stereo or surround and the output device here too. [Screenshot](settings-gallery.md#sound)

## General

**Companion** opens [TotK Companion](companion.md) for saves, mods and the map. **Report a problem** opens
its diagnostic preview directly. To capture the current frame instead, use **Ctrl+F8** or **Advanced → Save problem report**.

**Language:** Game language, Menu language (with the credits of a community translation under it). **Community
translations:** one row per translation file with its coverage and translators, Export translation template, Reload
translation files and Open translation folder ([how to translate](translating.md)). **Running:** Keep running out of focus, Play time. **Integrations:** Link
coordinates (live player position overlay, made for live view support in the updated ZGW companion app map editions),
Coordinates feed (the same position written to a file for the companion app, with nothing drawn) and Discord Rich
Presence. The frame-rate rows are on Performance, the save backups on Gameplay & saves. **Build** shows the port version and the game update separately. For example, a player can run port
**1.5.1** with game **1.2.1**. Include both numbers in a bug report. Test builds also show the branch name.

**Menu theme.** Default (black pyramid), Zonai, Sheikah, Blood Moon, Light, Ryan Keijzer or Custom; the change is
immediate. Custom picks each menu colour, saves and loads palettes and sets the menu font. [Compare them](settings-gallery.md#menu-themes)

**Menu background.** Put a PNG, JPG, BMP or TGA in `backgrounds` next to the executable. Select **Reload list**
and choose **Background image**. The default is Off. [Compare the fit options](settings-gallery.md#menu-backgrounds).

**Updates.** Windows can check for updates, install them and display release notes here. On Linux,
[run the new AppImage](../README.md#updating) against the existing installation.

## Advanced

Testing and troubleshooting. Opens with the warning *"These settings are for testing and troubleshooting."* **35 rows
in six sections**, the best-organised page in the menu:

- **Scheduling:** Virtual core preemption, Quick core hand-over, One frame ahead of the GPU, GPU frame prep on its own
  thread, 1 ms Windows timer.
- **Shaders and pipelines:** Waiting draw handling, Draws skipped while a pipeline builds, Stage library prebuild,
  Pipeline prebuild, Graphics pipeline library.
- **Textures and memory:** ASTC texture decoding, GPU memory mode, Texture aliasing, Texture memory limit, Compress
  ASTC to BC3.
- **Render fixes:** LOD bias, Anisotropic filtering guard, Constant buffer fix, Zero new GPU memory, Skip repeated binds, Shader memo, Pipeline
  memo, Texture binding memo, Descriptor templates, Skip repeated push constants, Early GPU submission.
- **Vulkan:** Validation layer, Dynamic vertex state, Dynamic alpha to coverage, Pin subgroup size.
- **Diagnostics:** Flight recorder and freeze threshold, GPU pass marks, Open log folder, Copy system info, Reset all
  settings to defaults.
