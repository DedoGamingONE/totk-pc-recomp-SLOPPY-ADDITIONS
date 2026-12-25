// The actor spawner (spawner.c): the Cheats tab's Spawn group, the spawn-again key and the input script's SPAWN line.
#pragma once
#include "spawn_setup.h"

#ifdef __cplusplus
extern "C" {
#endif

struct Cpu;

int spawner_supported(void);                     // 1 on a game version whose create and delete calls are known
// The list (spawn_list.c), made on the first call from the game's files as this start serves them, mods included
int spawner_category_count(void);                // the categories with an actor, in menu order; 0 when there is no list
const char *spawner_category(int c);             // its id: "enemies", "weapons", ... (the menu names it)
int spawner_item_count(int c);
const char *spawner_item_actor(int c, int i);    // the actor the game creates
const char *spawner_item_mod(int c, int i);      // the mod that adds it, "" for the game's own
const char *const *spawner_item_names(int c);    // the names the game shows, item_count of them
const char *spawner_find(const char *typed);     // the list's actor for a typed actor or shown name (any case), or NULL

// The Spawn group's settings (TOTK_SPAWN_*) as a setup without names; and a setup's numbers into the settings
void spawner_setup_from_settings(SpawnSetup *s);
void spawner_setup_to_settings(const SpawnSetup *s);
// Ask for a setup's actors, or for one piece of armor in the inventory; the next game pad reads make them, a few at a time. An actor may be given by its shown name.
// 1 when queued, 0 when the queue is full or a name or value is not valid.
int spawner_request(const SpawnSetup *s);
// "<actor> [weapon=<actor>] [shield=..] [bow=..] [fuse=..] [drop=..] [count=<n>] [size=<%>] [health=<n>] [distance=<m>]
// [place=link|camera|spot] [spot=<x>,<y>,<height>] [offset=<right>,<up>,<forward>] [value=<Key>=<Value>]...": the input
// script's SPAWN line. What it does not name comes from the settings. "remove" takes the spawned actors away, "setup
// <name>" spawns a saved setup, "report" logs the spawned actors' place, size and life, "hurt <n>" hits them. 1 when queued.
int spawner_command(const char *line);
int spawner_drop(const char *actor, const char *fuse, int count);   // count of them right in front of Link, with fuse
                                                 // ("" for none) on each: a dropped item's copies
                                                 // (player_cheats.c); the spawn-again key keeps its own. As above
int spawner_link_spot(float spot[3]);           // where Link stands, as SpawnSetup.spot; 0 without a loaded save
int spawner_again(void);                         // the last request again (the spawn-again key); 0 when there is none
void spawner_remove_all(void);                   // take away every actor the spawner made that is still there
int spawner_alive(void);                         // how many of them are still there
unsigned long long spawner_last(void);           // the newest of them that is there, 0 for none
// The last result for the menu: SPAWN_NONE .. SPAWN_FULL; *n the actors made or taken away, *result the game's
// code when it made none, actor (cap bytes) the actor asked for
// SPAWN_GIVEN .. SPAWN_FULL: a piece of armor went into the inventory, is there already, or found no room.
enum { SPAWN_NONE, SPAWN_MADE, SPAWN_REFUSED, SPAWN_NO_SAVE, SPAWN_REMOVED, SPAWN_NO_MANAGER, SPAWN_GIVEN, SPAWN_HAVE,
       SPAWN_FULL };
int spawner_status(int *n, unsigned *result, char *actor, unsigned cap);

// The saved setups (spawn_setups.c), by file name without ".txt" (spawn_file_name_ok)
int spawn_setup_save(const char *name, const SpawnSetup *s);   // 1 when it is on the disk
int spawn_setup_load(const char *name, SpawnSetup *out);       // 0 read; else the bad line, or -1 for a bad name
int spawn_setup_delete(const char *name);
int spawn_setup_list(char (*names)[SPAWN_FILE_NAME], int cap); // in order; how many

void spawner_guest(struct Cpu *c);               // once per game pad read (ov_input.c npad_states): does the work
int spawner_gives(void);                         // a piece of armor was asked for: armor_sets.c keeps its site on
void spawner_frame(struct Cpu *c);               // between the main loop's frames (armor_sets.c): armor into the inventory

#ifdef __cplusplus
}
#endif
