// Things of the world as the shared-object modules see them: a thing's rigid body and where it is, whether a player here has
// hold of it, and the game's own calls that move, make and remove it. 1.4.3. All on the game thread.
#pragma once
#include <stdint.h>

#include "coop_actors.h"
typedef struct Cpu Cpu;

typedef struct { float p[3], q[4]; } CoopSpot;

uint64_t coop_body(uint64_t actor);                              // its main rigid body, 0 none
int coop_body_spot(uint64_t body, CoopSpot *s);
int coop_body_velocity(uint64_t body, float v[3]);
int coop_body_steered(uint64_t body);                            // the game moves it along a path of its own (a lift, a gate)
void coop_body_drive(Cpu *c, uint64_t body, const float v[3], const float *w);   // metres and radians a second; w NULL: as it turns
void coop_body_move(Cpu *c, uint64_t body, const CoopSpot *s);   // this body alone, its speed kept
// Held there against its own will, this step: for a creature, whose own steering a speed or a move would lose to. `h` (zeroed when
// the body is new) remembers how the body lies in the engine's record of it; still: it also stops. 0: it has no such record.
typedef struct { uint64_t body; float centre[3], turn[4]; } CoopHold;
int coop_body_hold(CoopHold *h, uint64_t body, const CoopSpot *s, int still);
int coop_thing_put(Cpu *c, uint64_t actor, const CoopSpot *s);   // at once, with all its bodies; 0: it has none
int coop_thing_state(uint64_t actor);                            // the actor's state: 4 live, 7 and up leaving, -1 unreadable
static inline int coop_thing_live(uint64_t actor) { return actor && coop_thing_state(actor) == 4; }

int coop_thing_held(uint64_t actor);     // by this game's player: Ultrahand, Autobuild's preview or Recall, or its build is
int coop_thing_fused(uint64_t actor);    // it is part of a weapon or shield now, not a thing of the world
int coop_thing_fused_for(uint64_t actor, uint64_t who);   // or about to be: a piece `who` wears names it as its part
int coop_thing_loose(uint64_t actor);    // solid, and Ultrahand can take it

// The game makes an actor of that name there. The record it will appear under (coop_record_of), 0 when it refuses.
uint64_t coop_thing_make(Cpu *c, const char *name, const CoopSpot *s);

// The same, followed: `order` (0 before) is the game's own ticket for it. `with`: settings of the new actor, a text or a number.
// coop_order_ready each frame after: the actor once it is made, COOP_ORDER_FAILED, or 0 not yet. coop_order_drop calls it off.
typedef struct { const char *key, *text; int number; } CoopSetting;
#define COOP_ORDER_FAILED (~0ull)
int coop_thing_order(Cpu *c, const char *name, const CoopSpot *s, const CoopSetting *with, int n, uint64_t *order);
uint64_t coop_order_ready(Cpu *c, uint64_t *order);
void coop_order_drop(Cpu *c, uint64_t *order);
int coop_thing_remove(Cpu *c, uint64_t actor);
void coop_thing_mortal(uint64_t actor, int mortal);              // 0: whatever asks for its death, the game refuses
int coop_thing_die(Cpu *c, uint64_t actor, int reason);          // the game's own death; -1 nothing to ask, 0 refused, 1 it dies

// The record every actor stands on; what the map placed has its place's hash there, the same in every game.
static inline uint64_t coop_record_of(uint64_t actor) { uint64_t r = coop_get64(actor + 0x370); return coop_object(r) ? r : 0; }
static inline uint64_t coop_record_place(uint64_t record) { uint64_t h = coop_get64(record + 0x88); return h == ~0ull ? 0 : h; }
static inline uint64_t coop_placed(uint64_t actor) { return actor ? coop_record_place(coop_record_of(actor)) : 0; }   // that hash, 0 made in play
