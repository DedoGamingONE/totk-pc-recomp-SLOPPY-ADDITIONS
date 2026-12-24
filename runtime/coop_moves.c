// The game whose player sets a thing moving owns it: the game's physics moves it there and its place goes to the others,
// "y <key> <seconds> <place> <rests> <player> <held>", until it rests. Whoever holds it (Ultrahand, Recall, a stick) goes before
// one that merely moves it, then the lower player number. What the owner left lying is said again now and then, so a player
// who came later, or whose copy was knocked aside, has it right too.
//
// The others show it a little in the past, by the owner's clock (each player has one of their own): every frame their copy
// gets the speed that brings it to the owner's place at the end of the step. It stays an ordinary body, so it carries and
// pushes what it meets; it is put somewhere outright only when far off. A push on a resting copy goes to its owner
// ("z <key> <speed> <player>"). A copy that is still scenery is moved by its record and woken (coop_records.c).
//
// A death ends it: "y e <key> <reason> <player>". What the game itself does to a thing (it falls into the abyss, its logic
// takes it away) then happens to the copy too; breaking is told apart (coop.c). After that the thing is left alone until the
// owner has ended it and the game made it again here, so its old life's places never move the new one.
#include "coop_moves.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "coop_clocks.h"
#include "coop_devices.h"
#include "coop_game.h"
#include "coop_made.h"
#include "coop_math.h"
#include "coop_player.h"
#include "coop_records.h"
#include "coop_solo.h"
#include "host.h"

enum { OWNS = 512, FOLLOWS = 128, POSES = 16, HEARD = 512, DEADS = 64, LOOKED = 256 };
#define LOOK_S 0.1              // the walk over all actors
#define SAY_S 0.033
#define SAY_STILL_S 0.2         // held, but not moving
#define REST_S 0.6
#define RESAY_S 20.0
#define SLOWEST 0.25f           // m/s: less is a thing settling
#define LOST_S 1.5              // no line for so long: its owner let go, or is gone
#define GIVEN_S 2.0             // given up, or just made: its owner speaks within this time
#define PULL_S 0.1f             // a copy closes what it is off in about this time
#define PULL_MOST 12.0f         // m/s
#define TURN_MOST 10.0f         // rad/s
#define FAR_M 2.0f
#define CREEP_EVERY 16
#define CREPT_M 0.02f
#define CREPT_TURN 0.03f
#define SETTLED_M 0.01f
#define SETTLED_TURN 0.02f

typedef struct { double t; CoopSpot at; int rests; } Moment;
typedef struct {
    uint64_t key, actor;
    CoopSpot at, still_at;
    double still_since, said, named, taken;
    int held, moves, sent;      // moves: 0 it lies where this game left it
} Own;
typedef struct {
    uint64_t key, actor, body, record;
    Moment pose[POSES];
    int n, last, from, held;    // from: whose; held: in their hands
    double heard, wake, missing, settling, pushed;
    int wakes, pushes, rests;   // rests: the copy lies at their rest place
    int laid;                   // the scenery has it
    float record_was[12];       // the record's own place, before theirs went in; record 0: untouched
} Follow;
typedef struct { uint64_t key; Moment pose; double at; float push[3]; int from, held; enum { PLACE, PUSH, END } what; int reason; } Heard;

static PlatMutex lock = PLAT_MUTEX_INIT;
static Heard heard[HEARD];      // a ring, the oldest go first: the game may not have looked for a while (loading)
static unsigned heard_n, heard_done;
static struct { uint64_t key; int ended, made; double at; } dead[DEADS];
static int dead_n;              // written under the lock, read anywhere
static struct { uint64_t key, actor; int reason; } died[32];
static int died_n;
static Own own[OWNS];           // the game thread's; the follows' keys change under the lock
static Follow follow[FOLLOWS];
static int own_n, follow_n;
static double seconds;          // this frame's
static unsigned frame;

