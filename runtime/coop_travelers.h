// Road travelers, carriages and the roaming dragons, in the same places for everyone (coop_travelers.c).
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct Cpu Cpu;
void coop_travelers_frame(Cpu *c, uint64_t manager);   // coop_hooks.c: the game's own update of them
void coop_dragons_frame(Cpu *c, uint64_t manager);
size_t coop_travelers_lines(char *out, size_t cap, int now);   // the reference's lines; now: a player joined
int coop_travelers_line(const char *line);             // a follower: 1 when it was one of these
int coop_roaming_dragon(const char *actor_name);       // never sent or copied as an enemy
