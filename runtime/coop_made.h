// What the game makes in play, not the map: devices out of the pouch, a felled tree's trunk, Autobuild's parts (coop_made.c).
// Every shared thing has a key that is the same in every game: its place's hash, or for these one given here.
#pragma once
#include "coop_body.h"
void coop_made_line(const char *line);                          // the network: a w line
void coop_made_note(uint64_t actor, uint64_t maker, uint64_t kind);   // the game's create job (any thread): it made an actor
void coop_made_died(uint64_t actor);                            // a creature's death was accepted here
void coop_made_tick(Cpu *c, double now);
void coop_made_see(uint64_t actor, const char *name, double now);     // a live actor without a place, from the walk
uint64_t coop_made_missing(Cpu *c, uint64_t key, const CoopSpot *s, int from, double now);   // someone moves what this game lacks: made here when near
void coop_made_called(uint64_t key, const char *name, const CoopSpot *s);   // tells the others the name of what is held here
int coop_made_by_boss(uint64_t actor);                          // a boss's own part or shot: each game's own

uint64_t coop_key(uint64_t actor);                              // 0: not shared
int coop_key_made(uint64_t key);                                // a thing made in play that is known here
uint64_t coop_made_actor(uint64_t key);                         // its actor here, 0 none (yet)
// An enemy a placed thing made (a nest's) has a key too, so the same one is found in every game; 0 none.
uint64_t coop_made_enemy_key(uint64_t actor);
