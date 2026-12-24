// Which ground every player is on, and the ground around the others kept solid in this game (coop_ground.c).
#pragma once
#include <stdint.h>
typedef struct Cpu Cpu;
enum { COOP_GROUND_UNKNOWN = -1, COOP_GROUND_NONE, COOP_GROUND_SURFACE, COOP_GROUND_DEPTHS };   // NONE: a shrine, a cave, a loading screen
int coop_ground_own(void);                        // any thread
int coop_ground_of(int id);                       // another player's; NONE when they have not said it for a while
int coop_ground_heard(int id, int ground);        // the network: they said it; 1 when it is new
void coop_ground_area(int slot, int id, const float pos[3]);   // the game thread: the world around player id is kept alive here; pos NULL: no longer
void coop_ground_tick(Cpu *c, uint64_t loader);   // coop_hooks.c: after the game's own map loading, each update
void coop_ground_counts(uint32_t *asked, uint32_t *loaded);
