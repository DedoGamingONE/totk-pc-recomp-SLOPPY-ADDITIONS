// Three kinds, by who made the thing:
//   mine    the player here: out of the pouch, or by Autobuild. This game gives it a key and tells the others its name and
//           place, again now and then for those who join or come near; they make a copy (theirs) and drop it when it is gone here.
//   paired  another thing (a tree its trunk, the trunk its log). Every game that has the maker makes its own, so the key comes
//           from the maker's key, the name and which of that name it is. Nobody makes a copy.
//   enemy   as paired, for an enemy out of a placed nest; only used to know the same one in two games.
// What the world makes on its own, items, creatures and what a living creature makes stay each game's own; what a dead one
// drops is paired. The lines (docs/online-protocol.md): w + <key> <player> <name> <place>, w - <key> <player>, and w = as w +
// for something held, so a game that never had it can make it.
#include "coop_made.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "coop_game.h"
#include "coop_moves.h"
#include "coop_player.h"
#include "coop_solo.h"
#include "host.h"

#define FROM_POUCH 0x7003a81668ull       // what the create job says made it, when no actor did
#define FROM_AUTOBUILD 0x7003a4e008ull
enum { THINGS = 256, SETS = 512, WAYS = 4, IN = 64, NAMED = 64, GONE = 64, DEAD = 64, BOSS = 256 };
enum { MADE_IN_PLAY = 0x400000 };        // a record's flag
#define COPY_REACH_M 250.0f              // no copy farther than the world is loaded
#define MISSING_REACH_M 80.0f            // so near everything is loaded: what is not here is not still coming
#define AGAIN_S 2.0                      // told again while it moves
#define STILL_S 6.0                      // and while it stands
#define MADE_WAIT_S 10.0
#define NOT_AGAIN_S 20.0                 // a copy that left by itself is not made again so soon

typedef enum { MINE, THEIRS, PAIRED, ENEMY } Kind;
typedef struct {
    uint64_t key, actor, record, base;   // base: of all of that name by that maker; actor 0: not there yet
    Kind kind;
    int from, nth;
    char name[48];
    double born, told;
    float told_at[3];
} Thing;
typedef struct { uint64_t actor, record, maker, maker_record, maker_key; uint32_t age; char by[40]; } Note;
typedef struct { char op; uint64_t key; int from; char name[48]; CoopSpot at; double when; } Line;

static PlatMutex lock = PLAT_MUTEX_INIT;   // everything here; `things` is written by the game thread alone, which reads it without
static Thing things[THINGS];
static int things_n;
static Note notes[SETS][WAYS];
static uint32_t note_age;
static Line in[IN], named[NAMED];
static int in_n, named_next;
static struct { uint64_t record, key; double at; int copy; } gone[GONE];
static int gone_next;
static struct { uint64_t actor, record; } dead[DEAD], boss[BOSS];
static int dead_next, boss_next;

static int starts(const char *s, const char *with) { return !strncmp(s, with, strlen(with)); }
static int creature(const char *n) {
    return starts(n, "Enemy_") || starts(n, "Npc_") || starts(n, "Animal_") || starts(n, "Horse") || strstr(n, "Zonau_BlockMaster");
}
static int shareable(const char *n) {
    return !creature(n) && !starts(n, "Item_") && !starts(n, "Weapon_") && !starts(n, "Armor_") && !starts(n, "Player") && !strstr(n, "CoopPeer");
}
static float apart(const float a[3], const float b[3]) { return hypotf(hypotf(a[0] - b[0], a[1] - b[1]), a[2] - b[2]); }

// The same in every version that is to play together.
static uint64_t mix(uint64_t h, uint64_t v) { return (h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2))) * 0xff51afd7ed558ccdull; }
static uint64_t base_of(uint64_t maker_key, const char *name) {
    uint64_t h = mix(0xcbf29ce484222325ull, maker_key);
    while (*name) h = mix(h, (uint8_t)*name++);
    return h;
}

// ---- the game's threads: what was made by whom

static int listed(const uint64_t (*list)[2], int n, uint64_t actor, uint64_t record) {
    for (int i = 0; i < n; i++) if (list[i][0] == actor && list[i][1] == record) return 1;
    return 0;
}
#define LISTED(list, n, actor, record) listed((const uint64_t (*)[2])(list), n, actor, record)

void coop_made_died(uint64_t actor) {
    char name[48];
    if (!coop_actor_name(actor, name) || !creature(name)) return;
    plat_mutex_lock(&lock);
    dead[dead_next].actor = actor, dead[dead_next].record = coop_record_of(actor), dead_next = (dead_next + 1) % DEAD;
    plat_mutex_unlock(&lock);
}
static Note *note_of(uint64_t actor) { return notes[(actor >> 4) * 0x9e3779b1u % SETS]; }

