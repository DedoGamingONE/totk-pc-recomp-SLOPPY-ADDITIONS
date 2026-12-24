// Shared progress: abilities, story items, the Master Sword and Sage's Wills. Every player keeps their own pouch, but the story needs
// these from whoever plays on. "A <item>": this player has it. Whoever does not have it, and never had it, is given one.
// Which items: every ability, the key items the game does not count, and those it never shows in the pouch.
//
// "S Obj_SageWill 1 <chest>": the chest with that Will was opened. The others get theirs, and the chest is opened for them too:
// its own mark in the save says who has been paid, so loading an older save makes it due again together with the Will.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_actors.h"
#include "coop_body.h"
#include "coop_game.h"
#include "coop_known.h"
#include "coop_progress.h"
#include "coop_rewards.h"
#include "coop_share.h"
#include "cpu.h"

#define GET_MARK 0x7002ab6c98ull    // (game data, out: a byte, key) & 1: there is such a mark
#define SET_MARK 0x7002ab6dccull    // (game data, 1, key), seen a frame or so later
#define GAME_DATA 0x700395dff0ull
#define ABILITIES 0x12560253u       // Pouch.SpecialPower.Content.Name
#define KEY_ITEMS 0x22c6530au       // Pouch.KeyItem.Content.Name
#define KEY_COUNTS 0x60fac288u      // Pouch.KeyItem.Content.StockNum, -1: it is not counted
#define SWORD "Weapon_Sword_070"
#define WILL "Obj_SageWill"
enum { ITEMS = 256, SLOTS = 64, GIVE_MS = 1500, AGAIN_MS = 10000, TRIES = 5, WILLS = COOP_COUNT(kWillChests) };

typedef struct { char name[64]; uint8_t here, owed, tries, seen; uint64_t next; } Item;
static Item item[ITEMS];
static int items;
static uint32_t will_known, will_open, will_paid;   // a bit for each chest: opened by somebody, opened here, paid since the last load
static int will_read, sword_due;
static uint64_t next_give;

static Item *entry(const char *name) {
    for (int i = 0; i < items; i++) if (!strcmp(item[i].name, name)) return &item[i];
    if (items == ITEMS || !*name || strlen(name) >= sizeof item->name) return NULL;
    snprintf(item[items].name, sizeof item->name, "%s", name);
    return &item[items++];
}

// Calls fn for each one in the pouch; 0: not readable now.
static int each_owned(void (*fn)(const char *name, void *ctx), void *ctx) {
    char name[64], flag[96];
    int read[2] = {0, 0}, set[COOP_COUNT(kUnseenItems)];
    for (int i = 0; i < COOP_COUNT(kUnseenItems); i++) {
        snprintf(flag, sizeof flag, "IsGet.%s", kUnseenItems[i]);
        if ((set[i] = game_flag_get(game_flag_hash(flag))) < 0) return 0;
    }
    if (!game_str_array_get(ABILITIES, 0, name) || !game_str_array_get(KEY_ITEMS, 0, name)) return 0;
    for (int list = 0; list < 2; list++)
        for (int i = 0; i < SLOTS && game_str_array_get(list ? KEY_ITEMS : ABILITIES, i, name); i++) {
            int32_t n = 0;
            read[list] = 1;
            if (*name && (!list || (game_int_array_get(KEY_COUNTS, i, &n) && n < 0))) fn(name, ctx);
        }
    for (int i = 0; i < COOP_COUNT(kUnseenItems); i++) if (set[i]) fn(kUnseenItems[i], ctx);
    return read[0] && read[1];
}
typedef struct { const char *name; int found; } Wanted;
static void is_it(const char *name, void *ctx) {
    Wanted *w = ctx;
    w->found |= !strcmp(name, w->name);
}
int coop_progress_has_item(const char *name) {
    Wanted w = {name, 0};
    return each_owned(is_it, &w) ? w.found : -1;
}

static void tell(const char *name) {
    char line[80];
    snprintf(line, sizeof line, "A %s\n", name);
    coop_say(line);
}
static void tell_will(int chest) {
    char line[64];
    snprintf(line, sizeof line, "S " WILL " 1 %llx\n", (unsigned long long)kWillChests[chest]);
    coop_say(line);
}
static void owned(const char *name, void *ctx) {
    (void)ctx;
    Item *it = entry(name);
    if (!it) return;
    it->seen = 1;
    if (it->here) return;
    if (!it->owed && share_synced()) tell(name), rt_log("coop: progress: %s is new here", name);
    it->here = 1, it->owed = it->tries = 0;
}