static Own *own_of(uint64_t key) { for (int i = 0; i < own_n; i++) if (own[i].key == key) return &own[i]; return NULL; }
static Follow *follow_of(uint64_t key) { for (int i = 0; i < follow_n; i++) if (follow[i].key == key) return &follow[i]; return NULL; }
static int dead_of(uint64_t key) { for (int i = 0; i < dead_n; i++) if (dead[i].key == key) return i; return -1; }
static double clock_now(void) { return (double)plat_now_ns() / 1e9; }
static float len(const float v[3]) { return hypotf(hypotf(v[0], v[1]), v[2]); }
static float apart(const float a[3], const float b[3]) { return hypotf(hypotf(a[0] - b[0], a[1] - b[1]), a[2] - b[2]); }

// From one rotation to another, as an axis times an angle: what a turning speed is made of.
static void turn_to(const float a[4], const float b[4], float w[3]) {
    float d[4] = {b[0] * a[3] - b[3] * a[0] - b[1] * a[2] + b[2] * a[1], b[1] * a[3] - b[3] * a[1] - b[2] * a[0] + b[0] * a[2],
                  b[2] * a[3] - b[3] * a[2] - b[0] * a[1] + b[1] * a[0], b[3] * a[3] + b[0] * a[0] + b[1] * a[1] + b[2] * a[2]};
    float s = len(d), by = s < 1e-6f ? 2 : 2 * atan2f(s, fabsf(d[3])) / s;
    if (d[3] < 0) by = -by;
    for (int i = 0; i < 3; i++) w[i] = d[i] * by;
}
static float turned(const float a[4], const float b[4]) { float w[3]; turn_to(a, b, w); return len(w); }

// ---- the lines

void coop_moves_line(const char *line) {
    Heard h = {.at = clock_now(), .from = -1};
    unsigned long long key = 0;
    CoopSpot *s = &h.pose.at;
    int ok;
    if (line[0] == 'z') h.what = PUSH, ok = sscanf(line, "z %llx %f %f %f %d", &key, &h.push[0], &h.push[1], &h.push[2], &h.from) == 5 && isfinite(len(h.push));
    else if (line[1] && line[2] == 'e' && line[3] == ' ') h.what = END, ok = sscanf(line, "y e %llx %d %d", &key, &h.reason, &h.from) == 3;
    else {
        h.what = PLACE;
        ok = sscanf(line, "y %llx %lf %f %f %f %f %f %f %f %d %d %d", &key, &h.pose.t, &s->p[0], &s->p[1], &s->p[2], &s->q[0], &s->q[1], &s->q[2], &s->q[3],
                    &h.pose.rests, &h.from, &h.held) >= 11 && isfinite(len(s->p)) && isfinite(h.pose.t) && quat_unit(s->q);
    }
    if (!ok || !key || h.from == coop_self() || h.from < 0 || h.from >= COOP_PLAYERS || coop_solo_kept(key)) return;
    h.key = key;
    plat_mutex_lock(&lock);
    heard[heard_n++ % HEARD] = h;
    if (heard_n - heard_done > HEARD) heard_done = heard_n - HEARD;
    plat_mutex_unlock(&lock);
}
static void say(Own *o, double now, int rests) {
    char line[200];
    const float *p = o->at.p, *q = o->at.q;
    snprintf(line, sizeof line, "y %llx %.4f %.4f %.4f %.4f %.5f %.5f %.5f %.5f %d %d %d\n", (unsigned long long)o->key, now, p[0], p[1], p[2], q[0], q[1],
             q[2], q[3], rests, coop_self(), o->held);
    coop_say(line);
    o->said = now, o->sent = 1;
}

// ---- who has what

static void follow_drop(Follow *f) {
    plat_mutex_lock(&lock);
    *f = follow[--follow_n];
    plat_mutex_unlock(&lock);
}
static void own_drop(Own *o) { *o = own[--own_n]; }

