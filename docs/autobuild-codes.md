# Autobuild share codes

The **Autobuild** page of the F1 menu (Content group) shares Zonai builds between players. A build from your
Autobuild History becomes a short text code or a `.cai` file. A code or file someone else posted becomes the newest
card in your own History, and you build it from there like any other card.

Nintendo's own sharing, the QR codes of the Zelda Notes phone app, belongs to the Switch 2 Edition and Nintendo's
service. It cannot be used here. These codes are the port's own format: they carry part names and positions only,
no game files and nothing from Nintendo's servers.

## Adding a shared build

1. Load your save and stand in the world (not on the title screen, not inside a menu of the game).
2. Copy the code, all of it. It starts with `AUTOBUILD1:`. Pasting it with chat formatting around it (a Discord code
   block, line breaks) is fine.
3. Press F1, open **Autobuild** and press **Paste code from clipboard**.
4. Open Autobuild in the game: the build is the first card of **History**. Its picture is blank until you build it once.
5. Save the game to keep it. Until you save, reloading drops it again.

A file works the same way. Put `.cai` files (the form save editors and build sites use) or `.txt` build exports in the
build files folder (default `autobuild` next to `totk.exe`, or choose another one), select the file and press **Add
the selected file**, or double-click it.

When your History is full (30 cards), the import replaces the oldest card that is not a favourite, as building
something new in the game does. If every card is a favourite, the import is refused. Unmark one in Autobuild first.

## Sharing your build

Pick the card on the right (**Your Autobuild history**, newest first; press **Read history** after you built
something new):

- **Copy share code** puts the code on the clipboard, ready to paste into Discord. A build of a few parts makes a code
  of about 200 to 600 characters. A build of all 21 parts can pass Discord's 2000-character limit; send the file instead.
- **Save as .cai file** writes the build to the build files folder, named after its first part and the time.

Post a screenshot with the code so others see what they get.

## Builds from the community

The Discord server's `#autobuild-codes` channel is for sharing builds: one post per build, with a name, a screenshot and
the code or `.cai` file. A bot checks every code there with the game's own rules (`tools/autobuild_check.c`, built from
the same files as the game) and replies with the parts and the game update the build needs. Every build it accepts
also shows in the Companion's [Builds tab](companion.md#builds) a few minutes later, the ones staff mark Featured
first. There **Send to game** puts one in your build files folder.

## What is refused, and why

A code is checked before anything is written. Nothing in a refused code reaches the save.

| Refusal | Why |
|---|---|
| Not a build | The text is cut off or altered (the code carries a checksum), or the file is not a blueprint: wrong size or header, a part count other than 1 to 21, a position that is not a number, a glue record to a part that does not exist, an unreadable part name. |
| A part is missing from this game | Every part and fused material must exist in the game's files as they are served, mods included. A build that uses another mod's part, or a part of a newer game update, could not spawn. |
| A character | Enemies, NPCs, animals, horses and the player never come from the Autobuild itself; only an edited file holds them, and building one has crashed the game. `autobuild_any_parts = 1` in `[files]` lets them through, at your own risk. |
| Load a save first | The History lives in the loaded save's memory. |
| History has no build yet | An empty History cannot be found in memory. Build anything once with Autobuild, then import. |
| History is full: save first | With a full History the favourite marks come from your save file. Save once so the file matches what the game shows. |

## Settings

| Key (`[files]`) | Default | Meaning |
|---|---|---|
| `autobuild_dir` | empty (`./autobuild`) | The build files folder. The page's *Choose folder* sets it. |
| `autobuild_any_parts` | `0` | `1` lets a build with characters in. |

## The code format

`AUTOBUILD1:` followed by standard Base64 of one zstd frame (with its content checksum). The frame holds either the
6688-byte CAI blob alone or the blob plus 24 bytes of History camera (position and look-at, three floats each), which
together make the 6712-byte `.cai` file. Without a camera the import places one from the build's size. Letters in the
prefix may be either case; whitespace and backticks are skipped.

The CAI blob is the game's `CombinedActorInfo`: a 12-byte header (`CmbAct`, version 2, part count), 21 part records of
280 bytes (three matrices, the actor name, the fused material's name), 21 glue records of 12 bytes and a bounding box.
`runtime/blueprint_cai.c` checks it, `runtime/autobuild_code.c` reads and writes codes and files, and
`runtime/autobuild.c` finds the History in the game's memory and writes the card. The first in-game import of `.cai`
and `.txt` files is upstream pull request #1228 by kaiyao7; see [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).

Tests: `python tests/autobuild_code_check.py --cc clang` (codes, files, every refusal, the History rules).