void coop_made_note(uint64_t actor, uint64_t maker, uint64_t kind) {
    char name[48], by[48] = "";
    uint64_t record = coop_record_of(actor), maker_record = maker ? coop_record_of(maker) : 0;
    int player = kind == FROM_POUCH || kind == FROM_AUTOBUILD;
    if ((!maker && !player) || !record || !coop_actor_name(actor, name)) return;
    if (maker) coop_actor_name(maker, by);
    plat_mutex_lock(&lock);
    if (maker && (coop_boss_name(by) || LISTED(boss, BOSS, maker, maker_record)))
        boss[boss_next].actor = actor, boss[boss_next].record = record, boss_next = (boss_next + 1) % BOSS;
    if ((shareable(name) || starts(name, "Enemy_")) && (!creature(by) || LISTED(dead, DEAD, maker, maker_record))) {
        Note *set = note_of(actor), *n = set;
        for (int i = 0; i < WAYS; i++) {
            if (set[i].actor == actor) { n = &set[i]; break; }
            if (set[i].age < n->age) n = &set[i];
        }
        *n = (Note){.actor = actor, .record = record, .maker = player || !strcmp(by, "Player") ? 0 : maker, .maker_record = maker_record,
                    .maker_key = maker_record ? coop_record_place(maker_record) : 0, .age = ++note_age};
        snprintf(n->by, sizeof n->by, "%s", *by ? by : "the player");
    }
    plat_mutex_unlock(&lock);
}
int coop_made_by_boss(uint64_t actor) {
    plat_mutex_lock_shared(&lock);
    int yes = LISTED(boss, BOSS, actor, coop_record_of(actor));
    plat_mutex_unlock_shared(&lock);
    return yes;
}

// ---- the table

static Thing *by_key(uint64_t key) { for (int i = 0; i < things_n; i++) if (things[i].key == key) return &things[i]; return NULL; }
static Thing *by_record(uint64_t record) { for (int i = 0; i < things_n; i++) if (things[i].record == record) return &things[i]; return NULL; }
static uint64_t key_here(uint64_t actor, int enemy) {
    uint64_t record = coop_record_of(actor), key = 0;
    if (!record) return 0;
    plat_mutex_lock_shared(&lock);
    Thing *t = by_record(record);
    if (t && t->actor == actor && (t->kind == ENEMY) == enemy) key = t->key;
    plat_mutex_unlock_shared(&lock);
    return key;
}
uint64_t coop_key(uint64_t actor) {
    uint64_t record = coop_record_of(actor), place = record ? coop_record_place(record) : 0;
    return place ? place : key_here(actor, 0);
}
uint64_t coop_made_enemy_key(uint64_t actor) { return key_here(actor, 1); }
int coop_key_made(uint64_t key) {
    plat_mutex_lock_shared(&lock);
    int yes = by_key(key) != NULL;
    plat_mutex_unlock_shared(&lock);
    return yes;
}
uint64_t coop_made_actor(uint64_t key) {
    plat_mutex_lock_shared(&lock);
    Thing *t = by_key(key);
    uint64_t a = t ? t->actor : 0, record = t ? t->record : 0;
    plat_mutex_unlock_shared(&lock);
    return a && coop_record_of(a) == record ? a : 0;
}
static Thing *enter(Thing t) {
    plat_mutex_lock(&lock);
    Thing *at = things_n < THINGS ? &things[things_n++] : NULL;
    if (at) *at = t;
    plat_mutex_unlock(&lock);
    if (!at) {
        static int told;
        if (!told++) rt_log("made: %d things known, no room for %s", THINGS, t.name);
    }
    return at;
}
static void leave(int i, double now) {
    plat_mutex_lock(&lock);
    if (things[i].actor) {   // what it made a moment ago still wants its key
        gone[gone_next].record = things[i].record, gone[gone_next].key = things[i].key, gone[gone_next].at = now, gone[gone_next].copy = things[i].kind == THEIRS;
        gone_next = (gone_next + 1) % GONE;
    }
    things[i] = things[--things_n];
    plat_mutex_unlock(&lock);
}
static int left_lately(uint64_t key, double now) {
    for (int i = 0; i < GONE; i++) if (gone[i].key == key && gone[i].copy && now - gone[i].at < NOT_AGAIN_S) return 1;
    return 0;
}

// ---- the lines

static void say(char op, uint64_t key, const char *name, const CoopSpot *s) {
    char line[200];
    const float *p = s->p, *q = s->q;
    snprintf(line, sizeof line, "w %c %llx %d %s %.4f %.4f %.4f %.5f %.5f %.5f %.5f\n", op, (unsigned long long)key, coop_self(), name, p[0], p[1], p[2],
             q[0], q[1], q[2], q[3]);
    coop_say(line);
}
void coop_made_called(uint64_t key, const char *name, const CoopSpot *s) { say('=', key, name, s); }