static Own *take(uint64_t key, uint64_t actor, double now) {
    Follow *f = follow_of(key);
    Own *o = own_of(key);
    if (f) follow_drop(f);
    if (!o) {
        if (own_n == OWNS) {   // the longest at rest makes room
            for (int i = 0; i < own_n; i++) if (!own[i].moves && (!o || own[i].still_since < o->still_since)) o = &own[i];
            if (!o) return NULL;
        } else o = &own[own_n++];
        *o = (Own){.key = key};
    }
    o->actor = actor, o->moves = 1, o->still_since = now;
    if (!coop_body_spot(coop_body(actor), &o->at)) o->at = (CoopSpot){.q = {0, 0, 0, 1}};
    o->still_at = o->at;
    return o;
}
void coop_moves_take(uint64_t key, uint64_t actor, double now) {
    Own *o = take(key, actor, now);
    if (o) o->taken = now;
}
void coop_moves_give(uint64_t key) {   // until their first word it is nobody's, so that what it does here meanwhile is no claim
    Own *o = own_of(key);
    if (o) own_drop(o);
    if (follow_of(key) || follow_n == FOLLOWS) return;
    plat_mutex_lock(&lock);
    follow[follow_n++] = (Follow){.key = key, .from = -1, .heard = clock_now()};
    plat_mutex_unlock(&lock);
}
int coop_moves_mine(uint64_t key) { return own_of(key) != NULL; }
int coop_moves_held(uint64_t key) { Own *o = own_of(key); return o && o->held; }
int coop_moves_theirs(uint64_t key) {
    plat_mutex_lock_shared(&lock);
    int yes = follow_of(key) != NULL;
    plat_mutex_unlock_shared(&lock);
    return yes;
}
int coop_moves_driven(uint64_t key) { Follow *f = follow_of(key); return f && !f->rests; }
int coop_moves_copies(uint64_t *actors, int most) {
    int n = 0;
    for (int i = 0; i < follow_n && n < most; i++) if (follow[i].actor) actors[n++] = follow[i].actor;
    return n;
}
uint64_t coop_key_actor(uint64_t key) {
    if (coop_key_made(key)) return coop_made_actor(key);
    uint64_t r = coop_record(key), a = r ? coop_record_actor(r) : 0;
    if (a) return a;
    Own *o = own_of(key);
    Follow *f = follow_of(key);
    a = o ? o->actor : f ? f->actor : 0;
    return a && coop_key(a) == key ? a : 0;
}

// ---- what moves here

typedef struct { uint64_t actor; float p[3]; } Look;
static Look looks[2][LOOKED];
static int looks_n[2], looking;

