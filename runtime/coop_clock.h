// One time of day, one Blood Moon and every rest shared in a session (coop_clock.c).
#pragma once
#include <stddef.h>
#include <stdint.h>
struct Cpu;

void coop_clock_tick(double now);                    // the game thread, each frame in a world
void coop_clock_line(const char *line);              // the network: the reference's C line, or a player's r line (a rest)
size_t coop_clock_say(char *out, size_t cap);        // the reference, once a second: its C line
// The network: this game became the reference (moons and rests so far, as the room counts them), or another did / nobody is.
void coop_clock_lead(int moons, int rests);
void coop_clock_follow(void);
int coop_moon_playing(void);                         // the game brings everything back right now
unsigned coop_moons_seen(void);                      // Blood Moons in this game so far, also those it makes when memory runs short
uint64_t coop_event_running(void);                   // the game thread: the event that plays now, 0 none

// The hooks (coop_hooks.c):
void coop_clock_set(struct Cpu *c);                  // an event sets the time: the game's call, then a rest goes to everyone
void coop_clock_step(struct Cpu *c);                 // the game moves its clock on: another player's rest first, then its call
