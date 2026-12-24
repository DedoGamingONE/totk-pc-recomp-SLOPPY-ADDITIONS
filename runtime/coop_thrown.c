// What an enemy throws: "F <enemy> <n> <place> <turn: 3x3> <name> <ms>", from the game that runs the enemy, while the thing is out of
// its hands; n: the how-manieth of that name it had. The copy of the enemy has its own such things in its hands, so nothing is made
// for it: its n-th of that name (or the one it holds) flies where the other one does, and when that
// one dies, bursts say, "F x <enemy> <n> <reason> <name>" lets this one die with it. What it holds follows its hand and is not told.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "coop_clocks.h"
#include "coop_foes.h"
#include "coop_math.h"
#include "coop_pins.h"
#include "coop_player.h"
#include "host.h"

enum { HOLDERS = 48, THINGS = 12, TOLD = 48, LINKS = 1024, MOVING_MS = 28 };
#define LIES_S 1.0          // then it is nobody's any more
#define JUMP_M 5.0f

// ---- what each enemy has had in its hands

typedef struct { CoopRef it; char name[40]; int number, held, sent; float p[3], turn[9], said[3]; double moved; uint64_t ms, said_ms; int died; } Thing;   // died: 1 + why, to be said
typedef struct { uint64_t enemy; double seen; int n, shared; Thing thing[THINGS]; } Holder;
static PlatMutex lock = PLAT_MUTEX_INIT;   // holders' things (the network thread says them), told
static Holder holders[HOLDERS];
static int flying;                         // some of ours are out of hands: else a death is none of ours

