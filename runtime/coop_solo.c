// Places and things that every game keeps to itself, because two games would fight over them.
//
// Places: the session's host (or its server) reads solo-areas.txt and sends the list to every game, so all have the same one:
//   a [                                                        a new list begins
//   a c <surface|depths> <x> <z> <radius> <y from> <y to> <name>       a circle
//   a b <surface|depths> <x> <z> <x> <z> <y from> <y to> <name>        a box
//   a ]                                                        the list is complete
// A place is active while any player is in it. Everything physical in it is then each game's own: objects, glue, shared
// items, devices, enemies. Quests, chests, the players themselves and the chat stay shared.
//
// Things: a Korok to carry and a shrine's crystal, with all that is glued to them. Their own logic pulls at a copy, and a
// crystal on another game's pedestal would start the shrine's scene here.
//
// TOTK_COOP_SOLO=0 turns both off.
#include "coop_solo.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "coop_actors.h"
#include "coop_game.h"
#include "coop_ground.h"
#include "coop_player.h"
#include "host.h"

enum { PLACES = 64, BUILDS = 16, KEYS = 256, WALK_MS = 250, KEY_MS = 2000, POSE_MS = 10000, SAID = 64 };
#define EDGE 5.0f   // metres: things this near count as inside, and a player inside stays so until this far out

typedef struct { float low[3], high[3], radius; int ground; char name[40]; } Place;   // radius 0: a box; a circle: around the middle
static Place coming[PLACES], arrived[PLACES];
static int coming_n, arrived_n, is_new;
static PlatMutex lock = PLAT_MUTEX_INIT;   // the above

static Place place[PLACES];                // the game thread, all below
static uint8_t inside[PLACES];             // one bit for each player
static int place_n, any_active;
static uint64_t build[BUILDS];             // glued sets with such a thing in them
static int build_n;

static int enabled(void) {
    static int on = -1;
    if (on < 0) { const char *e = cfg_get("TOTK_COOP_SOLO"); on = !(e && *e == '0'); }
    return on;
}

static int parse(const char *s, Place *p) {
    char kind, ground[16];
    float a, b, c, d, from, to;
    memset(p, 0, sizeof *p);
    strcpy(p->name, "-");
    if (sscanf(s, "a %c %15s", &kind, ground) != 2) return 0;
    if (kind == 'c') {
        if (sscanf(s, "a c %*s %f %f %f %f %f %39s", &a, &b, &c, &from, &to, p->name) < 5 || !(c > 0)) return 0;
        p->low[0] = a - c, p->high[0] = a + c, p->low[2] = b - c, p->high[2] = b + c, p->radius = c;
    } else if (kind == 'b') {
        if (sscanf(s, "a b %*s %f %f %f %f %f %f %39s", &a, &b, &c, &d, &from, &to, p->name) < 6) return 0;
        p->low[0] = fminf(a, c), p->high[0] = fmaxf(a, c), p->low[2] = fminf(b, d), p->high[2] = fmaxf(b, d);
    } else return 0;
    p->low[1] = from, p->high[1] = to;
    p->ground = strcmp(ground, "depths") ? COOP_GROUND_SURFACE : COOP_GROUND_DEPTHS;
    return 1;
}

void coop_solo_line(const char *line) {
    plat_mutex_lock(&lock);
    if (line[1] == ' ' && line[2] == '[') coming_n = 0;
    else if (line[1] == ' ' && line[2] == ']') memcpy(arrived, coming, sizeof coming), arrived_n = coming_n, is_new = 1;
    else if (coming_n < PLACES) coming_n += parse(line, &coming[coming_n]);
    plat_mutex_unlock(&lock);
}

static int holds(const Place *p, int ground, const float pos[3], float edge) {
    if (ground != p->ground) return 0;
    for (int i = 0; i < 3; i++) if (!(pos[i] >= p->low[i] - edge && pos[i] <= p->high[i] + edge)) return 0;
    float r = p->radius + edge, dx = pos[0] - (p->low[0] + p->high[0]) * 0.5f, dz = pos[2] - (p->low[2] + p->high[2]) * 0.5f;
    return p->radius <= 0 || dx * dx + dz * dz <= r * r;
}

int coop_solo_thing(const char *n) {
    return !strncmp(n, "KorokCarryPassenger_Pair", 24) || !strncmp(n + (strncmp(n, "Dm_", 3) ? 0 : 3), "FldObj_ZonauShrine_KeyCrystal", 29);
}

static int note_build(uint64_t actor, const char *name, void *ctx) {
    (void)ctx;
    if (!coop_solo_thing(name)) return 0;
    uint64_t b = coop_actor_build(actor);
    for (int i = 0; b && i < build_n; i++) if (build[i] == b) b = 0;
    if (b && build_n < BUILDS) build[build_n++] = b;
    return 0;
}

