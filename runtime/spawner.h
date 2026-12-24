// The actor spawner (spawner.c): the Cheats tab's Spawn group, the spawn-again key and the input script's SPAWN line.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

struct Cpu;

// What a spawn gives the actors besides their name: actor names (empty for the actor's own), each copied by the call
typedef struct SpawnGear {
    char weapon[64], shield[64], bow[64], fuse[64];
} SpawnGear;

int spawner_supported(void);                     // 1 on a game version whose create and delete calls are known
// The list (spawn_list.c), made on the first call from the game's files as this start serves them, mods included
int spawner_category_count(void);                // the categories with an actor, in menu order; 0 when there is no list
const char *spawner_category(int c);             // its id: "enemies", "weapons", ... (the menu names it)
int spawner_item_count(int c);
const char *spawner_item_actor(int c, int i);    // the actor the game creates
const char *spawner_item_mod(int c, int i);      // the mod that adds it, "" for the game's own
const char *const *spawner_item_names(int c);    // the names the game shows, item_count of them
const char *spawner_find(const char *typed);     // the list's actor for a typed actor or shown name (any case), or NULL

// Ask for count (TOTK_SPAWN_COUNT) actors in front of Link, or for one piece of armor in the inventory; the next game pad
// read makes them. gear may be NULL.
// 1 when queued, 0 when the queue is full or the name is empty or too long.
int spawner_request(const char *actor, const SpawnGear *gear);
// "<actor> [weapon=<actor>] [shield=..] [bow=..] [fuse=..] [count=<n>]": the input script's SPAWN line; "remove"
// takes the spawned actors away. count replaces the setting for this spawn only. 1 when queued.
int spawner_command(const char *line);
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

void spawner_guest(struct Cpu *c);               // once per game pad read (ov_input.c npad_states): does the work
int spawner_gives(void);                         // a piece of armor was asked for: armor_sets.c keeps its site on
void spawner_frame(struct Cpu *c);               // between the main loop's frames (armor_sets.c): armor into the inventory

#ifdef __cplusplus
}
#endif