static void announce(Thing *t, double now) {
    CoopSpot s;
    if (!coop_body_spot(coop_body(t->actor), &s)) return;
    if (t->told && now - t->told < STILL_S && apart(s.p, t->told_at) < 0.1f) return;
    t->told = now;
    if (coop_solo_actor(t->actor, "(made in play)")) { coop_solo_keep(t->key); return; }
    memcpy(t->told_at, s.p, 12);
    say('+', t->key, t->name, &s);
}
void coop_made_line(const char *text) {
    Line l = {.at.q = {0, 0, 0, 1}, .when = plat_now_ms() / 1e3};
    unsigned long long key;
    float *p = l.at.p, *q = l.at.q;
    int n = sscanf(text, "w %c %llx %d %47s %f %f %f %f %f %f %f", &l.op, &key, &l.from, l.name, &p[0], &p[1], &p[2], &q[0], &q[1], &q[2], &q[3]);
    if (n < 3 || l.from == coop_self() || (l.op != '-' && (n < 11 || (l.op != '+' && l.op != '=')))) return;
    l.key = key;
    plat_mutex_lock(&lock);
    if (l.op == '=') {
        int i = 0;
        while (i < NAMED && named[i].key != l.key) i++;
        if (i == NAMED) i = named_next, named_next = (named_next + 1) % NAMED;
        named[i] = l;
    } else {
        int i = 0;
        while (i < in_n && in[i].key != l.key) i++;   // the newest word about each counts
        if (i < IN) in[i] = l, in_n += i == in_n;
    }
    plat_mutex_unlock(&lock);
}

// ---- the game thread

static void enemy_or_pair(Thing *t, Note *n, double now) {
    uint64_t key = n->maker_key;
    for (int i = 0; !key && i < things_n; i++) if (things[i].record == n->maker_record) key = things[i].key;
    for (int i = 0; !key && i < GONE; i++) if (gone[i].record == n->maker_record && now - gone[i].at < 60) key = gone[i].key;
    if (!key) {
        static int told;
        if (told++ < 20) rt_log("made: %s by %s, which has no key: not shared", t->name, n->by);
        return;
    }
    t->base = base_of(key, t->name);
    for (int i = 0; i < things_n; i++) if (things[i].kind >= PAIRED && things[i].base == t->base && things[i].nth == t->nth) t->nth++, i = -1;   // the lowest free
    t->key = mix(t->base, (t->kind == ENEMY ? 0x164000ull : 1) + (uint64_t)t->nth);
    if (enter(*t)) rt_log("made: %s by %s is %016llx (%d), as in the other games", t->name, n->by, (unsigned long long)t->key, t->nth);
}
void coop_made_see(uint64_t actor, const char *name, double now) {
    uint64_t record = coop_record_of(actor);
    if (!record) return;
    Thing *known = by_record(record);
    if (known) {
        if (known->actor || strcmp(name, known->name)) return;
        plat_mutex_lock(&lock);
        known->actor = actor;
        plat_mutex_unlock(&lock);
        coop_moves_give(known->key);   // it drops to the ground in every game: its maker's fall is the one that counts
        rt_log("made: player %d's %s (%016llx) stands here", known->from, name, (unsigned long long)known->key);
        return;
    }
    int enemy = starts(name, "Enemy_");
    if (!enemy && !shareable(name)) return;
    if (!(coop_get32(record + 0x98) & MADE_IN_PLAY) || coop_get64(record + 0x88) != ~0ull || !coop_thing_live(actor)) return;
    if (!enemy && (!coop_thing_loose(actor) || coop_get32(actor + 0x5ac) & 4)) return;   // 4: Autobuild's ghost, until it is built
    Note n = {0}, *set = note_of(actor);
    plat_mutex_lock(&lock);
    for (int i = 0; i < WAYS; i++) if (set[i].actor == actor) n = set[i], set[i].actor = 0;
    plat_mutex_unlock(&lock);
    if (n.record != record) return;   // the world's own, or older than the session
    if (!enemy && (coop_thing_fused(actor) || coop_thing_fused_for(actor, n.maker ? n.maker : game_player_actor()))) return;
    Thing t = {.actor = actor, .record = record, .kind = enemy ? ENEMY : n.maker ? PAIRED : MINE, .from = coop_self(), .born = now};
    snprintf(t.name, sizeof t.name, "%s", name);
    if (enemy && (!n.maker_key || starts(n.by, "Enemy_"))) return;   // only a placed nest's
    if (t.kind != MINE) { enemy_or_pair(&t, &n, now); return; }
    static uint32_t session, count;
    if (!session) session = (uint32_t)(plat_now_ns() ^ plat_now_ns() >> 23) & 0xffff;
    t.key = 0xaull << 60 | (uint64_t)(coop_self() & 0xff) << 48 | (uint64_t)session << 32 | ++count;
    Thing *at = enter(t);
    if (at) announce(at, now), rt_log("made: %s here (%016llx): to the others", name, (unsigned long long)t.key);
}

