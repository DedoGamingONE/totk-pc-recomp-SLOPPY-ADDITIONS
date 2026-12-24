// A disguised Yiga gives himself away to everybody nearby. The talk with him runs in one game only, but it ends by raising a flag of
// the running game, and on that flag alone the map's logic takes the villager away and brings out the Yiga who lay in wait: so the
// others near there raise theirs. It stays up, so that nobody waits there in disguise again, until the player has gone away. The Yiga are the map's own and are shared as every enemy is (coop_foes.c).
//   "i y <player> <which flag> <place>"
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "coop_actors.h"
#include "coop_game.h"
#include "coop_items.h"
#include "coop_player.h"
#include "game_flags.h"
#include "host.h"

#define NEAR_M 150.0f    // whoever is farther off may stand before another of them
enum { KINDS = 2 };
static const char *const kFlag[KINDS] = {"AssassinTrap_EnemyTrigger", "AttackedDeadLeafAssassin"};   // a traveler or villager; a heap of leaves
static uint32_t flag[KINDS];
static int was[KINDS], heard[KINDS];   // heard: atomic
static float place[KINDS][3];
static int raised[KINDS];              // from here, for a trap at that place: the map takes down only what was raised inside its own area

static int near(const float at[3], const float me[3]) { return hypotf(at[0] - me[0], at[2] - me[2]) < NEAR_M && fabsf(at[1] - me[1]) < NEAR_M; }
void coop_ambush_line(int player, unsigned which, const char *rest) {
    float at[3], me[3];
    if (which >= KINDS || !coop_same_place(player) || sscanf(rest, "%f %f %f", &at[0], &at[1], &at[2]) != 3) return;
    if (!game_player_pos(me) || !near(at, me) || __atomic_load_n(&heard[which], __ATOMIC_ACQUIRE)) return;
    memcpy(place[which], at, sizeof at);
    __atomic_store_n(&heard[which], 1 + player, __ATOMIC_RELEASE);
}
void coop_ambush_tick(void) {
    for (int i = 0; i < KINDS; i++) {
        if (!flag[i]) flag[i] = game_flag_hash(kFlag[i]);
        int now = game_flag_get(flag[i]), from = __atomic_exchange_n(&heard[i], 0, __ATOMIC_ACQ_REL);
        float me[3];
        if (now < 0) { was[i] = 0, raised[i] = 0; continue; }
        int here = game_player_pos(me);
        if (raised[i] && !now) raised[i] = 0;
        if (raised[i] && here && !near(place[i], me)) game_flag_set(flag[i], 0), now = raised[i] = 0;
        else if (now && !was[i] && !raised[i] && coop_self() >= 0 && here) {
            coop_items_say("i y %d %x %.1f %.1f %.1f\n", coop_self(), i, me[0], me[1], me[2]);
            rt_log("ambush: the Yiga here show themselves (%d)", i);
        }
        if (from && !now && game_flag_set(flag[i], 1)) now = 1, raised[i] = 1, rt_log("ambush: the Yiga show themselves to player %d, and here (%d)", from - 1, i);
        was[i] = now;
    }
}
