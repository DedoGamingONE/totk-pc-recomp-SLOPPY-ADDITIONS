// Which place each player's Link is in, where the map shows this game's own, and what moves him from outside the game: a visit
// to a friend, and the friends' bodies that he cannot walk through.
//
// He is moved by the engine's own step for an actor with bodies (coop_thing_put): it puts all of them there, and what follows
// from them. Writing the bodies or his place directly is undone by the next frame more often than not.
#include "coop_places.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "coop_actors.h"
#include "coop_body.h"
#include "coop_chat.h"
#include "coop_death.h"
#include "coop_game.h"
#include "coop_ground.h"
#include "coop_math.h"
#include "coop_player.h"
#include "coop_rescue.h"
#include "host.h"

#define LOOK_S 0.25
#define BODY_M 0.68f        // two Links this near push each other apart
#define STEP_M 0.1f         // at most so far in a frame
#define TALL_M 1.6f
#define CHARGE_S 0.7        // the beam before a jump
enum { BEAM_MS = 2200, SAY_MS = 1000 };

// ---- the places

typedef struct { int known; float at[3]; } Spot;
static PlatMutex lock = PLAT_MUTEX_INIT;   // the three below
static Spot outside, entrance[COOP_PLAYERS];   // where he was last in the overworld; where another player went in
static struct { int ground; char map[64]; } mine = {.ground = COOP_GROUND_UNKNOWN};   // as look() found it, for the others
static int places[COOP_PLAYERS], own;

int coop_place(int id) {
    if (id < 0 || id >= COOP_PLAYERS) return COOP_PLACE_UNKNOWN;
    return __atomic_load_n(id == coop_self() ? &own : &places[id], __ATOMIC_RELAXED);
}
int coop_same_place(int id) { return coop_place_same(__atomic_load_n(&own, __ATOMIC_RELAXED), coop_place(id)); }
void coop_places_left(int id) {
    if (id < 0 || id >= COOP_PLAYERS) return;
    __atomic_store_n(&places[id], COOP_PLACE_UNKNOWN, __ATOMIC_RELAXED);
    plat_mutex_lock(&lock);
    entrance[id].known = 0;
    plat_mutex_unlock(&lock);
}
int coop_place_entrance(int id, float p[3]) {
    if (id < 0 || id >= COOP_PLAYERS) return 0;
    plat_mutex_lock_shared(&lock);
    int known = entrance[id].known;
    if (known) memcpy(p, entrance[id].at, sizeof entrance[id].at);
    plat_mutex_unlock_shared(&lock);
    return known;
}
size_t coop_places_say(char *out, size_t cap, int id) {   // once a second, and at once when it changes
    static uint64_t next;
    static int said = -1;
    uint64_t now = plat_now_ms();
    int place = __atomic_load_n(&own, __ATOMIC_RELAXED), n;
    if (now < next && place == said) return 0;
    plat_mutex_lock_shared(&lock);
    if (mine.ground < 0) n = 0;   // no world yet
    else if (mine.ground || !*mine.map) n = snprintf(out, cap, "f %d %d\n", id, mine.ground);
    else if (!outside.known) n = snprintf(out, cap, "f %d 0 %s\n", id, mine.map);
    else n = snprintf(out, cap, "f %d 0 %s %.1f %.1f %.1f\n", id, mine.map, outside.at[0], outside.at[1], outside.at[2]);
    plat_mutex_unlock_shared(&lock);
    if (n <= 0 || (size_t)n >= cap) return 0;
    next = now + SAY_MS, said = place;
    return (size_t)n;
}
void coop_places_line(const char *line) {
    static const char *const grounds[] = {"another map", "the surface", "the Depths"};
    int id, ground;
    char map[64] = "";
    Spot in = {0};
    int got = sscanf(line, "f %d %d %63s %f %f %f", &id, &ground, map, &in.at[0], &in.at[1], &in.at[2]);
    if (got < 2 || id < 0 || id >= COOP_PLAYERS || ground < 0 || ground > 2) return;
    if (coop_ground_heard(id, ground)) rt_log("places: player %d is on %s", id, grounds[ground]);
    in.known = !ground && got == 6 && fabsf(in.at[0]) < 6000 && fabsf(in.at[1]) < 5000 && fabsf(in.at[2]) < 5000;
    plat_mutex_lock(&lock);
    entrance[id] = in;
    plat_mutex_unlock(&lock);
    int place = coop_place_of(ground, map);
    if (__atomic_exchange_n(&places[id], place, __ATOMIC_RELAXED) != place && coop_place_text(place)[0])
        rt_log("places: player %d is %s (%s)", id, coop_place_text(place), map);
}
int coop_own_map_pos(float p[3]) {
    int place = __atomic_load_n(&own, __ATOMIC_RELAXED);
    if (!place || coop_place_overworld(place)) return game_player_pos(p);
    plat_mutex_lock_shared(&lock);
    int known = outside.known;
    memcpy(p, outside.at, sizeof outside.at);
    plat_mutex_unlock_shared(&lock);
    return known;
}
static void look(void) {
    char map[64] = "";
    int ground = coop_ground_own();
    if (!ground) game_str64_get(game_flag_hash("Sequence_CurrentBanc"), map);   // with a ground its name says nothing more
    if (strpbrk(map, " \t\r\n")) map[0] = 0;
    int place = coop_place_of(ground, map);
    float p[3];
    int open = coop_place_overworld(place) && game_player_pos(p);
    plat_mutex_lock(&lock);
    if (open) memcpy(outside.at, p, sizeof p), outside.known = 1;
    mine.ground = ground;
    memcpy(mine.map, map, sizeof map);
    plat_mutex_unlock(&lock);
    if (__atomic_exchange_n(&own, place, __ATOMIC_RELAXED) != place && coop_place_text(place)[0]) rt_log("places: Link is %s (%s)", coop_place_text(place), map);
}

