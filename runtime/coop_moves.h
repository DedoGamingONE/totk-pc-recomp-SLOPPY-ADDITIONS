// Things that move: carried, pushed, driven, thrown about by a blast. One game moves each, the others' copies go along
// (coop_moves.c). The game thread, but for the lines and where it says otherwise.
#pragma once
#include "coop_body.h"
void coop_moves_line(const char *line);          // the network: y and z lines
void coop_moves_tick(Cpu *c, double now);
uint64_t coop_key_actor(uint64_t key);           // the thing of that key here, 0 none (yet)
void coop_moves_take(uint64_t key, uint64_t actor, double now);   // this game moves it from now on
void coop_moves_give(uint64_t key);              // another does
int coop_moves_mine(uint64_t key);
int coop_moves_held(uint64_t key);               // in this player's hands
int coop_moves_theirs(uint64_t key);             // any thread: another game moved it last
int coop_moves_driven(uint64_t key);             // another game is moving it now
int coop_moves_copies(uint64_t *actors, int most);   // the actors here that another game moves
typedef struct { uint64_t key, actor; int whose, moves; } CoopMoving;
int coop_moves_list(CoopMoving *out, int most);      // all of it, for the tests
void coop_moves_died(uint64_t actor, int reason);    // the game's death request, any reason
void coop_moves_made(uint64_t actor);            // any thread: the game made an actor
