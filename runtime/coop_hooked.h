// What the game's own steps tell the co-op: called by the hooks (coop_hooks.c) on whatever thread of the game is at that step.
// More of them are in the headers of the parts they belong to.
#pragma once
#include <stdint.h>
typedef struct Cpu Cpu;

// Things (coop.c, coop_items.c, coop_breaks.c). For those that answer: 1, the game is not to go on with it.
void coop_actor_created(uint64_t actor, uint64_t from, int ok);        // from: what it was made of
void coop_item_died(uint64_t life, int reason);                        // any actor's death, once
int coop_item_no_show(uint64_t part);             // picked up, and never had before: may it go without its show?
int coop_item_pickup(Cpu *c, uint64_t part, int way);                  // way 0: Link's button; 1: it flies to him, or a basket's
void coop_item_released(uint64_t container, uint64_t slot, uint64_t item);   // from Link's hands
void coop_item_dropped(uint64_t actor);                                // out of the pouch
void coop_gear_dropped(Cpu *c, uint64_t part, int was_down);           // out of the hand
void coop_weapon_thrown(Cpu *c, uint64_t part);
void coop_item_bloom(uint64_t seed, uint64_t where, uint64_t made);    // a Bright Bloom opens
int coop_fuse_request(uint64_t attach, uint64_t fuser);
void coop_fuse_commit(Cpu *c, uint64_t attach, uint64_t weapon);
void coop_ore_released(uint32_t id);                                   // a boulder lets go of what it held

// Shots and hits (coop_shots.c, coop_strike.c).
void coop_shot_before(uint64_t part, uint64_t from, uint64_t way);
void coop_shot(uint64_t part, uint64_t shot, const float from[3], const float way[3]);
enum { SHOT_TIMED_OUT = 1, SHOT_TOO_FAR, SHOT_HIT_WALL, SHOT_HIT_FOE };
void coop_shot_why(uint64_t actor, int why);                           // it is about to end
void coop_shot_end(uint64_t actor);
int coop_figure_eu(uint64_t gear);                                     // these are the things another player's figure wears
int coop_hit_refused(uint64_t from, uint64_t target, uint64_t sensor);
void coop_shots_tick(double t);   // the game thread, every frame: does an arrow of ours pass through a friend?
void coop_strike_step(Cpu *c);

// Other players' figures (coop_puppet.c, coop_figures.c, coop_mounts.c).
void coop_puppet_matrices(uint64_t model);
void coop_horse_neck(uint64_t model);       // coop_mounts.c: this game's horse looks at the closest player
void coop_battery_values(Cpu *c);                                      // v8: the energy shown, v9: of how much
void coop_glide(uint64_t actor, int on);

// The world around the others (coop_ground.c, coop_travelers.c).
void coop_ground_tick(Cpu *c, uint64_t loader);
void coop_travelers_frame(Cpu *c, uint64_t manager);

// The weapon pictures in the quick menu (coop_icons.c).
int coop_icons_changing(Cpu *c, uint64_t gear, unsigned hand, int slot, uint64_t held, uint64_t data, uint64_t entry);
int coop_icons_outdated(Cpu *c, uint64_t manager, uint64_t model, uint64_t fused, uint64_t data, uint64_t entry, uint64_t fusion);
