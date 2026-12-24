// Link's death in a session (coop_death.c).
#pragma once
#include <stdint.h>

void coop_death_tick(void);          // the game thread, every frame in the world
int coop_death_active(void);         // any thread: he is dying, or on his way back
void coop_die(void);                 // the game thread: nobody helped him up in time
unsigned coop_deaths(void);          // how often he died in this run
int coop_death_screen(void);         // any thread: the Game Over screen, until he has hearts again
int coop_save_known(void);           // the save he plays has been read

// The game's own steps, from coop_hooks.c.
int32_t coop_life_step(uint64_t word, int32_t old, int32_t damage);   // a life word after a hit
void coop_game_over(uint64_t player);          // his update asks for the Game Over
int coop_retry(const char *result);            // the Game Over screen's button: 1, it is to say nothing
int coop_retry_pause(void);                    // the pause of a Game Over is asked for: 1, not again
int coop_death_keeps_gear(int slot);           // the dying Link lets go of what he holds: 1, he does not
