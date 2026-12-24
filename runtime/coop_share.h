// Between the parts of shared progress, all on the game thread. coop_progress.c follows the flags and calls the others:
//   coop_gifts.c     what comes with something another player did, and the pouch
//   coop_story.c     abilities, story items, the Master Sword, Sage's Wills
//   coop_marks.c     stamps and pins on the map
//   coop_tallies.c   how many of each enemy fell
// look: once a second while a world runs. loaded: a save was loaded since the last look, which put older values back.
#pragma once
#include <stdint.h>
struct Cpu;

int share_synced(void);                             // this game has caught up with the session
int share_free(void);                               // nothing else goes on: no event, no menu, no loading

// The kinds of gift; how many. The pouch gets them at once, their notices follow one another.
typedef enum { GIFT_NONE, GIFT_LIGHT, GIFT_SEED, GIFT_GEM, GIFT_KINDS, GIFT_HEART } Gift;
void gifts_give(struct Cpu *c, const int n[GIFT_KINDS]);
int gifts_heart(void);                              // a heart container: 1 done (or he has them all), 0 not possible now
void gifts_tick(struct Cpu *c, uint64_t now);

void story_look(struct Cpu *c, int loaded);
void story_give(struct Cpu *c, uint64_t now);       // the game is free: what this player is owed
void story_line(const char *line);                  // "A <item>", "S Obj_SageWill 1 <chest>"
void story_tell_all(void);
void story_sword(void);                             // somebody has pulled the Master Sword

void marks_look(int loaded);
void marks_line(const char *line);                  // "M ..", "Q .."
void marks_tell_all(void);

void tallies_look(int loaded);
void tallies_line(const char *line);                // "N <count> <more>"
