// What one player breaks is broken for all: walls, crates, ores, ivy, trees (coop_breaks.c).
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct Cpu Cpu;

void coop_breaks_line(const char *line);              // the network: a "b" line
size_t coop_breaks_list(char *out, size_t cap, int *from, int ours);   // for who comes in: what is broken by now, or by this game; *from 0 at first, -1 at the end
void coop_breaks_tick(Cpu *c, double t);              // the game thread, every frame

// From the hooks, on any of the game's threads:
void coop_breaks_died(uint64_t actor, int reason);    // a death was accepted
void coop_breaks_made(uint64_t actor, uint64_t maker);   // an actor was made
void coop_breaks_fused(uint64_t actor);               // it is part of Link's weapon or shield now
