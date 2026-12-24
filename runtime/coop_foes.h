// The enemies of a session: which game runs which, copies of theirs here and of ours there (coop_foes.c), what they throw
// (coop_thrown.c), and the ones that stay beaten (coop_beaten.c).
#pragma once
#include "coop_body.h"

typedef struct {
    uint64_t actor, record, place, made;   // place: the map's, 0 made in play; made: then its key by who made it (coop_made.h), 0 none
    char name[48];
    float pos[3];
    int life, life_was;                    // now, and at the look before: -1 none or not seen then
    int copy;                              // another game runs it
} Foe;

void coop_foes_line(const char *line);           // the network: an E or H line
size_t coop_foes_lines(char *out, size_t cap);   // the network thread: what is due of this game's own
void coop_foes_tick(Cpu *c, double t);           // the game thread, every frame; t: the world's clock
void coop_foes_left(void);                       // any thread: the session is over
const Foe *coop_foes_here(int *n);               // the game thread: as of the last look, four times a second
int coop_foe_owner(uint64_t place, const float pos[3]);   // the player whose game runs that one of the map, -1 not settled yet
int coop_foe_shared(uint64_t actor);             // this game's own and near somebody else
uint64_t coop_foe_copy(uint64_t id);             // the copy here of what is `id` in its own game, 0 none
int coop_foe_from(uint64_t id);                  // whose

int coop_hands_of(uint64_t who, uint64_t *out, int most);   // what an enemy, or Link, has in its hands
void coop_thrown_line(const char *line);         // an F line
size_t coop_thrown_lines(char *out, size_t cap);
void coop_thrown_died(uint64_t actor, int reason);   // any thread: the game let it die
void coop_thrown_tick(Cpu *c, double now, int looked);   // looked: the list of enemies is new

void coop_beaten_start(void);                    // reads the save's list
void coop_beaten_line(const char *line);         // a D line
size_t coop_beaten_list(char *out, size_t cap, int *from, int ours);   // for a new player, from *from on; -1 when it is all; ours: only what was beaten here
void coop_beaten_tick(Cpu *c);                   // after each look
void coop_beaten_ask(uint64_t place, const float pos[3]);   // its owner shows nothing of it: is it beaten there?
int coop_beaten(uint64_t place);