static int creature(const char *n) {   // they move themselves, in every game
    static const char *const kinds[] = {"Enemy_", "Npc_", "Animal_", "Horse", "Player"};
    for (int i = 0; i < 5; i++) if (!strncmp(n, kinds[i], strlen(kinds[i]))) return 1;
    return 0;
}
static int moves(uint64_t actor) {   // it has speed, and is elsewhere than at the last look: some report a speed while they lie still
    uint64_t body = coop_body(actor);
    Look l = {.actor = actor};
    float v[3];
    if (!body || coop_body_steered(body) || !coop_body_velocity(body, v) || len(v) < SLOWEST || !coop_actor_place(actor, l.p)) return 0;
    if (looks_n[looking] < LOOKED) looks[looking][looks_n[looking]++] = l;
    for (int i = 0; i < looks_n[!looking]; i++) if (looks[!looking][i].actor == actor) return apart(looks[!looking][i].p, l.p) > 0.02f;
    return 0;
}
// A stone lifted over the head is in none of the states that say held. Its grip says it is in use, which it also says for a
// moment after it came into the world; awake and close to Link as well, it is in his hands.
enum { CARRIED = 2, GRIP_USED = 0x380, BODY_AWAKE = 0x8000 };
static float link_at[3];
static int link_here;
static int carried(uint64_t actor) {
    uint64_t grip = link_here ? coop_actor_part(actor, COOP_PART_GRIP) : 0, body = grip ? coop_body(actor) : 0;
    float p[3];
    if (!body || (coop_get64(grip + 0x20) & GRIP_USED) != GRIP_USED || !(coop_get64(body + 0x68) & BODY_AWAKE)) return 0;
    return coop_actor_place(actor, p) && apart(p, link_at) < 3.5f ? CARRIED : 0;
}
static int look(uint64_t actor, const char *name, void *ctx) {
    double now = *(double *)ctx;
    uint64_t record = coop_record_of(actor), key = record ? coop_record_place(record) : 0;
    if (!key) coop_made_see(actor, name, now), key = coop_key(actor);
    if (!key || coop_thing_fused(actor)) return 0;
    Follow *f = follow_of(key);
    if (f && !f->actor) f->actor = actor;   // not on its area's record any more: the game moved it to another
    int held = coop_thing_held(actor) || coop_devices_driven(coop_actor_build(actor)) ? 1 : creature(name) ? 0 : carried(actor);
    if (!held && (creature(name) || !moves(actor))) return 0;
    if (coop_solo_actor(actor, "(moved)")) { coop_solo_keep(key); return 0; }
    Own *o = own_of(key);
    if (!held && (f || dead_of(key) >= 0)) return 0;   // another's; or it moves out of the world, dying
    int fresh = !o || !o->moves;
    if (fresh || f) o = take(key, actor, now);
    if (!o) return 0;
    o->held = held, o->actor = actor;
    if (fresh) rt_log("moves: %s (%016llx) is ours: %s", name, (unsigned long long)key, held == CARRIED ? "carried" : held ? "held" : "it moves here");
    return 0;
}
static void own_run(Own *o, double now, int due, int *resaid) {
    CoopSpot was = o->at;
    if (!o->moves && (now - o->said < RESAY_S || *resaid)) {   // one that lies still may yet creep, down a slope or with what it lies on
        CoopSpot at;
        if ((frame + (unsigned)(o - own)) % CREEP_EVERY || now - o->said < 1 || coop_key(o->actor) != o->key || !coop_body_spot(coop_body(o->actor), &at)) return;
        if (apart(at.p, was.p) < CREPT_M && turned(at.q, was.q) < CREPT_TURN) return;
    }
    if (coop_key(o->actor) != o->key || coop_thing_fused(o->actor) || !coop_body_spot(coop_body(o->actor), &o->at)) {
        o->at = was;
        if (o->moves) rt_log("moves: %016llx is gone here", (unsigned long long)o->key);
        o->key = 0;
        return;
    }
    if (!o->moves) {
        *resaid = 1;   // one a frame
        say(o, now, 1);
        return;
    }
    if (coop_solo_actor(o->actor, "(moved)")) {   // it came into a one-player place: the others' stays where it went in
        say(o, now, 1), coop_solo_keep(o->key);
        o->key = 0;
        return;
    }
    if (apart(o->at.p, o->still_at.p) > 0.004f || turned(o->at.q, o->still_at.q) > 0.006f) o->still_at = o->at, o->still_since = now;
    int still = now - o->still_since >= 0.1, rests = !o->held && now - o->still_since >= REST_S;
    if (rests) o->moves = 0;
    if (rests || (due && (!o->held || !still || now - o->said >= SAY_STILL_S))) say(o, now, rests);
    char name[48];
    if (o->held && now - o->named >= 2 && coop_actor_name(o->actor, name)) o->named = now, coop_made_called(o->key, name, &o->at);
}
static void owns_run(double now) {
    static double look_at, say_at;
    if (now >= look_at || look_at - now > 1) {
        look_at = now + LOOK_S;
        for (int i = 0; i < own_n; i++) own[i].held = 0;
        looks_n[looking] = 0;
        uint64_t link = game_player_actor();
        link_here = link && coop_actor_place(link, link_at);
        coop_actor_each(look, &now);
        looking = !looking;
    }
    int due = now >= say_at || say_at - now > 1, resaid = 0;   // all at the same moment, so a build's parts stay together
    if (due) say_at = now + SAY_S;
    for (int i = 0; i < own_n; i++) {
        own_run(&own[i], now, due, &resaid);
        if (!own[i].key) own_drop(&own[i--]);
    }
}

// ---- what the others say

