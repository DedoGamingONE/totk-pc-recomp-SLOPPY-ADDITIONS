// What a player lets go of is in every world: one of them owns it, the others show a copy, and whoever picks it up asks its owner
// first, so nothing is taken twice (coop_items.c). Shots from a bow or a fused part are such things too (coop_shots.c).
#pragma once
#include <stdint.h>
typedef struct Cpu Cpu;

int coop_items_on(void);                     // TOTK_COOP_ITEMS=0 switches it off
void coop_items_line(const char *line);      // the network: an "i" line
void coop_items_tick(Cpu *c, double t);      // the game thread, every frame, no lock held
void coop_items_died(uint64_t actor, int reason);
int coop_items_copied(uint64_t actor);       // it is, or was, a copy of another player's: nothing about it is told to them

// The rest is between the two files. What an item is:
enum { ITEM_THING, ITEM_THROWN, ITEM_BALL, ITEM_ARROW };   // let go or dropped; thrown gear; a rod's shot; an arrow of Link's
void coop_item_share(uint64_t actor, int kind, const char *fused);   // this game's, from the moment it is live
int coop_item_ours(uint64_t actor);          // the kind of our own shared thing, -1 none
int coop_item_wielder(uint64_t part);        // is this fused to something Link threw?
void coop_item_ended(uint64_t actor, int why);   // our ball or arrow is done; why: the wire's (0: back in its pool)
void coop_items_say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// Asked for every hit, so without a lock.
int coop_item_is_copy(uint64_t actor);       // a copy shown now
int coop_item_is_our_arrow(uint64_t actor);

// coop_shots.c
void coop_shots_line(char kind, int player, unsigned victim, const char *rest);   // "i h"
enum { COOP_VOLLEY = 8 };                                       // arrows of one shot
typedef struct { float from[3], way[3]; } CoopShot;
int coop_shots_fire(Cpu *c, int player, const CoopShot *shot, int most, uint64_t arrow[COOP_VOLLEY]);   // their figure shoots: how many arrows, 0 not yet
int coop_shots_flying(uint64_t arrow);
void coop_shots_string(uint64_t figure);      // the arrow that is ready is on its string
void coop_shots_end_copy(Cpu *c, uint64_t actor, int arrow, const float at[3], int why);
void coop_shots_sleep(Cpu *c, uint64_t arrow);
void coop_shots_harmless(Cpu *c, uint64_t ball);
void coop_ambush_line(int player, unsigned which, const char *rest);   // coop_ambush.c
void coop_ambush_tick(void);
int coop_shots_stuck(uint64_t arrow);
int coop_shots_died(uint64_t actor, int reason);   // 1: it was an arrow's, and is dealt with
void coop_shots_made(uint64_t actor, uint64_t maker);
