// Puppets: actors this game makes to stand for something of another player's: their Link, their horse, their open glider. A
// puppet is asked for, taken when that very request is met, put where its owner has it each frame, posed with its owner's
// bones, and deleted again. What each kind is, and wears, is in coop_figures.c and coop_mounts.c. The game thread unless said.
#pragma once
#include "coop_body.h"
#include "coop_figures.h"
#include "coop_game.h"
#include "coop_player.h"

// One puppet of each kind per other player. A slot is the player's number, except 0: a hosting game (player 0), or a server's
// fourth player (4). They never meet: a hosting game has no player 4, a server no player 0.
enum { SLOTS = 4 };
int slot_of(int id);
int id_of(int slot);

typedef struct {
    uint64_t actor, watch, model;   // the live actor; the request it comes from; its body model
    CoopRef ref;
    double asked;
    uint64_t posed;                 // the model the hook writes, 0 none (atomic, as the next two)
    uint32_t side, bones;           // which of its two sets of bones is whole, and how many
} Puppet;
enum { PUPPET_FIGURE, PUPPET_HORSE, PUPPET_GLIDER, PUPPET_KINDS };
extern Puppet g_puppet[PUPPET_KINDS][SLOTS];
uint64_t puppet_actor(int kind, int slot);   // any thread
int puppet_stands(Cpu *c, int kind, int slot, const char *name, const CoopBody *b, double t, const CoopSetting *with, int n);   // made when there is none: 1 once it stands
int puppet_gone(int kind, int slot);         // the game itself deleted it
void puppet_drop(Cpu *c, int kind, int slot, const char *why);
void puppet_place(Cpu *c, int kind, int slot, const CoopBody *b);
void puppet_pose(int kind, int slot, const CoopBody *b, const int16_t *map, float stretch);
int near_enough(const float pos[3], const float me[3]);

// The pointer at each offset in turn; 0 as soon as one is missing.
uint64_t coop_steps(uint64_t a, const uint32_t *step, int n);
#define STEPS(from, ...) coop_steps(from, (const uint32_t[]){__VA_ARGS__}, (int)(sizeof((uint32_t[]){__VA_ARGS__}) / 4))
static inline uint64_t actor_eu(uint64_t a) { return coop_actor_part(a, COOP_PART_WORN); }    // what it wears and holds
static inline uint64_t actor_bind(uint64_t a) { return coop_actor_part(a, COOP_PART_BIND); }  // what it hangs from
static inline uint64_t actor_body(uint64_t a) { return STEPS(coop_actor_part(a, 8), 0x28); }  // the model of its body

// A model's bones: its unit [[m+0x40]+0xe8] has the skeleton at 0x110: the file's first (the count at its 0x38), and the bones as
// the game poses them at 0x18.
enum { BONE_SIZE = 0x60 };
typedef struct { uint64_t unit, skeleton, bone; int n; } Bones;
int model_bones(uint64_t model, Bones *b);

void bind_bone(uint64_t bind, const char *bone);
void bind_to(Cpu *c, uint64_t bind, const CoopRef *to, const char *bone);
int done_first(Cpu *c, uint64_t first, uint64_t then, int on);

uint64_t figure_actor(int slot);                                             // coop_figures.c, any thread
void figures_tick(Cpu *c, int slot, const float me[3], double t);
enum { NO_COLOUR = -1 };
int gear_wear(Cpu *c, uint64_t gear, int slot, const char *name, uint32_t colour);   // puts a piece on, by its actor's name
void figures_away(Cpu *c, int slot);
void figure_bursts(Cpu *c);
int horse_carries(int slot);                                                 // coop_mounts.c
