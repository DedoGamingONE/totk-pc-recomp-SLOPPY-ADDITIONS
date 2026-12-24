// Shared progress: what comes into the pouch with something another player did, and the notice of it on the screen.
#include <stdio.h>
#include <string.h>

#include "coop_actors.h"
#include "coop_body.h"
#include "coop_game.h"
#include "coop_known.h"
#include "coop_progress.h"
#include "coop_share.h"
#include "cpu.h"

#define MAIN 0x7000000000ull
#define POUCH_KIND (MAIN + 0x2195a40)     // (out: the kind of item, name): which part of the pouch it goes to
#define POUCH_ADD (MAIN + 0x20986b0)      // (pouch, name, what it is made of, kind, how many, 1, 0, 0; on the stack 0, five times -1, 0, 0)
#define FIND_SCREEN (MAIN + 0x1bdabe0)    // (screens, hash of its name)
#define PICKED_UP (MAIN + 0x21681a4)      // (UIPickUpScreen, what was picked up): "you got .."
#define PICK_UP_SCREEN 0x3f4f927fu
#define GEM "CaveMasterMedal"
enum { NOTICES = 32, NOTICE_MS = 1500, DROPPED_MS = 15000, DROPPED_EVERY_MS = 500, HEARTS_MOST = 30 };

static const char *const kGift[GIFT_KINDS] = {[GIFT_LIGHT] = "Obj_DungeonClearSeal", [GIFT_SEED] = "Obj_KorokNuts", [GIFT_GEM] = GEM};
static char notice[NOTICES][64];   // the screen reads the name after the call too
static unsigned said, asked;
static uint64_t next_notice, dropped_until, dropped_at;

static int seen_in_pouch(const char *item) {
    for (int i = 0; i < COOP_COUNT(kUnseenItems); i++) if (!strcmp(kUnseenItems[i], item)) return 0;
    return 1;
}
void coop_progress_give(Cpu *c, const char *item, int n) {
    static char name[64];   // like all that is handed over here: where the game can read it
    static uint64_t text;
    static uint32_t kind;
    if (n < 1) n = 1;
    coop_unbundle(&item, &n);
    snprintf(name, sizeof name, "%s", item);
    text = (uint64_t)(uintptr_t)name, kind = 0;
    uint64_t pouch = coop_get64(coop_get64(MAIN + 0x39601e8)), at = (uint64_t)(uintptr_t)&text;
    if (!pouch) { rt_log("coop: progress: no pouch for %s", name); return; }
    rt_call(c, POUCH_KIND, 2, (uint64_t)(uintptr_t)&kind, at);
    const uint64_t more[8] = {0, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff, 0, 0};
    uint64_t sp = c->sp;
    c->sp -= sizeof more;
    for (int i = 0; i < 8; i++) ST64(c->sp + 8u * (unsigned)i, more[i]);
    rt_call(c, POUCH_ADD, 8, pouch, at, coop_get64(MAIN + 0x395db70), (uint64_t)kind, (uint64_t)n, (uint64_t)1, (uint64_t)0, (uint64_t)0);
    c->sp = sp;
    rt_log("coop: progress: %s x%d given", name, n);
    if (seen_in_pouch(name) && asked - said < NOTICES) snprintf(notice[asked++ % NOTICES], sizeof *notice, "%s", name);
}
static void show(Cpu *c, const char *item) {
    static uint64_t picked[0x230 / 8];   // the notice only looks at the name
    uint64_t screen = rt_call(c, FIND_SCREEN, 2, coop_get64(coop_get64(MAIN + 0x3960158)), (uint64_t)PICK_UP_SCREEN);
    memset(picked, 0, sizeof picked);
    picked[0x18 / 8] = (uint64_t)(uintptr_t)item;
    if (screen) rt_call(c, PICKED_UP, 2, screen, (uint64_t)(uintptr_t)picked);
}

void gifts_give(Cpu *c, const int n[GIFT_KINDS]) {
    for (int k = 0; k < GIFT_KINDS; k++) if (n[k]) coop_progress_give(c, kGift[k], n[k]);
    if (n[GIFT_GEM]) dropped_until = plat_now_ms() + DROPPED_MS;   // that player's Bubbulfrog drops one here too
}
// The most hearts are kept beside the life, and the flags follow. A container fills them, as the game's own does.
int gifts_heart(void) {
    uint64_t life = game_player_life_addr();
    uint32_t most_flag = game_flag_hash("PlayerStatus.MaxLife");
    int32_t most = 0, flag = 0;
    if (!life || !coop_get(life + 0x10, &most, 4) || !game_int_get(most_flag, &flag) || most != flag || most <= 0) return 0;
    if (most >= HEARTS_MOST * 4) return 1;
    most += 4;
    coop_put(life + 0x10, &most, 4);
    game_int_set(most_flag, most), game_int_set(game_flag_hash("PlayerStatus.Life"), most), game_player_life_set(most);
    rt_log("coop: progress: a heart container, %d hearts now", most / 4);
    return 1;
}
void gifts_tick(Cpu *c, uint64_t now) {
    if (said != asked && now >= next_notice && share_free()) show(c, notice[said++ % NOTICES]), next_notice = now + NOTICE_MS;
    if (now < dropped_until && now >= dropped_at) {
        uint64_t gem = coop_actor_near(GEM, 1, 120);
        dropped_at = now + DROPPED_EVERY_MS;
        if (gem && coop_thing_remove(c, gem)) dropped_until = 0;
    }
}