static void place_heard(const Heard *h, double now) {
    coop_clock_sent(h->from, h->pose.t, h->at);
    int d = dead_of(h->key);
    if (d >= 0) { dead[d].at = now; return; }
    Own *o = own_of(h->key);
    if (o) {
        int first = h->from < coop_self();
        if (o->held) return;
        if (o->moves ? (now - o->taken < 1 && !h->held) || !(first || !o->sent || h->held) : h->pose.rests && !first) return;
        rt_log("moves: player %d has %016llx now", h->from, (unsigned long long)h->key);
        own_drop(o);
    }
    Follow *f = follow_of(h->key);
    if (!f) {
        if (follow_n == FOLLOWS) {   // the one that has lain the longest makes room
            for (int i = 0; i < follow_n; i++) if (follow[i].rests && (!f || follow[i].heard < f->heard)) f = &follow[i];
            if (!f) return;
            follow_drop(f);
        }
        plat_mutex_lock(&lock);
        f = &follow[follow_n++];
        *f = (Follow){.key = h->key, .from = h->from};
        plat_mutex_unlock(&lock);
    } else if (f->from < 0) f->from = h->from;
    else if (f->from != h->from) {   // two of the others at once: as they settle it between them
        if (now - f->heard < 0.3 && h->from > f->from && !(h->held && !f->held)) return;
        f->from = h->from, f->n = 0;
    }
    if (f->n && h->pose.t <= f->pose[f->last].t) return;
    f->last = f->n ? (f->last + 1) % POSES : 0, f->n += f->n < POSES;
    f->pose[f->last] = h->pose, f->held = h->held, f->heard = h->at, f->pushes = 0;
}
static void push_heard(Cpu *c, const Heard *h, double now) {
    Own *o = own_of(h->key);
    uint64_t a = o ? coop_key_actor(h->key) : 0, body = a ? coop_body(a) : 0;
    float v[3];
    if (!body || o->held || !coop_body_velocity(body, v)) return;
    for (int i = 0; i < 3; i++) v[i] += h->push[i];
    coop_body_drive(c, body, v, NULL);
    take(h->key, a, now);
}

// ---- deaths

static void dead_add(uint64_t key, int ended, double now) {
    plat_mutex_lock(&lock);
    int i = dead_of(key);
    if (i < 0) {
        if (dead_n == DEADS) memmove(dead, dead + 1, sizeof dead[0] * (DEADS - 1)), dead_n--;
        i = dead_n++, dead[i].key = key, dead[i].ended = dead[i].made = 0;
    }
    dead[i].ended |= ended, dead[i].at = now;
    plat_mutex_unlock(&lock);
}
void coop_moves_died(uint64_t actor, int reason) {   // inside the game's own death: only noted
    uint64_t key = coop_key(actor);
    if (key && died_n < 32 && (own_of(key) || follow_of(key))) died[died_n].key = key, died[died_n].actor = actor, died[died_n++].reason = reason;
}
void coop_moves_made(uint64_t actor) {
    if (!__atomic_load_n(&dead_n, __ATOMIC_RELAXED)) return;
    uint64_t record = coop_record_of(actor), place = record ? coop_record_place(record) : 0;
    if (!place) return;
    plat_mutex_lock(&lock);
    int i = dead_of(place);
    if (i >= 0) dead[i].made = 1;
    plat_mutex_unlock(&lock);
}
static int follow_end(uint64_t key) {
    Follow *f = follow_of(key);
    if (!f) return 0;
    if (f->record && coop_record(key) == f->record) coop_record_put(f->record, f->record_was);   // its next life starts where it belongs
    follow_drop(f);
    return 1;
}
static int the_game_s(int reason) {   // the game does this to it, not a player: see DeathReason in coop.c
    return reason == 0 || reason == 5 || (reason >= 13 && reason <= 15) || (reason >= 17 && reason <= 19);
}
static void deaths_run(double now) {
    for (int i = 0; i < died_n; i++) {
        Own *o = own_of(died[i].key);
        if (o) {
            char line[96];
            snprintf(line, sizeof line, "y e %llx %d %d\n", (unsigned long long)o->key, died[i].reason, coop_self());
            coop_say(line);
            own_drop(o);
        } else follow_end(died[i].key);
        dead_add(died[i].key, o != NULL, now);
        rt_log("moves: %016llx, %s, died here (%d)", (unsigned long long)died[i].key, o ? "ours" : "a copy", died[i].reason);
    }
    died_n = 0;
    if (!dead_n) return;
    plat_mutex_lock(&lock);
    for (int i = 0; i < dead_n; i++) {
        if (now - dead[i].at > LOST_S) dead[i].ended = 1;
        if (dead[i].ended && dead[i].made) dead[i--] = dead[--dead_n];
    }
    plat_mutex_unlock(&lock);
}
static void end_heard(Cpu *c, const Heard *h, double now) {
    int had = follow_end(h->key), d = dead_of(h->key), did = -1;
    if (d >= 0) { dead[d].ended = 1; return; }   // it died here first
    if (the_game_s(h->reason)) {
        uint64_t a = coop_key_actor(h->key);
        if (coop_thing_live(a)) dead_add(h->key, 1, now), did = coop_thing_die(c, a, h->reason);
    }
    if (had || did >= 0)
        rt_log("moves: %016llx died in player %d's game (%d)%s", (unsigned long long)h->key, h->from, h->reason, did > 0 ? ": here too" : did == 0 ? ": refused here" : "");
}

