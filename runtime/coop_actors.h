// What every co-op module uses: the game's live actors (coop_actors.c), and a line to the other players.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "platform/platform.h"

// The game thread. An actor's name; the build (glued set) it is part of, 0 none; each live actor, newest first, until fn
// returns nonzero (the actor it stopped at, or 0).
int coop_actor_name(uint64_t actor, char out[48]);
uint64_t coop_actor_build(uint64_t actor);
uint64_t coop_actor_each(int (*fn)(uint64_t actor, const char *name, void *ctx), void *ctx);
uint64_t coop_actor_near(const char *name, int whole, float metres);   // the nearest to Link of that name, or (whole 0) whose name begins so
int coop_actor_place(uint64_t actor, float pos[3]);
int coop_actor_turn(uint64_t actor, float turn[9]);
void coop_actor_write(uint64_t actor, const float pos[3], const float turn[9]);   // the actor alone, not its bodies
enum { COOP_LIFE_MOST = 1000000 };
uint64_t coop_life_at(uint64_t actor);          // where it is kept, 0 none
int coop_life(uint64_t actor);                  // -1: it has none
int coop_life_set(uint64_t actor, int life);    // 0 kills it: it falls, and drops what it has

// Its parts, by where they are in its table of parts; 0 without one.
enum { COOP_PART_BIND = 0x18, COOP_PART_BODIES = 0x50, COOP_PART_ATTACH = 0x120, COOP_PART_BRAIN = 0x158, COOP_PART_ELEMENT = 0x180, COOP_PART_LIFE = 0x1c8,
       COOP_PART_PIECE = 0x208, COOP_PART_WORN = 0x230, COOP_PART_DAMAGE = 0x2f8, COOP_PART_ITEM = 0x3d8, COOP_PART_GRIP = 0x480 };
uint64_t coop_actor_part(uint64_t actor, int which);
uint64_t coop_worn(uint64_t who, int slot);     // the piece it wears there: 0 weapon, 3 bow, 4 shield
int coop_clothes_of(uint64_t who, char out[3][48]);   // the names of what it has on now: head, upper, lower, "" nothing found; 0: nothing at all
uint64_t coop_fused_to(uint64_t piece);         // what is fused to a weapon or shield

// An actor remembered: coop_ref is 0 once it is gone, also when another has its address since. coop_linked: the game's own such link.
typedef struct { uint64_t actor, data; uint32_t id; } CoopRef;
void coop_ref_set(CoopRef *r, uint64_t actor);
uint64_t coop_ref(const CoopRef *r);
uint64_t coop_linked(uint64_t link);
int coop_links_open(void);                   // around a game's function that follows such references: they lead nowhere between two frames
void coop_links_close(int opened);
int coop_links_shut(int on);                 // the game's main thread, around its list of awaited actors: 0: open now, leave the list for the next frame

double coop_now(void);             // the world's clock in seconds: stands still while the game does; below 0 with no world
void coop_put(uint64_t at, const void *v, size_t n);   // writes game memory
void coop_say(const char *line);   // any thread: one whole line to everyone in the session (coop_say.c)
size_t coop_say_take(char *out, size_t cap);   // the network thread: what waits, whole lines
int coop_world_role(void);         // 1 this game is the world reference, 2 it follows one, 0 no session
int coop_self(void);               // this game's player number, -1 outside a session
int coop_same_place(int id);         // is player id on the same map as this game's? 1 while not known
int coop_boss_name(const char *actor);   // a boss: every game fights its own, only the life is shared

// Reads of game memory that cannot fault: 0 where there is nothing to read.
static inline int coop_get(uint64_t a, void *out, size_t n) { return a >= 0x10000 && plat_mem_read(a, out, n); }
static inline uint64_t coop_get64(uint64_t a) { uint64_t v = 0; return coop_get(a, &v, 8) ? v : 0; }
static inline uint32_t coop_get32(uint64_t a) { uint32_t v = 0; return coop_get(a, &v, 4) ? v : 0; }
// Is this the address of a game object (aligned, where the game's heaps can be)?
static inline int coop_object(uint64_t p) { return p >= 0x10000000ull && p < 1ull << 39 && !(p & 7); }
