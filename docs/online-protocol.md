# The co-op's lines

What games and servers of a session say to each other, and what the room (`runtime/coop_relay.c`) does with it. The room runs in a hosting game, which is player 0 and has guests 1 to 3, or as the server program (`server/`), which has players 1 to 4 and keeps a world (`runtime/coop_world.c`).

A connection is TCP. Everything on it is lines of at most 8189 bytes that end in a newline; a tab is the only control character. The first character is the line's type. A type the room does not know is not passed on.

## Coming in

1. The room says `I <number> - v11`: the player's number. When all places are taken it says `X full` and ends the connection.
2. The game says `~proto 11 m=<mods> p=<password>` within five seconds. `mods` is a hash of the enabled mods. `password` is the FNV-1a 64 of `totk-coop-pw:` and the password, in hex, or 0.
3. The room refuses with `X version 11`, `X password` or `X mods <hash it wants>`, or lets the player in. Only then does the player get other players' lines, and they get theirs.

The room wants the mods it was started with; without any, those of the first player, until everyone has left. `any` turns the check off. The password hash keeps strangers out of a room; it is not encryption, and neither is anything else here.

## Versions

Everyone in a session has the same version (`COOP_PROTO`). Raise it when an older game would misread a line or miss one it needs. A new line type or a new field at the end of a line that an older game can ignore does not need it.

## From the room