// The game keeps who holds what as pairs in a table of the holder: [[actor+0x168]+0x2c8], its size before it.
static int linked(uint64_t holder, uint64_t *out, int most) {
    static uint64_t pairs[LINKS][2];
    uint64_t part = coop_get64(holder + 0x168), table = coop_object(part) ? coop_get64(part + 0x2c8) : 0;
    uint32_t size = table ? coop_get32(part + 0x2c0) : 0;
    int n = 0;
    if (size > LINKS) size = LINKS;
    if (!size || !coop_get(table, pairs, size * sizeof *pairs)) return 0;
    for (uint32_t i = 0; i < size && n < most; i++) if (pairs[i][0] == holder && coop_object(pairs[i][1])) out[n++] = pairs[i][1];
    return n;
}
int coop_hands_of(uint64_t who, uint64_t *out, int most) { return linked(who, out, most); }
static Holder *holder_of(uint64_t enemy) {
    for (int i = 0; i < HOLDERS; i++) if (holders[i].enemy == enemy) return &holders[i];
    return NULL;
}
static void hold(Holder *h, double now, int looked) {   // which of its things it still has; looked: and is there a new one
    uint64_t has[2 * THINGS];
    int n = h->n || looked ? linked(h->enemy, has, 2 * THINGS) : 0;
    for (int i = 0; i < h->n; i++) h->thing[i].held = 0;
    for (int j = 0; j < n; j++) {
        Thing *t = NULL, *room = NULL;
        for (int i = 0; i < h->n && !t; i++) if (h->thing[i].it.actor == has[j] && coop_ref(&h->thing[i].it)) t = &h->thing[i];
        char name[48];
        if (!t && looked && coop_actor_name(has[j], name) && strlen(name) < sizeof t->name && strncmp(name, "Enemy_", 6) && strcmp(name, "Player") && !coop_placed(has[j])) {
            int number = 0;   // the lowest that no other of that name has: its place in the hands is what the games have alike
            for (int again = 1; again;) {
                again = 0;
                for (int i = 0; i < h->n; i++) if (h->thing[i].number == number && !strcmp(h->thing[i].name, name) && coop_ref(&h->thing[i].it)) again = 1;
                number += again;
            }
            for (int i = 0; i < h->n && !room; i++) if (!coop_ref(&h->thing[i].it)) room = &h->thing[i];
            if (!room && h->n < THINGS) room = &h->thing[h->n++];
            if (!room) continue;
            *room = (Thing){.number = number, .moved = now};
            memcpy(room->name, name, sizeof room->name);
            coop_ref_set(&room->it, has[j]);
            t = room;
        }
        if (t) t->held = 1;
    }
}
static void holders_run(double now, int looked) {
    int n;
    const Foe *foes = coop_foes_here(&n);
    for (int i = 0; looked && i < n; i++) {
        int shared = coop_foe_shared(foes[i].actor);
        if ((!shared && !foes[i].copy) || !foes[i].life || coop_boss_name(foes[i].name)) continue;
        Holder *h = holder_of(foes[i].actor);
        for (int k = 0; !h && k < HOLDERS; k++) if (now - holders[k].seen > 1) h = &holders[k];
        if (!h) break;
        if (h->enemy != foes[i].actor) *h = (Holder){.enemy = foes[i].actor};
        h->seen = now, h->shared = shared;
    }
    uint64_t ms = plat_now_ms();
    int out = 0;
    for (int k = 0; k < HOLDERS; k++) {
        Holder *h = &holders[k];
        if (!h->enemy || now - h->seen > 1) continue;
        hold(h, now, looked);
        for (int i = 0; h->shared && i < h->n; i++) {
            Thing *t = &h->thing[i];
            uint64_t a = t->held ? 0 : coop_ref(&t->it);
            float p[3];
            if (!a || !coop_actor_place(a, p) || !coop_actor_turn(a, t->turn)) { t->ms = 0, t->moved = now; continue; }
            if (fabsf(p[0] - t->p[0]) + fabsf(p[1] - t->p[1]) + fabsf(p[2] - t->p[2]) > 0.01f) t->moved = now;
            memcpy(t->p, p, 12);
            t->ms = now - t->moved < LIES_S ? ms : 0, out |= t->ms != 0;
        }
    }
    __atomic_store_n(&flying, out, __ATOMIC_RELEASE);
}
void coop_thrown_died(uint64_t actor, int reason) {
    if (!__atomic_load_n(&flying, __ATOMIC_ACQUIRE)) return;
    plat_mutex_lock(&lock);
    for (int k = 0; k < HOLDERS; k++)
        for (int i = 0; holders[k].shared && i < holders[k].n; i++)
            if (holders[k].thing[i].it.actor == actor && holders[k].thing[i].said_ms) holders[k].thing[i].died = 1 + reason;
    plat_mutex_unlock(&lock);
}
size_t coop_thrown_lines(char *out, size_t cap) {
    size_t n = 0;
    uint64_t ms = plat_now_ms();
    plat_mutex_lock(&lock);
    for (int k = 0; k < HOLDERS; k++)
        for (int i = 0; holders[k].shared && i < holders[k].n && n + 256 < cap; i++) {
            Thing *t = &holders[k].thing[i];
            const float *p = t->p, *r = t->turn;
            if (t->died) {
                n += (size_t)snprintf(out + n, cap - n, "F x %llx %d %d %s\n", (unsigned long long)holders[k].enemy, t->number, t->died - 1, t->name);
                t->died = 0, t->ms = 0;
                continue;
            }
            if (!t->ms || ms - t->ms > 200 || t->ms - t->said_ms < MOVING_MS) continue;
            n += (size_t)snprintf(out + n, cap - n, "F %llx %d %.3f %.3f %.3f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %s %llu\n", (unsigned long long)holders[k].enemy,
                                  t->number, p[0], p[1], p[2], r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], t->name, (unsigned long long)t->ms);
            t->said_ms = t->ms;
        }
    plat_mutex_unlock(&lock);
    return n;
}

// ---- theirs

typedef struct { double t; CoopSpot at; } Moment;
typedef struct { uint64_t enemy; int number, n, dies; char name[40]; double came; Moment pose[8]; uint64_t actor; CoopHold hold; } Told;   // pose[0] the newest
static Told told[TOLD];

