// The save's word on what the map placed: gone or not (coop_keys.c). The game thread, but for coop_key_forget.
#pragma once
#include <stdint.h>
typedef struct Cpu Cpu;

int coop_keys_ready(void);                            // a save is loaded and its table is there
int coop_key_gone(uint64_t place, int32_t *hint);     // 1, 0, or COOP_KEY_NONE: the save has no such place. hint: where it was, -1 at first; or NULL
enum { COOP_KEY_NONE = -1 };
uint32_t coop_key_resets(uint64_t place);             // what brings it back (coop_reset.h); COOP_RESET_NONE without a place in the save
int coop_key_set_gone(Cpu *c, uint64_t place);        // 0: not now, the game has enough to write
int coop_mark_dead(Cpu *c, uint64_t actor);           // the whole record of a death, as the game makes it: its camp counts it, its key is set
void coop_key_forget(uint64_t place);                 // any thread: it is to come back; until it does and the game has saved, over restarts
void coop_keys_tick(Cpu *c);
