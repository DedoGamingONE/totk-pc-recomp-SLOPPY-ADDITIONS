// What one player earns and every player gets: quest rewards (coop_rewards.c), prizes that exist once and mined ores
// (coop_prizes.c). A quest or flag is named by the hash of its name (game_flag_hash).
#pragma once
#include <stddef.h>
#include <stdint.h>
struct Cpu;

// ---- quest rewards
void coop_rewards_start(int on);                  // reads this profile's ledger
void coop_rewards_connected(void);                // a session was joined: what is known here goes to the others
void coop_rewards_world(uint32_t id);             // that session is on a server, whose world has this number
uint32_t coop_rewards_world_id(void);             // the world the ledger belongs to, 0 a player's own
int coop_rewards_wants_all(void);                 // the next lines need the list of finished quests
// Lines to send, whole ones. ready: this game follows the session's progress; done: the quests that are finished in this world.
size_t coop_rewards_lines(char *out, size_t cap, int ready, const uint32_t *done, int ndone);
void coop_rewards_line(const char *line);         // a "q" line of another player
void coop_rewards_other(uint32_t quest);          // another player's progress finished this quest here
void coop_rewards_tick(struct Cpu *c, int ready); // every frame, the game's thread: pays
int coop_rewards_event_running(void);             // the game plays an event now
// The game's own steps, from coop_hooks.c: an event gave an item (category 4: armour; own_only: from a chest, or a trade, which
// every player has for themselves) or rupees; a quest got a step, by an event or not (took 0: refused, it is finished);
// an event found the quest finished already.
void coop_rewards_pouch_add(const char *item, int n, int category, int own_only);
void coop_rewards_rupee_add(int n);
void coop_rewards_step(uint32_t quest, uint32_t step, int in_event, int took);
void coop_rewards_attempt(uint32_t quest);

// ---- prizes and ores
int coop_prizes_tick(struct Cpu *c);              // 1: something was given
void coop_rewards_minigame_won(uint32_t flag);    // another player's win came in, and this game had not won yet
void coop_rewards_ore(const char *item, int n, unsigned long long from);

// ---- shared: the pouch
int coop_rewards_pouch_room(struct Cpu *c, const char *item, int n);   // the game's own check
int coop_rewards_had(const char *item);           // this player has or had it: 1, 0, -1 not readable now
void coop_rewards_mark_had(const char *item);
void coop_rewards_rupees(struct Cpu *c, int n);
