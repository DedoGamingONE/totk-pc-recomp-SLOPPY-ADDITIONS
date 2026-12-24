// The world a co-op server keeps: what everyone who played on it has reached, so that a player who joins later gets it, also
// with nobody else on and after a restart. It knows nothing of connections: coop_relay.c feeds it the players' lines and passes
// on what it answers. One thread uses it. The line types it keeps are listed in docs/online-protocol.md.
#pragma once
#include "coop_text.h"
#include <stdint.h>

typedef struct CoopWorld CoopWorld;
typedef struct {
    void (*log)(const char *fmt, ...) __attribute__((format(printf, 1, 2)));    // the log only
    void (*news)(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   // also shown in the server's window
} CoopWorldSay;

// The world kept in folder dir (catchup.txt, beaten.txt, backups/); NULL: only in memory. NULL when there is no memory for it.
CoopWorld *world_open(const char *dir, CoopWorldSay say);
uint32_t world_id(const CoopWorld *w);   // changes when the world is reset
int world_whole(const CoopWorld *w);     // it holds a player's whole progress, so nobody has to send theirs to start it
void world_set_whole(CoopWorld *w);
void world_counts(const CoopWorld *w, int *flags, int *beaten);

// A player's line. WORLD_NOT_MINE: not of a kind it keeps; WORLD_KEPT: for everyone who has caught up; WORLD_QUIET: for nobody
// (known already, or held back). The rewards that this line sets free are added to freed, whole lines, for everyone caught up.
enum { WORLD_NOT_MINE, WORLD_KEPT, WORLD_QUIET };
int world_take(CoopWorld *w, const char *line, CoopText *freed);
int world_never_beaten(uint64_t enemy);             // it stands in a shrine: beaten for each player alone
void world_blood_moon(CoopWorld *w, int count);   // what the game brings back is forgotten

void world_beaten(const CoopWorld *w, CoopText *out);     // the beaten enemies' lines
void world_catch_up(const CoopWorld *w, CoopText *out);   // everything a player who joins needs

void world_save(CoopWorld *w, const char *why);     // when something changed
void world_backup(CoopWorld *w, const char *why);   // a copy of the world as it is now, unless the last one is the same
void world_backup_list(const CoopWorld *w, CoopText *out);
int world_has_backup(const CoopWorld *w, const char *name);
void world_restore(CoopWorld *w, const char *name, CoopText *reply);   // name NULL: an empty world
