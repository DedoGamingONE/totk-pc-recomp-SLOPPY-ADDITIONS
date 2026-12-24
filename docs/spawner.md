# Actor spawner

The Cheats tab's **Spawn** group makes actors in front of Link: enemies, weapons, bows and arrows, shields, roasted
and frozen food, materials, Zonai devices, animals and horses, and objects. Armor goes straight into your inventory. Game
1.2.1 and 1.4.3.

## Using it

1. Load a save. Spawning needs Link in the world.
2. Open the settings menu (F1), Cheats tab, **Spawn** group.
3. Pick a **Category** and an **Actor**. The names are the ones the game shows, read from your own game files and mods.
4. Set **How many** (1 to 20, side by side) and **Distance** (1 to 30 m in front of Link).
5. For enemies, pick a **Weapon**, **Shield**, **Bow** and a **Fuse** for the weapon. A spawned weapon takes the fuse
   itself. **None** leaves the actor's own.
6. Choose **Spawn now**. The actors appear facing Link a moment later.

**Armor** cannot be picked up off the ground, so for that category the button is **Add to inventory**: the piece is in your
inventory a moment later, as if you had found it, and saved with your game. It works for the armor your mods add too. A
piece you already carry is not added twice, and the group's last line says when the inventory has no room. The rows for
number, distance and gear do not apply.

**Insert** in play repeats the last spawn with the same settings and gear (Keybinds: *Spawn again*; a controller shortcut
is off by default). **Take away spawned actors** removes the ones the spawner made that are still in the world. The
group's last line counts them and says what the last spawn did.

**Actor name** takes any actor by name: type its internal name (such as `Enemy_Lynel_Dark`; Shift gives capitals,
Shift and minus the underscore) or the name the game shows, and press Enter. Names outside the list are spawned as
typed. Many such actors are placement helpers, event props or test objects that do nothing on their own, misbehave or
crash the game; save first.

What the game does with a spawn is the game's own: an enemy keeps the weapon it is given only if its kind can hold
one, spawned actors unload when Link goes far away as the world's own do, and a spawn is not kept in the save.

## The list

The game makes the list the first time the menu needs it (`runtime/spawn_list.c`), from its files with your mods on top:

- **The game's own actors:** every actor the game names in its item, Hyrule Compendium and horse messages that has an
  actor pack. Cooked meals have no actor of their own (the cooking pot makes them), so food is the roasted, frozen and
  boiled items. Zonai devices are listed by their capsule's name and spawn as the device.
- **Your mods' actors:** every new actor pack a mod that is on adds, when the game's actor table (`RSDB/ActorInfo`) has a
  row for it; the game cannot make one without. That goes for any mod: the code knows none by name. The line under the
  Actor row shows the internal name and the mod it comes from. An actor that fits none of the categories is under
  **Other actors from mods**.

Names are in the game's language, and an actor a mod renames has the mod's name. When the game's text has no name for a
mod's actor, the mod's own text is searched (the game's language, then US English, then any other); without one there
either, the internal name is shown. Turning a mod on or off changes the list at the next start, as it does everything
else of the mod.

A mod's actor may need the rest of its mod to work: its code when it has some, or an event that sets it up. When two mods
change the same tables, the setup merges them; before it has, only the higher mod's new actors can be listed.

## How it works

`runtime/spawner.c` queues each request; the next game pad read (`runtime/ov_input.c` npad_states) makes the actors on
the game's own thread with ActorMgr::requestCreateActorAsync, and takes them away with BaseProc::requestDelete. The
gear and fuse go in the same property-override table that carries a placed actor's values in the map files
(`EquipmentUser_Weapon`, `EquipmentUser_Shield`, `EquipmentUser_Bow`, `EquipmentUser_Attachment_Weapon`,
`Equipment_Attachment`). The addresses and the layouts are in the comment at the top of `runtime/spawner.c`.

For a piece of armor `spawner_frame` instead calls, between two frames, the function every pickup, chest and event of the
game ends in. It finds a free place, marks the piece as obtained and writes the save's lists. A piece Link has, or one
there is no room for, is left out.

The create call, its arguments and the 1.2.1 delete call come from the MIT-licensed
[totk-mods](https://github.com/afiaka87/totk-mods) by HanSoloBlaster and afiaka87 (Bivouac and Cryonis spawn actors
the same way). The 1.4.3 addresses of the create call and the actor manager come from the per-version symbol table in
Dream Home Limit++ 2.0; the 1.4.3 delete call was matched through its callers and checked by hand.

The input script's `SPAWN` line ([controls.md](controls.md#scripted-input)) asks for a spawn by name with its options
and `SPAWN remove` takes the actors away, for tests:

```
@3000 SPAWN Enemy_Bokoblin_Junior weapon=Weapon_Sword_024 shield=Weapon_Shield_001 count=2
@15000 SPAWN remove
@16000 SPAWN Armor_001_Head                 # into the inventory
```