void coop_thrown_line(const char *line) {
    unsigned long long enemy, ms = 0;
    Told t = {0};
    CoopSpot at;
    float r[9];
    int reason;
    if (sscanf(line, "F x %llx %d %d %39s", &enemy, &t.number, &reason, t.name) == 4) {
        plat_mutex_lock(&lock);
        for (int i = 0; i < TOLD; i++) if (told[i].enemy == enemy && told[i].number == t.number && !strcmp(told[i].name, t.name)) told[i].dies = 1 + (reason & 31);
        plat_mutex_unlock(&lock);
        return;
    }
    if (sscanf(line, "F %llx %d %f %f %f %f %f %f %f %f %f %f %f %f %39s %llu", &enemy, &t.number, &at.p[0], &at.p[1], &at.p[2], &r[0], &r[1], &r[2], &r[3], &r[4], &r[5], &r[6], &r[7], &r[8],
               t.name, &ms) < 15 || !isfinite(at.p[0] + at.p[1] + at.p[2]) || !quat_from_matrix(r, at.q)) return;
    double came = (double)plat_now_ns() / 1e9;
    int row = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < TOLD; i++) {
        if (told[i].enemy == enemy && told[i].number == t.number && !strcmp(told[i].name, t.name)) { row = i; break; }
        if (told[i].came < told[row].came) row = i;
    }
    Told *o = &told[row];
    if (o->enemy != enemy || o->number != t.number || strcmp(o->name, t.name) || came - o->came > 1) *o = t, o->enemy = enemy;
    memmove(o->pose + 1, o->pose, sizeof o->pose - sizeof *o->pose);
    o->pose[0] = (Moment){ms ? (double)ms / 1000 : 0, at};   // 0: an older version, which does not say when
    if (!ms) o->pose[0].t = came;
    o->n += o->n < 8, o->came = came;
    plat_mutex_unlock(&lock);
}
static uint64_t numbered(uint64_t enemy, const Told *o) {
    Holder *h = holder_of(enemy);
    uint64_t in_hand = 0;
    for (int i = 0; h && i < h->n; i++) {
        uint64_t a = strcmp(h->thing[i].name, o->name) ? 0 : coop_ref(&h->thing[i].it);
        if (a && (h->thing[i].number == o->number || a == o->actor)) return a;
        if (a && h->thing[i].held) in_hand = a;
    }
    for (int i = 0; i < TOLD; i++) if (&told[i] != o && told[i].actor == in_hand && told[i].n) in_hand = 0;
    return in_hand;
}
static void show(Told *o, double now) {
    const Moment *b = &o->pose[0], *a = b;
    double t = coop_clock_shown(coop_foe_from(o->enemy), now);
    if (fabs(t - b->t) > 5) t = now - 0.1;   // told by our own clock
    for (int i = 1; i < o->n && a->t > t; i++) b = a, a = &o->pose[i];
    float u = b->t > a->t ? (float)fmax(0, fmin(1, (t - a->t) / (b->t - a->t))) : 1, turn[9];
    if (hypotf(hypotf(a->at.p[0] - b->at.p[0], a->at.p[1] - b->at.p[1]), a->at.p[2] - b->at.p[2]) > JUMP_M) u = 1;
    CoopSpot s;
    for (int i = 0; i < 3; i++) s.p[i] = a->at.p[i] + u * (b->at.p[i] - a->at.p[i]);
    quat_mix(a->at.q, b->at.q, u, s.q);
    quat_to_matrix(s.q, turn);
    coop_pin(o->actor, s.p, turn);
    coop_body_hold(&o->hold, coop_body(o->actor), &s, 1);
    coop_actor_write(o->actor, s.p, turn);
}

void coop_thrown_tick(Cpu *c, double now, int looked) {
    uint64_t die[8];
    int why[8], dies = 0;
    plat_mutex_lock(&lock);
    holders_run(now, looked);
    for (int i = 0; i < TOLD; i++) {
        Told *o = &told[i];
        if (!o->n) continue;
        if (now - o->came > 1) { o->n = 0, o->actor = 0; continue; }
        uint64_t enemy = coop_foe_copy(o->enemy), a = enemy ? numbered(enemy, o) : 0;
        if (a != o->actor) {
            o->actor = a, o->hold = (CoopHold){0};
            if (a) rt_log("foes: a thrown %s flies as its own game has it", o->name);
        }
        if (a && now - o->came < 0.5) show(o, now);
        if (o->dies) {
            int reason = o->dies - 1;
            die[dies] = a, why[dies] = reason, dies += a && dies < 7;
            o->n = 0, o->dies = 0, o->actor = 0;
        }
    }
    plat_mutex_unlock(&lock);
    for (int i = 0; i < dies; i++) rt_log("foes: a thrown thing ends as in its own game (%d): %d", why[i], coop_thing_die(c, die[i], why[i]));   // may come back here
}