// ---- moving him

static int put(Cpu *c, uint64_t link, const float to[3]) {   // his turn stays
    float turn[9];
    CoopSpot s = {{to[0], to[1], to[2]}, {0, 0, 0, 1}};
    return coop_actor_turn(link, turn) && quat_from_matrix(turn, s.q) && coop_thing_put(c, link, &s);
}

static struct { float to[3]; double at, hold; int on, moved; } jump;
static uint64_t beam_from;   // the beam at the old place, then at the new one; the pose line tells the others
static uint64_t beam(void) {   // 1 + how long it has been on, 0 not
    uint64_t from = __atomic_load_n(&beam_from, __ATOMIC_ACQUIRE), now = plat_now_ms();
    return from && now >= from && now - from < BEAM_MS ? 1 + now - from : 0;
}
int coop_teleport_flag(void) { return beam() != 0; }
int coop_teleport_fx(float feet[3], float *age) {
    uint64_t on = beam();
    if (!on || !game_player_pos(feet)) return 0;
    *age = (on - 1) / 1000.0f;
    return 1;
}
void coop_teleport_to(const float pos[3], double hold_s) {
    memcpy(jump.to, pos, sizeof jump.to);
    jump.at = coop_now(), jump.hold = hold_s > 0 ? hold_s : 1, jump.on = 1, jump.moved = 0;
}
static void visit(double t) {   // a friend said yes to a visit
    int id = coop_destination(), n;
    CoopTag tags[COOP_PLAYERS];
    if (id < 0 || jump.on) return;
    n = coop_player_tags(tags, COOP_PLAYERS);
    for (int i = 0; i < n; i++) {
        const CoopTag *p = &tags[i];
        if (p->id != id) continue;
        if (p->stale || !p->same_map || !(fabsf(p->feet[0]) < 6000 && fabsf(p->feet[2]) < 5000 && fabsf(p->feet[1]) < 5000)) break;
        coop_teleport_to((float[3]){p->feet[0], p->feet[1] + 0.6f, p->feet[2]}, 1);
        jump.at = t + CHARGE_S;
        __atomic_store_n(&beam_from, plat_now_ms(), __ATOMIC_RELEASE);
        rt_log("places: visiting player %d at %.1f %.1f %.1f", id, p->feet[0], p->feet[1], p->feet[2]);
        return;
    }
    coop_message("Travel", "They are somewhere you cannot jump to right now.");
}
static void jump_on(Cpu *c, uint64_t link, double t) {
    if (!jump.on || t < jump.at) return;
    if (put(c, link, jump.to)) jump.moved++;
    if (t < jump.at + jump.hold) return;   // meanwhile the ground there loads
    jump.on = 0;
    rt_log("places: Link was put at %.1f %.1f %.1f in %d frames", jump.to[0], jump.to[1], jump.to[2], jump.moved);
}