| Line | Says |
| --- | --- |
| `c <player> <moons> <rests> <players>` | whose clock and weather count (-1: nobody's), its Blood Moons and rests so far, how many play. After every arrival and departure. |
| `~world <id>` | a server's world, 8 hex digits, before the world itself. A reset gives a new one. |
| `G?` | a server to its first player: send all your progress. It ends in `G!`. |
| `a ...` | the areas where everyone plays alone (`runtime/coop_areas.c`). |
| `?<8 hex digits>`, `=<the same>` | a ping and its answer. Both sides ask; at most 8 a second are answered, before the lines around them. |

## From players

| Lines | About | Go to |
| --- | --- | --- |
| `P` `W` `B` `f` | the player's pose, looks, map, ground; the second field is the player's own number | everyone |
| `E` `F` `L` | enemies, their things, Constructs | everyone |
| `H <enemy> <damage> <owner> <number>` | a hit | the enemy's owner; each number once |
| `i` | items lying about | everyone |
| `x` `h` | effects, sounds and hits on the player (below) | everyone |
| `O` `U` `R` `J` | objects, from builds before 1.8, with `@<map>` | players on that map, and those whose map is not known |
| `y` `z` `w` `g` `v` `T` | moved things, pushes, things made in play, glue, devices, triggers (below) | everyone |
| `V` | devices, from builds before 1.8 | everyone |
| `N` | enemies beaten, for the counts (below) | everyone |
| `G` `S` `A` `M` `Q` `D` `b` `q` | progress, chests with a Sage's Will, items, map stamps and pins, quests, beaten enemies, broken things, rewards | everyone; a server keeps them |
| `C` `K` | clock, weather | everyone, from the reference only |
| `r` | a rest | the reference |
| `!` `%` `@` | text, gestures and requests, voice, as `!<own number><to>...`; `<to>` is a space, or for text and voice `l`, `t` or a player's number | everyone; to a number: that player alone. 4, 4 and 65 a second |

`l` is local: everyone gets the line, and a game leaves it out when its speaker is 60 m away or farther, or on another map. `t` is the speaker's team: everyone gets it too, and only games of that team show or play it.

| Line | Says |
| --- | --- |
| `x <own number> <place><e or s><+ or -> <key>` | an effect (`e`) or sound (`s`) of the game started (`+`) or ended (`-`) on the player: place 0 their body, 1 and up what they hold. The key is the game's own name of it |
| `h <own number> <place> <way> <speed> <kind> <flags> <more> <values> <values>` | a hit on or by the player, for its spark and sound: three numbers each for place, way and speed, then what the game's hit says of the two materials, `-` where it is not the player's |

Shared progress (`TOTK_COOP_PROGRESS=1`), flags and names of values as the game's hashes:

| Line | Says |
| --- | --- |
| `G <flag> <value>` | a flag of the world; what becomes of two different values is at the top of `runtime/coop_progress.c` |
| `G!` | that was everything: whoever just came in now settles its own progress with it |
| `A <item>` | this player has that ability or story item |
| `S Obj_SageWill 1 <chest>` | the chest with that Sage's Will was opened |
| `M + <layer> <kind> <x> <z>`, `M - <kind> <x> <z>` | a stamp on the map, put there or taken away |
| `Q <slot> <colour> <x> <y> <z>`, `Q <slot> -` | a pin; the reference repeats what it takes over |
| `N <count> <more>` | so many more of one enemy beaten; not kept by a server |

The reference is the hosting game, or on a server whoever has been there longest. When it leaves, the next one carries its count of Blood Moons and rests on.

A player's map is what its `B` lines say, for ten seconds after the last.

A player is disconnected when it sends a line that is too long or has control characters, more than 3000 lines a second for long, or when more than 1 MB waits for it. Its game joins again and catches up.

## The time of day

`C <seconds of the day> <three-hour block> <seconds into it> <flags, hex> <Blood Moons> <rests>`, once a second from the reference. A game that is more than 30 game seconds off sets its own clock; a reference whose time stands still is followed to the second. A higher number of Blood Moons is one to have at this game's next midnight, which is moved up to now.

`r <new time> <time before> <rests it knew of> <player>` is a rest. The reference takes it only if no other rest came in between, and its next `C` line counts it. The player who rested does not follow the reference's clock until then, or for 6 seconds.

## Things of the world

A thing's key is 16 hex digits and the same in every game: what the map placed has its place's own hash; what came out of the pouch or Autobuild starts with `a`, the number of the player who made it, and a count; what another thing left (a felled tree its trunk) has a key made of that thing's key, its name and which of that name it is. A place is `x y z` in metres and the rotation as a quaternion `x y z w`. Every line ends in the number of the player whose game says it, or has it where shown.

| Line | Says |
| --- | --- |
| `w + <key> <player> <name> <place>` | this player made it; again every 2 s while it moves and 6 s while it stands. Games without it make a copy. `w = ...`: the same for something held, for a game that never had it. |
| `w - <key> <player>` | it is gone |
| `y <key> <seconds> <place> <rests> <player> <held>` | where it is by the sender's clock, 30 times a second while it moves; `rests` 1 is the last word, said again every 20 s |
| `y e <key> <reason> <player>` | it died in its owner's game |
| `z <key> <vx> <vy> <vz> <player>` | this player pushed a thing another one has: the speed to add |
| `g + <key A> <body> <key B> <body> <12 numbers> <player>` | B is glued to A; the numbers are B's place as seen from A, a 3x4 matrix row by row. Again every 10 s from whoever moves the build. |
| `g - <key A> <key B> <player>` | and pulled off |
| `v <key> <on> <player>` | this player switched the device and pays for it. With ` r` at the end: said again, every 3 s while it is on. |

One game moves a thing at a time. Whoever holds it goes before one that only sees it move, then the lower player number; switching a device or gluing takes the whole build. The others show it 0.1 s behind, more while its lines come unevenly.

## The item lines

What a player lets go of, drops, throws or shoots is that player's (`runtime/coop_items.c`, `runtime/coop_shots.c`). It has the owner's number for it, a hexadecimal one. The others show a copy that nothing but its owner's word ends. A turn is a 3x3 matrix row by row.

| Line | Says |
| --- | --- |
| `i o <owner> <id> <actor> <x y z> <turn>` | here it lies: again every second at rest, 31 times a second at most while it moves. `i w` is thrown gear, a rod's shot or an arrow. After it, each only if it is so: ` @<actor>` what is fused to it, ` !p` a rod's shot, ` !a` an arrow, ` !as` one that sticks; last ` ~<vx>,<vy>,<vz>`, how fast it moves |
| `i x <owner> <id>` | it is gone |
| `i c <owner> <id> <player>` | this player wants to pick it up; the owner answers `i g`, it is theirs, or `i t`, it was taken already |
| `i k <owner> <id> <player>` | it is in this player's pouch: now the owner's own goes. Without it, the owner has it back after 5 s |
| `i s <owner> <id> <dx dy dz> <x y z> <actor or ->` | an arrow left the bow at that speed, from there, with this fused to it: the player's figure shoots one too. The copy flies by itself until it is off the way that the `i w` lines tell, and is led by them from then on |
| `i e <owner> <id> <x y z> <reason>` | it went off, for the game's reason (8 exploded, 9 burned, 11 shocked, 16 its life was over, 19 crushed) |
| `i p <owner> <id> <x y z> <why>` | a shot's flight ended; 3 and up: it hit something |
| `i b <owner> <id> <actor> <x y z> <turn>` | the light a Bright Bloom seed left |
| `i h`, `i f` | a hit that is another player's to feel; what was fused to a weapon or shield went off |
| `i y <player> <kind> <x y z>` | a disguised Yiga gave himself away there (0 a traveler, 1 a heap of leaves): for everybody within 150 m he does (`runtime/coop_ambush.c`) |

## The lines of broken things

`runtime/coop_breaks.c`. A reason is the game's own number for how a thing died.

| Line | Says |
| --- | --- |
| `b <key> <reason>` | it broke just now; with ` c <x> <y> <z>` a tree, felled that way |
| `b <key> <reason> p <resets>` | it stays broken; `<resets>` are the occasions that bring it back (`runtime/coop_reset.h`). An older game leaves them out |
| `b k <key> <reason> <kind> <x> <y> <z>` | it is gone until its area loads again: 1 a tree, 2 a burnt thing, 3 fused to a weapon |
| `b g <key>`, `b r <key>` | one of the last kind grew back; one that stays came back after all |
| `b o <key> <item> <n>` | ores one player mined, for every player's pouch |

## The lines of enemies

```
E <id> <name> <x y z> <turn: 3x3> <life> <ms> o <player> p <map place> [k <key>]
H <id> <damage> <player> <number>
F <id> <n> <x y z> <turn: 3x3> <name> <ms>
F x <id> <n> <reason> <name>
D <map place> [r]
D? <map place> <x y z> <player>
```

`<id>` is a name that only the enemy's own game knows it by. One game runs an enemy: the one whose player is nearest. In a
fight (somebody within 25 m) it passes to whoever has been nearer by 2 m for 2.5 s; else only once its player is more than 60 m off and
somebody else has been nearer for 5 s. A player whose world stands still, in a cutscene, passes it on after 0.7 s to one within 60 m
who is free. In a dispute the lower player number has it. An `E` line goes
only to games with a player within 130 m, every 28 ms while it moves (90 ms when nobody else is within 50 m) and every 200 ms
while it stands. `<ms>` is the sender's clock, by which the copy is held a moment late (`runtime/coop_clocks.c`).

`F` is a thing out of an enemy's hands, the `<n>`th of that name it had; `F x` says that it ended, with the game's reason.
`D` keeps an enemy of the map beaten until a Blood Moon, `r` when it was beaten a while ago; `D?` asks its game whether it is.
`runtime/coop_foes.c`, `coop_thrown.c`, `coop_beaten.c`.

## The pose and looks lines

`P` and `W` have tab-separated fields (`runtime/coop_pose.c`). A game reads the ones it knows; more may follow.

| Field of `P` | What |
| --- | --- |
| 1, 2 | the player's number; when the pose is from, in ms of the sender's clock |
| 3 to 6 | x, y, z; the rotation as a quaternion `x,y,z,w` |
| 7, 8 | the animation and its frame `<name>:<frame>`; the most stamina |
| 9, 10 | `R<8 hex digits>`: rescues are on, and the number of this fall. The hosting game's answers to players 1 to 4, left out while there are none |
| 11 | Link's 127 bones, or empty: every second pose has them |
| 12 | `weapon,bow,shield,charge,arrow,device,device,energy,most energy`; 1 drawn, 2 put away, 3 thrown |
| 13 | the horse: `name,colour,feet,nature,mane,reins,saddle,ridden,x,y,z,x,y,z,w,47,<bones>,<place on the saddle>,<hands on the reins>` |
| 14 | the open glider: `x,y,z,x,y,z,w,<count>,<bones>,<bone it hangs from>,<place there>` |
| 15 to 17 | `life,most,falling`; 1 while travelling; the connection (`runtime/coop_netstat.h`) |
| 18 | `fps,KB waiting,ms per pass,menu open,level`; menu 2: this player's world stands still, in a cutscene or a pop-up |

Bones are base64 of 14 bytes each: the rotation as four 16-bit numbers and the place in mm as three. The level says what else a game understands. A game sends only what all the others do, and one that does not say is level 0.

- Level 1: `~` for a horse or glider that is still there and whose bones come with the next pose.
- Level 2: `*` and base64 of what changed since the last whole bones: their 16-bit id, a bit per bone that turned, a bit per bone that moved, then 6 bytes for each of the first (the three smaller parts of the quaternion, 15 bits each, and which one is missing) and 6 for each of the second. Whole bones come every 2 seconds, and as soon as someone new is there. Standing, this is 0.2 KB in place of 2.4.

The time in field 2 goes by the game's own steps, which is how far it moved the player, and only follows the real time slowly. Shown by the time each frame was done, an even glide would jerk.

`W` is sent when it changes and every five seconds: number, name, head, upper, lower, character, `weapon[+fused]|shield[+fused]|bow`, three dyes (hex, 0 none, 1 blue to 15 grey), ZGW's first seven colours, the name's colour, `plugins_pose_options` in hex, the patches' signature, ZGW's other three colours and, for a player in a team, its number: 1 red, 2 blue, 3 green, 4 yellow.

## A server's world

The server keeps the last line of everything that stays: progress, items, stamps, pins, beaten enemies, broken things and rewards not yet paid. Whoever comes in gets all of it as ordinary lines. When a player's line changes nothing, it is not passed on. At a Blood Moon of the reference the beaten enemies and the things that come back are forgotten.

It lives in the state folder as `catchup.txt` and `beaten.txt`, the same lines as on the wire. It is saved every 30 seconds if it changed, when the last player leaves and when the server ends. `backups/` holds the newest 100 copies: one before each arrival, reset and rollback, if something changed since the last.

## The server's window

The status port (the game's plus 1) answers every connection with lines of tab-separated fields and ends it:

| Line | Fields |
| --- | --- |
| `S` | version, places, started, now (Unix seconds) |
| `p` | number, since, address, map, name, figure |
| `r` | reference, Blood Moons, rests |
| `k` | progress values, beaten enemies, 1 when the world is whole |
| `e` | when, what happened; oldest first, the last 20 |

The control port (plus 2) listens on 127.0.0.1 only and takes one line: `list`, `reset` or `rollback <backup>`. The last two disconnect everyone. The answer begins with `ok` or `error`; `list` answers `b <file> <bytes>` for every backup, newest first, and a `k` line with the counts and how many are kept.

## Tests

    python tests/coop_relay_test.py <totk-coop-server.exe> [<an older one>]
    python tests/coop_slow_link_test.py <totk-coop-server.exe>
    python tests/coop_bad_link_test.py <totk-coop-server.exe>
    python tests/coop_server_view_test.py <totk-coop-server.exe>

The first checks every rule here against the program. With a second program it also sends both the same random lines and compares what comes out.
