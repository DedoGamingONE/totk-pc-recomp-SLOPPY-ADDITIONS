// What the co-op costs this game, in the log (coop_load.c): a line a minute, and one when the game stutters.
#pragma once
#include <stdint.h>

#include "platform/platform.h"
enum { LOAD_PROGRESS, LOAD_ENEMIES, LOAD_ITEMS, LOAD_BREAKS, LOAD_MOVES, LOAD_DEVICES, LOAD_PLAYERS, LOAD_TRIGGERS, LOAD_PARTS };
void coop_load_part(int part, uint64_t ns);
#define COOP_LOAD(part, work) do { uint64_t load_t_ = plat_now_ns(); work; coop_load_part(part, plat_now_ns() - load_t_); } while (0)
void coop_load_frame(uint64_t ns);               // the game thread, once a frame: the co-op's whole part of it
void coop_load_made(const char *actor_name);     // any thread: the game made an actor
void coop_load_heard(char kind);                 // any thread: a line came
