// Shared progress (the setting coop_progress): what is done in the world is done for everyone in the session.
#pragma once
#include <stddef.h>
#include <stdint.h>
struct Cpu;

// The session, any thread.
void coop_progress_start(int hosting);
void coop_progress_connected(void);                 // hosting: somebody came; joining: the connection is new
void coop_progress_line(const char *line);          // a G, S, A, M, Q, N or q line
size_t coop_progress_lines(char *out, size_t cap);  // to send, whole ones
void coop_progress_tick(struct Cpu *c);             // the game thread, every frame

// For quest rewards, prizes and trades, on the game thread.
int coop_progress_has_item(const char *item);       // abilities and story items: 1 owned, 0 not (or not one), -1 not readable now
int coop_progress_quest_state(uint32_t quest);      // finished in this world: 1, 0; -1 not readable now, -2 it is not shared
int coop_progress_shared_flag(uint32_t flag);
void coop_progress_give(struct Cpu *c, const char *item, int n);   // into the pouch, with the game's notice (coop_gifts.c)
void coop_progress_finish(struct Cpu *c, uint32_t quest);                // tests: finishes it, and what it gives (coop_progress.c)
void coop_progress_open_will(struct Cpu *c, int chest);                // tests: marks the chest with that Will as opened (coop_story.c)
void coop_progress_copy_defeated(const char *enemy);   // a copy of another player's enemy fell: not this player's (coop_tallies.c)
