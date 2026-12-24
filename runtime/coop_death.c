// Dying in a session. The Game Over is the game's own, down to its screen; only what "Continue" does is another. The game would
// load the save, and all that was found since would be gone. Here he comes back at the last save's place with that save's
// hearts and gloom, and the world, the pouch and what he holds stay as they are. "Return to Title" is the game's own.
//
// How: when the event's flow writes "Retry" as its result it gets "" instead, and a change of map to the save's place stands
// reserved. The game's Sequence then does what it does after any event that ended with one: it closes the screen, puts up the
// loading picture and changes the map with the game's data as they are. On that way it asks for the Game Over's pause, which
// the flow holds already, and would give it back only once: that second request is dropped.
//
// TOTK_COOP_GAME_OVER=1 leaves all of it to the game. TOTK_LIFE_SET=<quarters>, a test: the loaded save had that life.
#include "coop_death.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_actors.h"
#include "coop_game.h"
#include "coop_player.h"
#include "coop_rescue.h"
#include "coop_session.h"
#include "coop_strike.h"
#include "host.h"

#define MAIN 0x7000000000ull
#define PAUSE_MANAGER (MAIN + 0x3add388)
#define GAME_OVER_PAUSE 0xb5b0a658u   // the game's hash of the pause's name
#define DEATH_REASONS (MAIN + 0x3a82e70)
enum { LEAST_LIFE = 12, TOO_LONG_MS = 25000, ASKED_MS = 6000 };   // the game's own way back never gives fewer than 3 hearts

// ---- the last save: his place in the data follows him, so it is the save's only at the moment of saving or loading

static struct { int known, life, gloom; float at[3]; char map[64]; } save;
static volatile int32_t state;
enum { ALIVE, DYING, CHOSEN, COMING };   // the Game Over; "Continue" was pressed; the map changes
static uint64_t state_ms, asked_ms;      // asked_ms: his life was taken by coop_die
static int leave_it;                     // a way back failed: the next one is the game's own
static volatile uint32_t deaths;
static volatile int32_t screen;          // from the Game Over on, whoever leads him back

static int is(void) { return __atomic_load_n(&state, __ATOMIC_ACQUIRE); }
int coop_death_active(void) { return is() != ALIVE; }
unsigned coop_deaths(void) { return __atomic_load_n(&deaths, __ATOMIC_ACQUIRE); }
int coop_death_screen(void) { return __atomic_load_n(&screen, __ATOMIC_ACQUIRE); }
int coop_save_known(void) { return save.known; }
static void go(int to, const char *why) {
    static const char *const names[] = {"alive", "dying", "coming back", "the map changes"};
    uint64_t now = plat_now_ms();
    int was = __atomic_exchange_n(&state, to, __ATOMIC_ACQ_REL);
    if (was != to) rt_log("death: %s, was %s for %.1f s (%s)", names[to], names[was], state_ms ? (now - state_ms) / 1000.0 : 0, why);
    state_ms = now;
}
static int32_t number(const char *name) {
    int32_t v = 0;
    return game_int_get(game_flag_hash(name), &v) ? v : 0;
}
static int on(void) {
    static int is_on = -1;
    if (is_on < 0) {
        const char *k = cfg_get("TOTK_COOP_GAME_OVER");
        is_on = !(k && *k == '1');
    }
    return is_on;
}

static void look_at_save(void) {
    static uint32_t seen = UINT32_MAX;
    uint32_t saves = fs_save_commit_count();
    if (saves == seen) return;
    const char *set = seen == UINT32_MAX ? cfg_get("TOTK_LIFE_SET") : NULL;
    if (set && atoi(set) > 0) game_player_life_set(atoi(set));
    float p[3];
    int life = 0;
    if (!game_vec3_get(game_flag_hash("PlayerStatus.SavePos"), p) || !(fabsf(p[0]) <= 10000 && fabsf(p[1]) <= 5000 && fabsf(p[2]) <= 10000) ||
        (!p[0] && !p[2]) || !game_player_life(&life, NULL) || life <= 0)
        return;   // no world yet
    char map[64] = "";
    game_str64_get(game_flag_hash("Sequence_CurrentBanc"), map);
    memcpy(save.at, p, sizeof p), save.known = 1, save.life = life, save.gloom = number("PlayerStatus.BreakLife");
    if (save.gloom < 0) save.gloom = 0;
    if (map[0]) memcpy(save.map, map, sizeof map);
    rt_log("death: the save's place is %.1f %.1f %.1f in '%s', life %d, gloom %d", p[0], p[1], p[2], save.map, life, save.gloom);
    seen = saves, leave_it = 0;
    if (is() == DYING) go(ALIVE, "a save was loaded");
}