static int opened(Cpu *c, uint64_t chest) {
    static uint8_t v;
    uint64_t data = coop_get64(coop_get64(GAME_DATA));
    v = 0;
    return data && (rt_call(c, GET_MARK, 3, data, (uint64_t)(uintptr_t)&v, chest) & 1) && v;
}
static void look_at_wills(Cpu *c, int loaded) {
    uint32_t open = 0;
    if (loaded) will_paid = 0;
    for (int i = 0; i < WILLS; i++) if (opened(c, kWillChests[i])) open |= 1u << i;
    for (int i = 0; i < WILLS; i++)
        if ((open & ~will_known) >> i & 1 && share_synced()) tell_will(i), rt_log("coop: progress: a Sage's Will is found here");
    will_known |= open, will_open = open, will_read = 1;
}

void story_look(Cpu *c, int loaded) {
    look_at_wills(c, loaded);
    sword_due |= loaded;
    for (int i = 0; i < items; i++) item[i].seen = 0;
    if (!each_owned(owned, NULL)) return;
    for (Item *it = item; it < item + items; it++) {
        if (!it->here || it->seen) continue;
        it->here = 0;             // the story took it,
        if (loaded) it->owed = 1, it->tries = 0, it->next = 0;   // or this save is from before it
    }
}
void story_sword(void) { sword_due = 1; }
void story_tell_all(void) {
    for (int i = 0; i < items; i++) if (item[i].here) tell(item[i].name);
    for (int i = 0; i < WILLS; i++) if (will_known >> i & 1) tell_will(i);
}
void story_line(const char *line) {
    char name[64];
    unsigned long long chest;
    if (sscanf(line, "A %63s", name) == 1) {
        Item *it = entry(name);
        if (it && !it->here && !it->owed) it->owed = 1, it->tries = 0, it->next = 0;
    } else if (sscanf(line, "S " WILL " %*d %llx", &chest) == 1)
        for (int i = 0; i < WILLS; i++) if (kWillChests[i] == chest) will_known |= 1u << i;
}

static int mark_opened(Cpu *c, int chest) {
    uint64_t data = coop_get64(coop_get64(GAME_DATA));
    if (data) rt_call(c, SET_MARK, 3, data, (uint64_t)1, kWillChests[chest]);
    return data != 0;
}
void coop_progress_open_will(Cpu *c, int chest) { if (chest >= 0 && chest < WILLS) mark_opened(c, chest); }

static int give_will(Cpu *c) {
    uint32_t due = will_read ? will_known & ~will_open & ~will_paid : 0;
    if (!due) return 0;
    uint64_t box = coop_actor_near("TBox", 0, 40), at = box ? coop_placed(box) : 0;
    for (int i = 0; i < WILLS; i++) {
        if (!(due >> i & 1) || at == kWillChests[i] || !mark_opened(c, i)) continue;   // he stands before it, and may be opening it
        will_paid |= 1u << i;
        coop_progress_give(c, WILL, 1);
        return 1;
    }
    return 0;
}
// The pedestal is empty for everyone once somebody has pulled the sword. Not asked when this player pulls it: the game hands it
// over some events later.
static int give_sword(Cpu *c) {
    if (!sword_due) return 0;
    int pulled = game_flag_get(game_flag_hash("HaveMasterSword")), had = coop_rewards_had(SWORD);
    if (pulled < 0 || had < 0) return 0;
    sword_due = 0;
    if (!pulled || had) return 0;
    coop_progress_give(c, SWORD, 1);
    return 1;
}
void story_give(Cpu *c, uint64_t now) {
    if (now < next_give) return;
    if (give_will(c) || give_sword(c)) { next_give = now + GIVE_MS; return; }
    for (Item *it = item; it < item + items; it++) {
        if (!it->owed || now < it->next) continue;
        if (coop_rewards_had(it->name) == 1) { it->owed = 0; continue; }   // had it, and the story took it
        if (it->tries++ == TRIES) { it->owed = 0, rt_log("coop: progress: %s does not stay in the pouch", it->name); continue; }
        coop_progress_give(c, it->name, 1);
        it->next = now + AGAIN_MS, next_give = now + GIVE_MS;
        return;
    }
}
