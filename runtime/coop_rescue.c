// Helping each other up. Everybody's pose line says whether they are down and with which fall; the hosting game alone decides who
// has been helped (rescue_look), and says so by that fall's number. It is offered only while everybody in the session is here
// and has it turned on: otherwise a fall is a death at once.
#include "coop_rescue.h"

#include "cfg.h"
#include "coop_actors.h"
#include "coop_death.h"
#include "coop_game.h"
#include "coop_player.h"
#include "host.h"
#include "ragdoll.h"

enum { TROUBLE_MS = 5000 };
static unsigned down, offered, helped[COOP_PLAYERS];
static uint64_t down_ms;

unsigned coop_down_token(void) { return __atomic_load_n(&down, __ATOMIC_ACQUIRE); }
unsigned coop_rescue_approval(int id) { return __atomic_load_n(&helped[id], __ATOMIC_ACQUIRE); }
int coop_rescue_seconds(void) {
    if (!coop_down_token()) return 0;
    uint64_t ms = plat_now_ms() - __atomic_load_n(&down_ms, __ATOMIC_ACQUIRE);
    return ms >= RESCUE_WINDOW_MS ? 0 : (int)((RESCUE_WINDOW_MS - ms + 999) / 1000);
}
int coop_rescue_fall(void) {
    if (!__atomic_load_n(&offered, __ATOMIC_ACQUIRE)) return 0;
    if (!coop_down_token()) {
        uint64_t now = plat_now_ms();
        __atomic_store_n(&down_ms, now, __ATOMIC_RELEASE);
        __atomic_store_n(&down, (unsigned)now | 1u, __ATOMIC_RELEASE);
        rt_log("rescue: Link is down");
    }
    return 1;
}
static void over(void) { __atomic_store_n(&offered, 0, __ATOMIC_RELEASE), __atomic_store_n(&down, 0, __ATOMIC_RELEASE); }

static void look_at_all(const CoopTag *who, int can) {   // the hosting game; who: by player number
    static Rescue falls[COOP_PLAYERS];
    for (int i = 0; i < COOP_PLAYERS; i++) {
        int by = -1;
        for (int k = 0; can && who[i].down && k < COOP_PLAYERS; k++) {
            if (k == i || who[k].down || who[k].dying || who[k].life <= 0 || !coop_place_same(who[i].place, who[k].place)) continue;
            if (rescue_apart2(who[i].feet, who[k].feet) > RESCUE_NEAR_M * RESCUE_NEAR_M) continue;
            if (by < 0 || falls[i].helper == k) by = k;   // the one already at it goes on
        }
        int up = rescue_look(&falls[i], plat_now_ms(), can ? who[i].down : 0, by, who[i].feet, who[by < 0 ? i : by].feet);
        __atomic_store_n(&helped[i], up ? who[i].down : 0, __ATOMIC_RELEASE);
    }
}

void coop_rescue_tick(int in_world) {
    ragdoll_hold(in_world && coop_down_token() != 0);
    if (!in_world) { over(); return; }
    unsigned token = coop_down_token();
    int wanted = cfg_bool("TOTK_COOP_RESCUE"), me = coop_self(), players = 0;
    if (!token && !wanted) { __atomic_store_n(&offered, 0, __ATOMIC_RELEASE); return; }
    CoopTag tags[COOP_PLAYERS], who[COOP_PLAYERS] = {0};
    int n = coop_player_tags(tags, COOP_PLAYERS), most = 0, host = me == 0;
    int can = wanted && me >= 0 && coop_net_state(&players) == COOP_NET_ONLINE && players >= 2 && n + 1 == players;
    for (int i = 0; i < n; i++) {
        const CoopTag *p = &tags[i];
        who[p->id] = *p, host |= !p->id;
        if (p->id == me || p->stale || !p->rescue || p->mod_diff) can = 0;
    }
    if (me >= 0) {
        int read = token ? game_player_life_loose(&who[me].life) : game_player_life(&who[me].life, &most);   // just after the blow the data and he disagree
        can = can && host && read && game_player_pos(who[me].feet);
    }
    if (me >= 0) who[me].down = token, who[me].place = coop_place(me);
    __atomic_store_n(&offered, can || token, __ATOMIC_RELEASE);
    if (me == 0) look_at_all(who, can);
    static uint64_t fine;   // somebody's stutter or a lost second must not cost him his life
    if (can || !token) fine = plat_now_ms();
    if (!token) return;
    if (coop_rescue_seconds() && plat_now_ms() - fine < TROUBLE_MS) {
        if (!can || (me ? who[0].approval : coop_rescue_approval(0)) != token) return;
        int32_t all = 0;
        game_int_get(game_flag_hash("PlayerStatus.MaxLife"), &all);
        if (!game_player_life_set(all > 0 && all < RESCUE_LIFE ? all : RESCUE_LIFE)) return;
        rt_log("rescue: a friend helped Link up"), over();
    } else {
        rt_log("rescue: nobody helped Link up%s", !coop_rescue_seconds() ? "" : " (somebody left, or turned it off)");
        over(), coop_die();
    }
}
