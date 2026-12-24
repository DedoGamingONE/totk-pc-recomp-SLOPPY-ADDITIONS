// Who this game's enemies go for (coop_target.c).
#pragma once
#include <stdint.h>
struct Cpu;

// Each present: this game's Link (0: none) and its player number. Takes the other players' places from coop_player.c.
void coop_target_tick(uint64_t link, int me);
// Network thread, four times a second: begin, every enemy near Link, end. off: nobody else plays.
void coop_target_begin(const float link[3], double t);
void coop_target_enemy(uint64_t enemy, const char *name, const float pos[3]);
void coop_target_end(void);
void coop_target_off(void);
// Tests: a stand-in for another player at this place; one enemy's state for the log.
void coop_target_test(const float at[3]);
void coop_target_stats(uint64_t enemy, char *out, int cap);

// The game's own steps, from coop_hooks.c.
void coop_target_before_refresh(uint64_t record);               // it takes a target record's places anew
void coop_target_after_refresh(uint64_t record);
uint64_t coop_target_perceived(uint64_t enemy, uint64_t thing); // a sensor picked this up: what the enemy gets
void coop_target_sensed(struct Cpu *c);                         // the enemy's sensors are done
void coop_target_look(uint64_t thing, uint64_t out);            // the point to look at on a thing was put here
int coop_target_actor_pos(uint64_t ref, uint64_t out);          // an actor's place is asked for: 1 = answered here