static uint64_t copy(Cpu *c, uint64_t key, const char *name, const CoopSpot *s, int from, double now) {
    uint64_t record = things_n < THINGS ? coop_thing_make(c, name, s) : 0;
    if (!record) return 0;
    Thing t = {.key = key, .record = record, .kind = THEIRS, .from = from, .born = now};
    snprintf(t.name, sizeof t.name, "%s", name);
    enter(t);
    rt_log("made: player %d's %s (%016llx): a copy at %.1f %.1f %.1f", from, name, (unsigned long long)key, s->p[0], s->p[1], s->p[2]);
    return record;
}
static const char *why_not(const Line *l, double now) {
    float me[3];
    if (coop_solo_kept(l->key) || coop_solo_at(l->at.p) >= 0) { coop_solo_keep(l->key); return "a one-player place"; }
    if (!coop_same_place(l->from)) return "its player is somewhere else";
    if (left_lately(l->key, now)) return "it left here lately";
    if (!coop_actor_place(game_player_actor(), me)) return "no world yet";
    return apart(me, l->at.p) <= COPY_REACH_M ? NULL : "too far";
}
static void hear(Cpu *c, const Line *l, double now) {
    Thing *t = by_key(l->key);
    if (l->op == '-') {
        if (!t || t->kind != THEIRS) return;
        rt_log("made: %s (%016llx) is gone in player %d's game: here too", t->name, (unsigned long long)t->key, t->from);
        uint64_t a = coop_made_actor(t->key);
        leave((int)(t - things), now);
        if (a) coop_thing_remove(c, a);
        return;
    }
    if (t) return;
    const char *why = why_not(l, now);
    if (!why) { copy(c, l->key, l->name, &l->at, l->from, now); return; }
    static struct { uint64_t key; const char *why; } told[32];
    static int next;
    for (int i = 0; i < 32; i++) if (told[i].key == l->key && told[i].why == why) return;
    told[next].key = l->key, told[next].why = why, next = (next + 1) % 32;
    rt_log("made: player %d's %s (%016llx) not made here: %s", l->from, l->name, (unsigned long long)l->key, why);
}
uint64_t coop_made_missing(Cpu *c, uint64_t key, const CoopSpot *s, int from, double now) {
    static struct { uint64_t key; double at; } asked[16];
    static int next;
    Line l = {0};
    float me[3];
    plat_mutex_lock(&lock);
    for (int i = 0; i < NAMED; i++) if (named[i].key == key && plat_now_ms() / 1e3 - named[i].when < 30) l = named[i];
    plat_mutex_unlock(&lock);
    if (!l.key || by_key(key) || left_lately(key, now) || !coop_same_place(from)) return 0;
    for (int i = 0; i < 16; i++) if (asked[i].key == key && now - asked[i].at < 5) return 0;
    if (!coop_actor_place(game_player_actor(), me) || apart(me, s->p) > MISSING_REACH_M) return 0;
    asked[next].key = key, asked[next].at = now, next = (next + 1) % 16;
    return copy(c, key, l.name, s, from, now);
}
void coop_made_tick(Cpu *c, double now) {
    static Line heard[IN];
    plat_mutex_lock(&lock);
    int n = in_n;
    memcpy(heard, in, sizeof in[0] * (size_t)n), in_n = 0;
    plat_mutex_unlock(&lock);
    for (int i = 0; i < n; i++) hear(c, &heard[i], now);
    for (int i = 0; i < things_n; i++) {
        Thing *t = &things[i];
        if (!t->actor) {
            if (now - t->born > MADE_WAIT_S) rt_log("made: %s (%016llx) never came", t->name, (unsigned long long)t->key), leave(i--, now);
            continue;
        }
        if ((unsigned)coop_thing_state(t->actor) >= 7 || coop_record_of(t->actor) != t->record) {
            char line[64];
            snprintf(line, sizeof line, "w - %llx %d\n", (unsigned long long)t->key, coop_self());
            if (t->kind == MINE) coop_say(line);
            if (t->kind != ENEMY) rt_log("made: %s (%016llx) is gone%s", t->name, (unsigned long long)t->key, t->kind == MINE ? ": the others' copies go too" : "");
            leave(i--, now);
        } else if (t->kind == MINE && now - t->told >= AGAIN_S) announce(t, now);
    }
}
