// Where a copy of another player's thing is drawn, whatever this game's physics just did with it (coop_pins.c).
#pragma once
#include <stdint.h>
void coop_pin(uint64_t actor, const float pos[3], const float turn[9]);   // the game thread: for the next quarter second at most
void coop_pins_tick(void);                                                // the game thread, every frame
// coop_hooks.c, as the game takes an actor's place from its body (job threads, every actor): is it pinned, and its place then
int coop_pose_pinned(uint64_t actor);
void coop_pose_override(uint64_t actor, uint64_t place);