// The save's hearts and gloom, in the data that a new Link is made from and in the life of the one there is.
static void give_life(int say) {
    int most = number("PlayerStatus.MaxLife"), gloom = save.known ? save.gloom : 0, now = -1;
    if (most > 0 && gloom >= most) gloom = 0;   // gloom on every heart would be another death
    int usable = most - gloom, life = save.known ? save.life : usable;
    if (life < LEAST_LIFE) life = LEAST_LIFE;
    if (most > 0 && life > usable) life = usable;
    if (number("PlayerStatus.BreakLife") != gloom) game_int_set(game_flag_hash("PlayerStatus.BreakLife"), gloom);
    if (number("PlayerStatus.Life") != life) game_int_set(game_flag_hash("PlayerStatus.Life"), life);
    game_player_life_loose(&now);
    if (now != life) game_player_life_force(life);
    if (say) rt_log("death: life %d, gloom %d", life, gloom);
}

// ---- the game's steps

// His life must never reach 0 while others could help him up: that moment decides his death.
int32_t coop_life_step(uint64_t word, int32_t old, int32_t damage) {
    int ours = word == game_player_life_addr();
    if (ours && damage > 0) damage = coop_strike_damage(damage);
    int32_t life = old - damage;
    if (ours && life <= 0 && old > 0 && coop_strike_spares()) return 1;
    if (life > 0 || old <= 0 || !ours || !on() || asked_ms || !coop_rescue_fall()) return life;
    return 1;
}
void coop_game_over(uint64_t player) {
    (void)player;
    if (is() != ALIVE) return;   // it asks until it gets one
    __atomic_add_fetch(&deaths, 1, __ATOMIC_ACQ_REL);
    __atomic_store_n(&screen, 1, __ATOMIC_RELEASE);
    if (!coop_role() || !on()) return;
    uint64_t reasons = coop_get64(DEATH_REASONS);
    char why[32];
    snprintf(why, sizeof why, "reason %d", reasons ? (int)coop_get32(reasons + 0x764) : -1);
    go(DYING, why);
}
int coop_death_keeps_gear(int slot) {
    (void)slot;
    return is() == DYING;   // the game drops it, since its own way back loads the save
}
int coop_retry(const char *result) {
    if (is() != DYING) return 0;
    if (strcmp(result, "Retry")) {
        if (!strcmp(result, "Title")) go(ALIVE, "back to the title");
        return 0;
    }
    char map[64] = "";
    if (save.map[0]) memcpy(map, save.map, sizeof map);
    else game_str64_get(game_flag_hash("Sequence_CurrentBanc"), map);
    if (leave_it || !save.known || !map[0] || !game_str64_set(game_flag_hash("Sequence_ReservedNextBanc"), map) ||
        !game_vec3_set(game_flag_hash("Sequence_ReservedNextPosition"), save.at)) {
        go(ALIVE, leave_it ? "the last way back failed: the game loads the save" : "no place to go to: the game loads the save");
        return 0;
    }
    game_enum_set(game_flag_hash("Sequence_BancChangeFadePattern"), game_flag_hash("LoadingFade"));
    game_enum_set(game_flag_hash("Sequence_LatestRetryType"), game_flag_hash("Normal"));
    go(CHOSEN, "Continue");
    return 1;
}
int coop_retry_pause(void) {
    if (is() != CHOSEN) return 0;
    give_life(1);   // the screen is closed and the loading picture up: nobody sees the hearts jump
    go(COMING, "the screen is closed");
    return 1;
}

// How often the Game Over's pause is asked for now; -1 not known. The manager: how many kinds, and where; 0x20 bytes each.
static int pauses(void) {
    uint64_t manager = coop_get64(PAUSE_MANAGER), kinds = manager ? coop_get64(manager + 8) : 0;
    uint32_t n = manager ? coop_get32(manager) : 0;
    for (uint32_t i = 0; kinds && i < n && i < 512; i++)
        if (coop_get32(kinds + 0x20ull * i + 8) == GAME_OVER_PAUSE) return (int)coop_get32(kinds + 0x20ull * i + 0x1c);
    return -1;
}

void coop_die(void) {
    asked_ms = plat_now_ms();
    game_player_life_force(0);   // his update asks for the Game Over as after any last blow
}
void coop_death_tick(void) {
    look_at_save();
    int now = is(), life = 0, there = game_player_life_loose(&life);
    if (now == ALIVE && there && life > 0) __atomic_store_n(&screen, 0, __ATOMIC_RELEASE);
    if (asked_ms) {
        uint64_t ms = plat_now_ms() - asked_ms;
        if (now != ALIVE || (there && life > 0 && ms > 500)) asked_ms = 0;   // dying; or something of his own saved him
        else if (ms > ASKED_MS) asked_ms = 0, rt_log("death: the game made no Game Over"), give_life(1);
    }
    if (now != CHOSEN && now != COMING) return;
    char map[64] = "?";
    int taken = game_str64_get(game_flag_hash("Sequence_ReservedNextBanc"), map) && !map[0];
    if (now == COMING && taken && there && life > 0 && pauses() <= 0) go(ALIVE, "back at the save's place");
    else if (plat_now_ms() - state_ms > TOO_LONG_MS) {
        rt_log("death: no way back in %d s (life %d, map '%s', pauses %d); next time the game loads the save", TOO_LONG_MS / 1000, life, map, pauses());
        leave_it = 1, go(ALIVE, "gave up");
    } else if (now == COMING) give_life(0);   // the old Link still writes his 0 into the data
}
