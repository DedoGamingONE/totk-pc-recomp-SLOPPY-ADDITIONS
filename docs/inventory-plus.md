# Inventory+

## Browse your armour

Load a save, then open **F1 → Inventory+ → Armor** and turn on **Armor browser**. The browser works independently of **Armor sets**. If the game is paused before the first read, resume play briefly and reopen the menu.

- Each series has one row. The count includes duplicates. The second line shows the highest-ranked head, body and leg pieces in that order. A dash means the browser could not identify a piece for that slot.
- Select a row to see every copy, upgrade stars, defence and effects. **Favorite** pins it above the alphabetical list. The profile stores pins in `armor-favorites.txt`.
- **Find armor** searches the name, actor, series and effects. Use **Clear search** to reset it. **Complete sets only** requires three recognized slots. Use left and right on **Page** to move eight rows at a time.
- Pieces without a series get their own row by actor. The browser uses the game's series identifiers and recognizes the suffixes `_Head`, `_Upper` and `_Lower` for display. Custom items with other names still appear. The complete-series count covers owned items only.

The browser and saved outfits read the active GameData armour list, up to 600 entries. Clean 1.2.1 defines 150 slots per copy. The tested ZGW data for both versions defines 600. The reader falls back to 150 if the table is unavailable. It leaves the original inventory screen, equipment and save format unchanged. A saved outfit is a separate shortcut to pieces you already own. You can save 50 outfits and cycle the first nine.

## Planned work

1. **Armour storage and layout.** Verify the GameData arrays, game-side bounds, save round trips and behaviour when disabling expanded storage on both supported versions. Add slot metadata for custom pieces, mod filters, collection totals, missing-piece icons, dye-aware stacking and selectable classic, set, compact and wardrobe views.
2. **Equipment.** Remember each quick-select position. Add durability bars, damage and fuse breakdowns, comparisons, sorting, favourites, locks, junk marking and optional replacement on breakage.
3. **Camera.** Add mouse and stick pan, zoom and rotation memory, poses, frame freeze, lighting, backgrounds, blur, grid and icon sizes, UI hiding and transparent capture.
4. **Wardrobe.** Preview and pin pieces, equip a series, save trial outfits, preview dyes and add random outfits, thumbnails, cosmetic presets, transmog and per-item visibility.
5. **Automatic outfits.** Add priorities, delays and manual overrides for weather, temperature, movement, combat, riding and towns. Restore previous equipment when conditions end.
6. **Materials and cooking.** Add search, favourites, recent items, recipe repetition and counts, meal sorting, upgrade reservations and bulk selling.

Keep features individually configurable under Inventory+. Preserve preferences when the master switch is off.
