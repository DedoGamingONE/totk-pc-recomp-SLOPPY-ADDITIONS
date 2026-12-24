// Signals of the map's logic (sensors, switches, powered devices) shared by all players (coop_triggers.c).
#pragma once
#include <stdint.h>
void coop_trg_group(uint64_t group, int alive);   // any thread: the game made a logic group, or is about to take it down
void coop_trg_line(const char *line);             // the network: a T line
void coop_trg_tick(void);                         // the game thread, every frame