static void take_list(void) {
    plat_mutex_lock(&lock);
    int take = is_new;
    if (take) memcpy(place, arrived, sizeof place), place_n = arrived_n, is_new = 0;
    plat_mutex_unlock(&lock);
    if (!take) return;
    memset(inside, 0, sizeof inside);
    rt_log("coop: %d places are each game's own", place_n);
}

void coop_solo_tick(void) {
    static uint64_t next_walk;
    static struct { float pos[3]; uint64_t at; } last[COOP_PLAYERS];
    if (!enabled()) return;
    uint64_t now = plat_now_ms();
    int me = coop_self();
    take_list();
    if (now >= next_walk) {
        next_walk = now + WALK_MS, build_n = 0;
        if (me >= 0) coop_actor_each(note_build, NULL);
    }
    any_active = 0;
    if (me < 0 || !place_n) return;
    uint8_t in[PLACES] = {0};
    for (int id = 0; id < COOP_PLAYERS; id++) {
        int ground = id == me ? coop_ground_own() : coop_ground_of(id);
        if (ground <= COOP_GROUND_NONE) continue;
        char name[COOP_NAME], anim[64];
        float pos[3], rot[4], frame;
        // their lines stop while they are in a menu: they are still where they were
        if (id == me ? game_player_pos(pos) : coop_player_peer(id, name, pos, rot, anim, &frame)) memcpy(last[id].pos, pos, sizeof pos), last[id].at = now;
        else if (!last[id].at || now - last[id].at > POSE_MS) continue;
        for (int i = 0; i < place_n; i++)
            if (holds(&place[i], ground, last[id].pos, inside[i] >> id & 1 ? EDGE : 0)) in[i] |= (uint8_t)(1u << id);
    }
    for (int i = 0; i < place_n; i++) {
        if (!in[i] != !inside[i]) rt_log("coop: '%s' is %s", place[i].name, in[i] ? "each game's own now: a player is in it" : "shared again");
        inside[i] = in[i], any_active |= in[i] != 0;
    }
}

int coop_solo_at(const float pos[3]) {
    int ground = any_active ? coop_ground_own() : COOP_GROUND_NONE;
    for (int i = 0; ground > COOP_GROUND_NONE && i < place_n; i++) if (inside[i] && holds(&place[i], ground, pos, EDGE)) return i;
    return -1;
}
const char *coop_solo_name(int i) { return i >= 0 && i < place_n ? place[i].name : "?"; }

int coop_solo_actor(uint64_t actor, const char *what) {
    static uint64_t said[SAID];
    static unsigned said_n;
    char name[48] = "";
    float pos[3];
    if (!actor || !enabled()) return 0;
    const char *why = NULL;
    coop_actor_name(actor, name);
    if (coop_solo_thing(name)) why = "never shared";
    if (!why && build_n) {
        uint64_t b = coop_actor_build(actor);
        for (int i = 0; b && i < build_n; i++) if (build[i] == b) why = "glued to something never shared";
    }
    if (!why && any_active && coop_actor_place(actor, pos)) {
        int i = coop_solo_at(pos);
        if (i >= 0) why = place[i].name;
    }
    if (!why) return 0;
    for (int i = 0; i < SAID; i++) if (said[i] == actor) return 1;
    said[said_n++ % SAID] = actor;
    rt_log("coop: %s stays this game's own %s: %s", *name ? name : "?", what, why);
    return 1;
}

// ---- keys: a small table by hash, each entry good for KEY_MS since it was last asked for
static struct { uint64_t key, until; } kept[KEYS];
static int kept_any;   // atomic: the usual answer is no
static PlatMutex kept_lock = PLAT_MUTEX_INIT;
enum { PROBES = 8 };
static unsigned slot_of(uint64_t key, unsigned i) { return (unsigned)((key * 0x9e3779b97f4a7c15ull >> 40) + i) % KEYS; }

void coop_solo_keep(uint64_t key) {
    if (!key) return;
    uint64_t now = plat_now_ms();
    plat_mutex_lock(&kept_lock);
    unsigned best = slot_of(key, 0);
    for (unsigned i = 0; i < PROBES; i++) {
        unsigned s = slot_of(key, i);
        if (kept[s].key == key) { best = s; break; }
        if (kept[s].until < kept[best].until) best = s;
    }
    kept[best].key = key, kept[best].until = now + KEY_MS;
    __atomic_store_n(&kept_any, 1, __ATOMIC_RELAXED);
    plat_mutex_unlock(&kept_lock);
}
int coop_solo_kept(uint64_t key) {
    if (!key || !__atomic_load_n(&kept_any, __ATOMIC_RELAXED)) return 0;
    uint64_t now = plat_now_ms();
    int yes = 0;
    plat_mutex_lock(&kept_lock);
    for (unsigned i = 0; i < PROBES && !yes; i++) {
        unsigned s = slot_of(key, i);
        if (kept[s].key == key && kept[s].until >= now) kept[s].until = now + KEY_MS, yes = 1;
    }
    plat_mutex_unlock(&kept_lock);
    return yes;
}