// Every game moves its own Link out of the others, so two who both do share the way.
static void push(Cpu *c, uint64_t link) {
    float me[3], x = 0, z = 0, yaw;
    if (!cfg_bool("TOTK_COOP_BUMP") || jump.on || coop_teleport_flag() || coop_death_active() || coop_down_token()) return;
    CoopTag tags[COOP_PLAYERS];
    int n = coop_player_tags(tags, COOP_PLAYERS);
    if (!n || !coop_actor_place(link, me)) return;
    for (int i = 0; i < n; i++) {
        const CoopTag *p = &tags[i];
        float dx = me[0] - p->feet[0], dz = me[2] - p->feet[2], far = hypotf(dx, dz);
        if (!(far < BODY_M) || fabsf(me[1] - p->feet[1]) > TALL_M || !p->same_map || p->stale || p->down || p->dying || p->teleport) continue;
        if (far < 1e-3f) {   // right in each other: back from where he looks
            if (!game_player_pose((float[3]){0}, &yaw) || !isfinite(yaw)) yaw = 0;
            dx = -sinf(yaw), dz = -cosf(yaw);
        } else dx /= far, dz /= far;
        x += dx * (BODY_M - far) / 2, z += dz * (BODY_M - far) / 2;
    }
    float way = hypotf(x, z);
    if (!(way > 1e-4f)) return;
    float k = way > STEP_M ? STEP_M / way : 1;
    put(c, link, (float[3]){me[0] + x * k, me[1], me[2] + z * k});
}

static void room_news(const char *name, const char *what) {
    char text[COOP_NAME + 32];
    snprintf(text, sizeof text, "%s %s the room", name, what);
    coop_message("", text);
}
// Tells who came and who left. A loading screen is silent too, so somebody has only left once the room counts fewer players.
static void comings(uint64_t now) {
    enum { LOOK_MS = 500, SETTLE_MS = 5000 };
    static char here[COOP_PLAYERS][COOP_NAME];
    static uint64_t next, since;
    int players, others = 0;
    if (now < next) return;
    next = now + LOOK_MS;
    if (coop_net_state(&players) != COOP_NET_ONLINE) { memset(here, 0, sizeof here), since = 0; return; }
    if (!since) since = now;
    for (int id = 0; id < COOP_PLAYERS; id++) {
        char name[COOP_NAME];
        CoopNet net;
        if (coop_player_net(id, name, &net) && *name) {
            if (!here[id][0]) room_news(name, now - since < SETTLE_MS ? "is in" : "joined");
            snprintf(here[id], sizeof here[id], "%s", name);   // they may take another one
        }
        others += here[id][0] != 0;
    }
    for (int id = 0; id < COOP_PLAYERS && others > players - 1; id++)
        if (here[id][0] && !coop_player_seen(id)) room_news(here[id], "left"), here[id][0] = 0, others--;
}

void coop_places_tick(Cpu *c, double t) {
    static double next;
    uint64_t link = game_player_actor();
    if (t >= next || next - t > 5) next = t + LOOK_S, look();
    comings(plat_now_ms());
    visit(t);
    if (!link) return;
    jump_on(c, link, t);
    push(c, link);
}