// ---- the copies

static void pose_at(const Follow *f, double t, CoopSpot *s, int *rests) {
    const Moment *b = &f->pose[f->last], *a = b;
    float u = 0;
    *rests = 0;
    if (t >= b->t && b->rests) *rests = 1;
    else if (t >= b->t && f->n > 1) {   // a little further the way it went
        a = &f->pose[(f->last + POSES - 1) % POSES];
        if (b->t - a->t > 1e-4 && t - b->t < 0.25) u = (float)((t - a->t) / (b->t - a->t));
        else a = b;
    } else for (int i = 1; i < f->n && t < b->t; i++) {
        a = &f->pose[(f->last + POSES - i) % POSES];
        if (t >= a->t) { u = (float)((t - a->t) / (b->t - a->t)); break; }
        b = a;
    }
    for (int i = 0; i < 3; i++) s->p[i] = a->at.p[i] + (b->at.p[i] - a->at.p[i]) * u;
    quat_mix(a->at.q, b->at.q, u > 1 ? 1 : u, s->q);
}
static void limit(float v[3], float most) { float l = len(v); if (l > most) for (int i = 0; i < 3; i++) v[i] *= most / l; }

// It is not an actor here: its scenery goes along in steps until the game has made one of it. 0: nothing more to do.
static int scenery(Cpu *c, Follow *f, uint64_t record, const CoopSpot *to, int rests, double now) {
    if (record && (rests ? !f->laid : now >= f->wake)) {
        float was[12];
        if (!coop_record_get(record, was)) return 0;
        if (rests && !f->wakes && apart(was, to->p) < SETTLED_M) return 0;   // it stands there
        if (f->record != record) memcpy(f->record_was, was, sizeof was), f->record = record;
        if (coop_record_place_at(record, to)) {
            coop_record_wake(c, record);
            f->wake = now + 1, f->laid = rests, f->wakes++;
        }
    }
    if (!rests) f->laid = 0;
    if (!f->missing) f->missing = now;
    if (record ? f->wakes >= 3 : now - f->missing > 1.5 && coop_records_ready()) coop_made_missing(c, f->key, to, f->from, now);
    if (rests) return !f->laid && now - f->missing < 30;
    return now - f->heard < LOST_S;
}
static void settle(Cpu *c, Follow *f, const CoopSpot *to, float off, float off_turn, double now) {
    static const float none[3];
    if (!f->settling) f->settling = now;
    int there = off < SETTLED_M && off_turn < SETTLED_TURN;
    if (!there && now - f->settling < 1) return;
    if (!there) coop_thing_put(c, f->actor, to);
    coop_body_drive(c, f->body, none, none);
    f->rests = 1, f->settling = 0;
}
// 0: this follow is over.
static int follow_run(Cpu *c, Follow *f, double now) {
    CoopSpot to, before, here;
    int rests, rested;
    if (!f->n) return now - f->heard < GIVEN_S;
    double t = coop_clock_shown(f->from, now) + seconds;   // the speed set now shows at the end of the step
    if (!coop_player_seen(f->from) && now - f->heard > LOST_S) return 0;
    pose_at(f, t, &to, &rests), pose_at(f, t - seconds, &before, &rested);
    if (f->actor && coop_key(f->actor) != f->key) f->actor = 0, f->rests = 0;
    if (coop_solo_at(to.p) >= 0 || (f->actor && coop_solo_actor(f->actor, "(a copy)"))) { coop_solo_keep(f->key); return 0; }
    if (!f->actor) {
        int made = coop_key_made(f->key);
        uint64_t record = made ? 0 : coop_record(f->key), a = made ? coop_made_actor(f->key) : record ? coop_record_actor(record) : 0;
        if (a && coop_thing_state(a) >= 5) return 1;   // the last one is still leaving
        if (!a || !coop_body(a)) return made ? now - f->heard < 30 || rests : scenery(c, f, record, &to, rests, now);
        char name[48] = "";
        coop_actor_name(f->actor = a, name);
        f->missing = 0;
        rt_log("moves: %s (%016llx) follows player %d's", name, (unsigned long long)f->key, f->from);
    }
    if (!(f->body = coop_body(f->actor)) || coop_thing_state(f->actor) != 4 || !coop_body_spot(f->body, &here)) return now - f->heard < 30;
    if (!rests && now - f->heard > LOST_S) return 0;
    float off = apart(here.p, to.p), off_turn = turned(here.q, to.q), v[3], w[3], pull[3];
    if (!rests) f->rests = 0, f->settling = 0;
    if (f->rests) {
        if (off > 1.5f * CREPT_M || off_turn > 1.5f * CREPT_TURN) f->rests = 0;
        if (!coop_body_velocity(f->body, v) || len(v) < SLOWEST || now - f->pushed < 0.25) return 1;
        if (++f->pushes > 4) return 0;   // its owner does not answer: whoever pushes it has it
        char line[128];
        snprintf(line, sizeof line, "z %llx %.3f %.3f %.3f %d\n", (unsigned long long)f->key, v[0], v[1], v[2], coop_self());
        coop_say(line);
        f->pushed = now, f->rests = 0;   // back to where they have it, until they say more
    }
    if (off > FAR_M) {
        static int told;
        if (told++ < 40) rt_log("moves: %016llx was %.1f m off: put there", (unsigned long long)f->key, off);
        coop_thing_put(c, f->actor, &to);
        return 1;
    }
    for (int i = 0; i < 3; i++) pull[i] = (before.p[i] - here.p[i]) / PULL_S;
    limit(pull, PULL_MOST);
    for (int i = 0; i < 3; i++) v[i] = (to.p[i] - before.p[i]) / (float)seconds + pull[i];
    turn_to(here.q, before.q, pull);
    for (int i = 0; i < 3; i++) pull[i] /= PULL_S;
    limit(pull, TURN_MOST);
    turn_to(before.q, to.q, w);
    for (int i = 0; i < 3; i++) w[i] = w[i] / (float)seconds + pull[i];
    coop_body_drive(c, f->body, v, w);
    if (rests) settle(c, f, &to, off, off_turn, now);
    return 1;
}

