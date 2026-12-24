// One weather for the whole session (coop_weather.c). "The reference" is the game whose world the session follows
// (coop.c world_ref); the others are followers.
#pragma once
#include <stddef.h>
#include <stdint.h>
struct Cpu;

// The reference's "K" lines (coop_weather.c has their form). all: every climate, for a player who just joined; else what
// changed, once a second. Returns the bytes written, whole lines only.
size_t coop_weather_lines(char *out, size_t cap, int all);
void coop_weather_line(const char *line);        // a follower got one of them (network thread)
void coop_weather_tick(double t);                // a follower, each present: the reference's forecast into this game
void coop_weather_role(int reference);           // this game became (1) or stopped being (0) the reference
void coop_weather_left(void);                    // the session ended: this game's own weather again
void coop_weather_test(int value);               // test: this weather, all three days, where Link is; -1: a sun shower
// The game asks for a climate's weather now (the call at main+0x22da14, coop_hooks.c): answers for it.
void coop_weather_asked(struct Cpu *c, uint64_t game_function);
