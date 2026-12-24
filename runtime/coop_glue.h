// Ultrahand's and Autobuild's glue, the same in every game (coop_glue.c).
#pragma once
#include "coop_body.h"
void coop_glue_line(const char *line);                       // the network: a g line
void coop_glue_tick(Cpu *c, double now);
int coop_build_turn(uint64_t part, int ours, double now);    // every part of its build is moved by this game / by another; how many
// Glues b to a, b's body so from a's: as this player (the game's call as Ultrahand makes it), or for another. The joint, 0 none.
uint64_t coop_glue_join(Cpu *c, uint64_t a, int body_a, uint64_t b, int body_b, const float b_from_a[12], int as_player);
void coop_glue_part(Cpu *c, uint64_t joint);                 // undoes one, as this player
// The hooks (coop_hooks.c), on the thread that glues: the bodies about to be joined and where each one's side of the joint is,
// then the joint; a joint about to go (destroy: for good), and any object the game frees.
void coop_glue_frames(uint64_t body_a, uint64_t body_b, uint64_t frame_a, uint64_t frame_b);
void coop_glue_made(uint64_t joint);
void coop_glue_unbond(uint64_t joint, int destroy);
void coop_glue_destroyed(uint64_t object);
