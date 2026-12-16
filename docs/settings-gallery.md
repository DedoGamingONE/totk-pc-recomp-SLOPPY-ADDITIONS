# Settings gallery

Press **F1** and change tabs with **Q / E** or **L / R**. Select a picture to open it at full resolution. The screenshots use Windows and game **1.2.1**. The Lighting and Keybinds tabs, fog and placed light examples show **1.5.2**. The remaining tabs show **1.5.1**. Installed files and hardware can change the rows you see.

The Companion, clouds, Film look and focus measurement examples are also from 1.5.1. Most other examples show 1.4.9 with ZGW. The theme, DualSense and mouse capture examples show 1.4.8. The background, What's new and Descend conflict examples show 1.4.3, before the default theme changed colour.

**New in 1.5.2** · [Place a light](#placed-lights) · [Change the shortcut](#place-light-shortcut) · [Temple and castle floors](companion.md#temple-and-castle-floors)

[Feature table](../README.md#features-at-a-glance) · [Every setting and default](settings-menu.md) · [Controls](controls.md)

**Graphics** · [Screen](#screen) · [Lighting](#lighting) · [Anti-aliasing](#anti-aliasing) · [Color](#color)

**Camera** · [Camera](#camera) · [Free camera](#free-camera)

**System** · [Controls](#controls) · [Keybinds](#keybinds) · [Sound](#sound) · [General](#general) · [Advanced](#advanced)

**Extras** · [Amiibo](#amiibo) · [Mods](#mods) · [Texture packs](#texture-packs) · [Cheats](#cheats) · [Quality of life](#quality-of-life)

## TotK Companion

[![General showing Open the Companion and Report a problem](images/focus/companion.png)](images/focus/companion.png)

Choose **F1 → General → Companion → Open the Companion**, then open [Compendium](companion.md#compendium).
Pick a save and select **Hide done** to see which chests and Koroks remain. Use **Settings** to resize markers,
show place names or display Korok paths. **Hero's Path** replays your route at 1× to 200× and marks deaths.

Select **Temples** to browse floor maps for four temples and Hyrule Castle. **Map as the chosen save shows it**
follows your regional quest progress. [Map walkthrough](companion.md#story-progress-on-the-map)

**Report a problem** opens a diagnostic preview. For screenshots and optional video, use [Ctrl+F8](tester-guide.md#save-a-problem-report).

## Screen

[![Screen tab](images/tabs/screen.png)](images/tabs/screen.png)

Set **Custom game resolution** to a width and height such as `2560x1440`. The menu accepts 1280×720 through 7680×4320. [Rows and defaults](settings-menu/screen.md)

### Type an exact render scale

[![Type an exact render scale](images/focus/scale.png)](images/focus/scale.png)

Select **Exact 3D render scale**, type a percentage from 25 to 400 and press Enter. Restart to apply it. This changes scene detail independently of the interface.

### Draw distance

[![Draw distance set to Balanced on the Screen tab](images/focus/draw-distance.png)](images/focus/draw-distance.png)

**Draw distance** keeps rocks, trees, ruins and other scenery drawn further out: **Subtle** 1.20×, **Balanced** 1.35×
or **Extended** 1.50×, with a wider middle level of detail. It adds 32 or 64 MiB to the actor heaps, counted in the
same memory budget as the shadow map, grass range and texture heap. Off by default; restart to apply.

## Lighting

[![Lighting tab](images/tabs/lighting.png)](images/tabs/lighting.png)

Under **Atmosphere**, try **Sun rays** looking toward the sun through trees. Choose **Light beams** to
see sunlight between shadows even when the sun is out of frame. Turn the camera with **Motion blur**
at 50% to soften the moving scenery while characters stay sharp. All three default to 0%.

[![Lighting with Fog selected under Fog, light and bloom](images/focus/fog.png)](images/focus/fog.png)

**Fog** changes the view immediately, including in caves and under water. Lower it to 0% to clear the haze,
return to 100% for the usual view or raise it up to 400% for thicker fog. Restart to apply the other rows in
**Fog, light and bloom**, including sky and cave fog, indoor haze, bloom, daylight, night light and Radiant armor glow.

### Clouds

[![Cloud speed and cloud layer settings](images/focus/clouds.png)](images/focus/clouds.png)

Change cloud cover, opacity, size or speed, then restart. Set **Cloud speed** to 0% to stop the clouds,
or enable **Clouds among the sky islands** to move the layer higher.

Leave **Hardware ray tracing (broken)** off while shadows still flicker. [Rows and defaults](settings-menu/lighting.md)

### Placed lights

[![Placed lights with colour, brightness, reach and shadow controls](images/focus/placed-lights.png)](images/focus/placed-lights.png)

1. Under **F1 → Lighting → Placed lights**, choose the next light's colour, brightness, reach and shadows.
2. Press **F3** to place it above Link. For a floating light, fly the free camera to the spot and press **F3**.
   The menu row **Place or remove a light here** does the same thing.
3. Move away to see the result. To change that light, return to its position, press **F3** to remove it,
   change the settings and place it again.

Lights survive restarts. A fifth replaces the oldest. Switch **Placed lights** off to hide them temporarily
or choose **Remove all placed lights** to clear them. [Change the shortcut](#place-light-shortcut)

## Anti-aliasing

[![Anti-aliasing tab](images/tabs/anti-aliasing.png)](images/tabs/anti-aliasing.png)

Compare FXAA, SMAA and hardware MSAA. The cost panel shows why higher MSAA levels can be expensive. [Rows and defaults](settings-menu/anti-aliasing.md)

## Color

[![Color tab](images/tabs/color.png)](images/tabs/color.png)

[![Film look with Chromatic aberration selected](images/focus/film-look.png)](images/focus/film-look.png)

Under **Film look** in SDR, try Vignette, Film grain and Chromatic aberration independently. Each starts at 0% and leaves the HUD clean.

Set Chroma below 100% for softer colour or above 100% for stronger colour. SDR and HDR have separate sliders. [Rows and defaults](settings-menu/color.md)

### Save a colour preset

[![Save a colour preset](images/focus/preset.png)](images/focus/preset.png)

Choose **Save user preset** to store both SDR and HDR settings under the next available name. Load a saved profile to reuse it.

## Camera

[![Camera tab](images/tabs/camera.png)](images/tabs/camera.png)

Change field of view for normal play. The Free camera tab has its own lens controls. [Rows and defaults](settings-menu/camera.md)

### First-person camera

Turn on **First-person camera** (game 1.2.1 and 1.4.3). The camera moves to Link's eyes and **Hide Link in first
person** keeps his body out of the view. **First-person FOV** starts at 75°; **Eye height offset** and **Eye forward
offset** move the eye in centimetres if the view clips. The normal camera returns for bow aim, the Purah Pad scope,
dialogue, menus, cutscenes and the free camera.

### Inventory camera

[![The Inventory camera rows on the Camera tab](images/focus/inventory-camera.png)](images/focus/inventory-camera.png)

Turn on **Inventory camera** (game 1.2.1 and 1.4.3) and the inventory's Link is framed by the item under the cursor: the
camera looks at the middle of the weapon, bow or shield he holds or carries, and at his head, upper body or legs for
the armour piece under the cursor. **L3** (Left Ctrl) switches between
the item's shot and the whole of Link. **Show item after** moves the camera on its own once an item has stayed under
the cursor that many seconds (10 by default, 0 for L3 only); **Show items at once** skips the wait. **Camera glide
time** sets how long a change of shot takes (350 ms, 0 cuts at once).

## Free camera

[![Free camera tab](images/tabs/free-camera.png)](images/tabs/free-camera.png)

Choose the camera state, then frame the shot with roll and field of view. Hide the HUD for a clean capture. [Rows and defaults](settings-menu/free-camera.md)

### Record a camera path

[![Record a camera path](images/focus/path.png)](images/focus/path.png)

Move to each position and choose **Add spline keyframe**. Preview the move with **Play / Stop spline path**, set the duration and save the path.

### Set depth of field

[![Set depth of field](images/focus/depth.png)](images/focus/depth.png)

Choose Free Camera for photo-only blur.

[![Measure focus distance in the Free camera tab](images/focus/measure-focus.png)](images/focus/measure-focus.png)

Press **F5** or choose **Measure focus distance** to lock the centre distance. Reframe the shot, then measure again or choose Auto to resume autofocus. **Reset focus distance** restores 8 m. Smaller f-numbers give a shallower focus range.

## Controls

[![Controls tab](images/tabs/controls.png)](images/tabs/controls.png)

Choose a controller layout, button prompts and gyro calibration. Use Keybinds for individual actions. [Rows and defaults](settings-menu/controls.md)

### Button layout

[![Button layout set to Western at the top of the Keybinds buttons](images/focus/button-layout.png)](images/focus/button-layout.png)

**Button layout** sets which physical button is the Switch's A. **Nintendo** keeps the Switch positions, **Xbox** puts
A on the bottom and B on the right, and **Western** does the same for A and B but keeps attack on the left button (X on
Xbox, □ on PlayStation) and jump on the top one. **Automatic** picks Nintendo for a pad with Nintendo labels and Xbox
for the others. With **Button prompts** set to Xbox or PlayStation, the game's prompts follow the layout from the next
start, ZGW installed or not.

### Gamepad only

[![Gamepad only turned on on the Controls tab](images/focus/gamepad-only.png)](images/focus/gamepad-only.png)

With **Gamepad only** on, the keyboard and mouse no longer reach the game while a controller is connected, and the
pointer stays free, so a stray click or key press does nothing. Unplug the controller and they work again. Off by
default.

### DualSense

[![The DualSense section on Controls: battery status and Adaptive triggers](images/focus/dualsense.png)](images/focus/dualsense.png)

With a PS5 DualSense, **Adaptive triggers** adds resistance: ZR tightens as the bow draws and ZL resists lightly
while the shield is up. Set the strength (70% by default) and the **Lightbar colour** below it. The battery row shows
the charge, or *Not connected* as here. Other controllers ignore these rows.

### Mouse capture

[![Mouse capture focused on the Controls tab](images/focus/mouse-capture.png)](images/focus/mouse-capture.png)

**On** (the default) keeps the cursor in the window and turns the camera with the mouse. **Off** never captures the
cursor, so it stays free for a companion app. **Automatic** frees it while you play with a gamepad and captures it again
when you use the keyboard or click in the window.

## Keybinds

[![Keybinds tab](images/tabs/keybinds.png)](images/tabs/keybinds.png)

Set the screenshot and HUD shortcuts here. F12 hides the HUD by default, at any game resolution; the inventory and map menus stay whole. The *Button layout* row heads the buttons, and face buttons remapped here follow the layout when you change it later. [Check remapped Descend controls](controls.md#descend-with-remapped-controls). [Rows and defaults](settings-menu/keybinds.md)

### Place light shortcut

[![Keybinds showing the controller and keyboard shortcuts for placing lights](images/focus/place-light-key.png)](images/focus/place-light-key.png)

Change **Place light key** to rebind **F3**. **Place light button** starts off. Assign a controller shortcut
here to [place or remove lights](#placed-lights) without a keyboard.

### Hide the HUD

[![The same moment in game with the HUD shown and hidden](images/focus/hide-hud.jpg)](images/focus/hide-hud.jpg)

Press **F12**, set a controller button or combo on this tab, or set *Hide game HUD* on Free camera. Hearts, the map,
the icons, text and the prompts near objects disappear, at the game's own resolution as well as a raised one. The
inventory and map menus stay whole while the HUD is hidden. Taken on 1.4.9, game 1.2.1, with ZGW.

## Sound

[![Sound tab](images/tabs/sound.png)](images/tabs/sound.png)

Master volume ranges from 0 to 200% and starts at 100%. Keep music and voices while muting specific cues such as the pickup chime. Restart after changing a mute. [Rows and defaults](settings-menu/sound.md)

### Master volume

[![Master volume at 200% with the three individual sliders at 100%](images/focus/volume.png)](images/focus/volume.png)

The screenshot shows the maximum, **200%**. The default is **100%**. Loud sounds can distort above 100%.

## General

[![General tab](images/tabs/general.png)](images/tabs/general.png)

On Windows, automatic updates are optional. [Linux updates](../README.md#updating) use the AppImage. For an exact frame rate, select **Exact frame rate** and enter 30–240 fps. [Rows and defaults](settings-menu/general.md)

### Menu themes

[![The Screen tab in the six built-in themes](images/focus/themes.png)](images/focus/themes.png)

Choose **Menu theme** under *Menu background*: Default (black pyramid), Zonai, Sheikah, Blood Moon, Light or Ryan
Keijzer. The change is immediate and **Reset** returns to Default. **Custom** shows ten colour rows below the theme row;
pick each colour, save the set as a palette in `menu-presets\`, load it later, and choose a menu font from the `fonts`
folder beside `totk.exe`.

### Menu backgrounds

[![General showing the background fit, darkening and blur controls](images/focus/background.png)](images/focus/background.png)

Place a PNG, JPG, BMP or TGA in `backgrounds` beside the executable. Choose **Reload list** and pick the picture under **Background image**.
**Cover** fills the screen and crops the edges. **Contain** keeps the entire image visible with bars as needed.
**Stretch** fills the screen by changing the proportions. Adjust **Darken** and **Blur** to keep text readable.
Choose **Off** to return to the game view.

### Read What’s new

[![Read What’s new](images/focus/notes.png)](images/focus/notes.png)

After an update check, select **What's new** to see changes since the installed release. This example uses the 1.4.3 release notes.

## Advanced

[![Advanced tab](images/tabs/advanced.png)](images/tabs/advanced.png)

These controls are for testing and troubleshooting. Record the original value before changing one. [Rows and defaults](settings-menu/advanced.md)

## Amiibo

[![Amiibo tab](images/tabs/amiibo.png)](images/tabs/amiibo.png)

Select a dump from your own collection, tap it and lift it from the reader. Folder names depend on your library. [Rows and defaults](settings-menu/amiibo.md)

## Mods

[![Mods tab](images/tabs/mods.png)](images/tabs/mods.png)

Enable or disable a mod, then restart. Higher entries win when two mods replace the same file. *Built into the port* lists the port's own patches; on game 1.4.3 it also has **Flowing garments**. [Mod guide](mods.md) · [ZGW setup](zgw.md#player-guide) [Rows and defaults](settings-menu/mods.md)

## Texture packs

[![Texture packs tab](images/tabs/texture-packs.png)](images/tabs/texture-packs.png)

Choose **Get it on Nexus Mods** for HDPacks, then **Import a downloaded pack** for a ZIP, 7z or RAR. Restart to apply it. Leave **Extra texture heap** at 0 for HDPacks, including with ZGW. Other mods take priority over packs, and the tab counts the files they supply; open **Mods** to see which ones. In this example no pack is installed yet. [Mod guide](mods.md) · [Rows and defaults](settings-menu/texture-packs.md)

## Cheats

[![Cheats tab](images/tabs/cheats.png)](images/tabs/cheats.png)

Native switches start off: 37 on game 1.2.1, 18 on 1.4.3. Mod cheats follow them. Available cheats depend on your game update and installed files. [Rows and defaults](settings-menu/cheats.md)

## Quality of life

[![Quality of life tab](images/tabs/quality-of-life.png)](images/tabs/quality-of-life.png)

Descend and the higher Ultrahand limit start on. Durability numbers, Hide quest hint in speech bubbles and Hide item sparkle start off. [If Link crouches instead](controls.md#descend-with-remapped-controls). [Rows and defaults](settings-menu/quality-of-life.md)

### Descend conflicts

[![Descend disabled by the installed Ultimate Ascend mod](images/focus/descend-conflict.png)](images/focus/descend-conflict.png)

A mod that changes the same code takes priority. Here the separate Ultimate Ascend mod replaces built-in Descend.
To use the built-in version, disable the named mod in **Mods** and restart. [Check bindings and logs](controls.md#descend-with-remapped-controls).
