// What one hears and sees of the other players besides their bodies: the effects and sounds the game makes on Link, on what he
// holds, and where he is hit or hits something, made again on his figure in the other games. How: coop_effects.c.
#pragma once
#include <stdint.h>
typedef struct Cpu Cpu;

// The game's hooks (coop_hooks.c), any of its threads.
void coop_effect_started(uint64_t user, uint64_t call);   // an actor's effects or sounds, and the one of them that starts
void coop_hit_shown(uint64_t hit);                        // the spark and the sound of a hit are asked for

void coop_effects_line(char *line);           // the network thread: an "x" or "h" line
void coop_effects_tick(Cpu *c, double t);     // the game thread, each frame