int coop_moves_list(CoopMoving *out, int most) {
    int n = 0;
    for (int i = 0; i < own_n && n < most; i++) out[n++] = (CoopMoving){own[i].key, own[i].actor, coop_self(), own[i].moves};
    for (int i = 0; i < follow_n && n < most; i++) out[n++] = (CoopMoving){follow[i].key, follow[i].actor, follow[i].from, !follow[i].rests};
    return n;
}

void coop_moves_tick(Cpu *c, double now) {
    static double last;
    static Heard news[HEARD];
    int n = 0;
    seconds = last ? fmin(fmax(now - last, 0.004), 0.1) : 1.0 / 60, last = now;
    plat_mutex_lock(&lock);
    while (heard_done != heard_n) news[n++] = heard[heard_done++ % HEARD];
    plat_mutex_unlock(&lock);
    frame++;
    coop_records_tick();
    deaths_run(now);
    for (int i = 0; i < n; i++) {
        if (news[i].what == PLACE) place_heard(&news[i], now);
        else if (news[i].what == PUSH) push_heard(c, &news[i], now);
        else end_heard(c, &news[i], now);
    }
    owns_run(now);
    for (int i = 0; i < follow_n; i++) if (!follow_run(c, &follow[i], now)) follow_drop(&follow[i--]);
}
