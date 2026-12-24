// Places and things that every game of a session keeps to itself (coop_solo.c).
#pragma once
#include <stdint.h>
void coop_solo_line(const char *line);              // the network: an "a" line, the session's list of places
void coop_solo_tick(void);                          // the game thread, every frame, before anything is sent
int coop_solo_at(const float pos[3]);               // the active place this position (on this game's ground) belongs to, -1 none
const char *coop_solo_name(int place);
int coop_solo_thing(const char *actor_name);        // a Korok to carry, a shrine's crystal: never shared
int coop_solo_actor(uint64_t actor, const char *what);   // is this actor this game's own now? what: for the log
// Things found to be this game's own, by their key on the wire: lines about them are dropped as they come.
void coop_solo_keep(uint64_t key);                  // any thread
int coop_solo_kept(uint64_t key);                   // any thread; asking keeps it a little longer
