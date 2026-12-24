// TOTK_COOP_THINGS=<s>: from then on this game's player, as it were, takes a cart and a fan out of the pouch (0 s), pushes the
// cart (6 s), glues the fan on it (12 s), switches it on (18 s) and off (24 s), pulls it off (28 s) and puts both away (32 s).
// TOTK_COOP_PUSH=<name prefix>@<s>~<m/s>: the nearest loose thing whose name begins so is thrown, away from Link and up.
// TOTK_COOP_STAND=<name prefix>@<s>~<metres>: Link stands so far from the nearest thing whose name begins so, and it is ahead of him.
// TOTK_COOP_ITEM_DROP=<actor>@<s>: an item of that name falls beside Link and is everyone's, as if he had let go of it.
// TOTK_COOP_BREAK=<name prefix>@<s>~<reason>: the nearest thing of the map whose name begins so dies, as if Link had broken it. With
// ? for the name, the breakable things around him are listed.
// TOTK_COOP_KILL=<metres>@<s>[~<damage>]: every enemy so near that this game runs or shows is hurt so much then, else killed.
// TOTK_COOP_FOES_LOG=1: ten times a second, where each enemy near Link is, whose it is and its life.
// TOTK_COOP_THINGS_LOG=1: once a second, where every shared thing that has moved is here; two games' logs show what they
// disagree on.
#include "coop_things_test.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_devices.h"
#include "coop_foes.h"
#include "coop_game.h"
#include "coop_glue.h"
#include "coop_items.h"
#include "coop_made.h"
#include "coop_moves.h"
#include "coop_places.h"
#include "host.h"

#define CART "SpObj_Cart_A_01"
#define FAN "SpObj_WindGenerator_A_01"
static volatile int wanted;              // things asked for that have not come yet

int coop_things_test_made(const char *name) {
    if (!wanted || (strcmp(name, CART) && strcmp(name, FAN))) return 0;
    wanted--;
    return 1;
}

typedef struct { const char *name; float me[3], far; uint64_t actor; int any; } Near;
static int nearer(uint64_t actor, const char *name, void *ctx) {
    Near *n = ctx;
    float p[3];
    if (strncmp(name, n->name, strlen(n->name)) || (!n->any && !coop_thing_loose(actor)) || !coop_actor_place(actor, p)) return 0;
    float d = hypotf(hypotf(p[0] - n->me[0], p[1] - n->me[1]), p[2] - n->me[2]);
    if (d < n->far) n->far = d, n->actor = actor;
    return 0;
}
static uint64_t nearest(const char *name, float me[3]) {
    Near n = {.name = name, .far = 60};
    if (!coop_actor_place(game_player_actor(), n.me)) return 0;
    coop_actor_each(nearer, &n);
    memcpy(me, n.me, 12);
    return n.actor;
}
static void push(Cpu *c, const char *name, float speed) {
    float me[3], p[3] = {0}, v[3];
    uint64_t a = nearest(name, me);
    if (!a && game_player_pose(me, &(float){0})) {   // one that fell from a pouch
        Near n = {.name = name, .me = {me[0], me[1], me[2]}, .far = 30, .any = 1};
        coop_actor_each(nearer, &n), a = n.actor;
    }
    if (a && coop_actor_place(a, p)) {
        float flat = fmaxf(hypotf(p[0] - me[0], p[2] - me[2]), 0.1f);
        v[0] = (p[0] - me[0]) / flat * speed, v[1] = speed, v[2] = (p[2] - me[2]) / flat * speed;
        coop_body_drive(c, coop_body(a), v, NULL);
    }
    rt_log("things test: push %s (%016llx)", name, (unsigned long long)(a ? coop_key(a) : 0));
}

static void stand(const char *name, float off) {
    Near n = {.name = name, .far = 60, .any = 1};
    float yaw, p[3];
    if (!game_player_pose(n.me, &yaw)) return;
    coop_actor_each(nearer, &n);
    if (!n.actor || !coop_actor_place(n.actor, p)) { rt_log("things test: no %s here", name); return; }
    coop_teleport_to((float[3]){p[0] - off * sinf(yaw), p[1] + 0.1f, p[2] - off * cosf(yaw)}, 0.3);
    rt_log("things test: Link before %s (%016llx) at %.1f %.1f %.1f", name, (unsigned long long)coop_key(n.actor), p[0], p[1], p[2]);
}

static int drop(Cpu *c, const char *name) {   // 1: it is there and shared
    static int asked;
    CoopSpot s = {.q = {0, 0, 0, 1}};
    if (!coop_actor_place(game_player_actor(), s.p)) return 0;
    if (!asked) {
        s.p[0] += 1.5f, s.p[1] += 2, asked = 1;
        coop_thing_make(c, name, &s);
        return 0;
    }
    Near n = {.name = name, .me = {s.p[0], s.p[1], s.p[2]}, .far = 6, .any = 1};
    coop_actor_each(nearer, &n);
    if (n.actor) coop_item_share(n.actor, ITEM_THING, NULL), rt_log("things test: %s dropped", name);
    return n.actor != 0;
}

static int breakable(uint64_t actor, const char *name, void *ctx) {
    Near *n = ctx;
    float p[3];
    if (!coop_placed(actor) || !coop_actor_part(actor, COOP_PART_LIFE) || coop_actor_part(actor, COOP_PART_BRAIN) || coop_actor_part(actor, COOP_PART_ITEM) ||
        !coop_thing_live(actor) || !coop_actor_place(actor, p)) return 0;
    float d = hypotf(hypotf(p[0] - n->me[0], p[1] - n->me[1]), p[2] - n->me[2]);
    if (*n->name == '?' && d < n->far) rt_log("things test: %.0f m %s %016llx life %d at %.1f %.1f %.1f", d, name, (unsigned long long)coop_placed(actor), coop_life(actor), p[0], p[1], p[2]);
    else if (!strncmp(name, n->name, strlen(n->name)) && d < n->far) n->far = d, n->actor = actor;
    return 0;
}
static void break_one(Cpu *c, const char *name, int reason) {
    Near n = {.name = name, .far = 80};
    char full[48] = "nothing";
    if (!coop_actor_place(game_player_actor(), n.me)) return;
    coop_actor_each(breakable, &n);
    if (*name == '?') return;
    coop_actor_name(n.actor, full);
    rt_log("things test: %s (%016llx) dies (%d): %d", full, (unsigned long long)coop_placed(n.actor), reason, n.actor ? coop_thing_die(c, n.actor, reason) : -1);
}

static void step(Cpu *c, int n) {
    static const float fan[12] = {1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 0};
    static uint64_t joint;
    float me[3];
    uint64_t a = n ? nearest(CART, me) : 0, b = n ? nearest(FAN, me) : 0;
    if (!n) {
        CoopSpot s = {.q = {0, 0, 0, 1}};
        if (!coop_actor_place(game_player_actor(), s.p)) return;
        wanted = 2;
        s.p[0] += 2.5f, s.p[1] += 1.5f, s.p[2] += 1;
        coop_thing_make(c, CART, &s);
        s.p[1] += 1.5f, s.p[2] += 2.5f;
        coop_thing_make(c, FAN, &s);
        rt_log("things test: a cart and a fan");
        return;
    }
    if (!a || !b) { rt_log("things test: step %d: they are not here", n); return; }
    if (n == 1) push(c, CART, 4);
    if (n == 2) joint = coop_glue_join(c, a, 0, b, 0, fan, 1), rt_log("things test: glued: %d", joint != 0);
    if (n == 3 || n == 4) coop_devices_switch(c, b, n == 3), rt_log("things test: the fan %s", n == 3 ? "on" : "off");
    if (n == 5 && joint) coop_glue_part(c, joint), rt_log("things test: apart");
    if (n == 6) coop_thing_remove(c, a), coop_thing_remove(c, b), rt_log("things test: put away");
}
static void where(void) {
    static CoopMoving m[640];
    int n = coop_moves_list(m, 640);
    for (int i = 0; i < n; i++) {
        CoopSpot s;
        char name[48] = "?";
        if (!m[i].actor || coop_key(m[i].actor) != m[i].key || !coop_body_spot(coop_body(m[i].actor), &s)) continue;
        coop_actor_name(m[i].actor, name);
        rt_log("things at %.3f: %016llx %s player %d's %s at %.3f %.3f %.3f turn %.4f %.4f %.4f %.4f", plat_now_ns() / 1e9, (unsigned long long)m[i].key, name,
               m[i].whose, m[i].moves ? "moving" : "still", s.p[0], s.p[1], s.p[2], s.q[0], s.q[1], s.q[2], s.q[3]);
    }
}

static void foes(float near, int damage) {   // damage -1: only the log
    int n;
    const Foe *f = coop_foes_here(&n);
    float me[3], p[3], r[9];
    if (!coop_actor_place(game_player_actor(), me)) return;
    for (int i = 0; i < n; i++) {
        if (!coop_thing_live(f[i].actor) || !coop_actor_place(f[i].actor, p) || !coop_actor_turn(f[i].actor, r)) continue;
        float d = hypotf(hypotf(p[0] - me[0], p[1] - me[1]), p[2] - me[2]);
        int life = coop_life(f[i].actor);
        if (d > near) continue;
        if (damage < 0) rt_log("foe at %.3f: %s %016llx %s %.3f %.3f %.3f facing %.0f life %d, %.0f m", (double)plat_now_ns() / 1e9, f[i].name, (unsigned long long)f[i].place, f[i].copy ? "copy" : "own",
                               p[0], p[1], p[2], atan2f(r[2], r[8]) * 57.3f, life, d);
        else if (life > 0) coop_life_set(f[i].actor, life > damage ? life - damage : 0), rt_log("things test: %s hurt, %d left", f[i].name, life > damage ? life - damage : 0);
    }
}

void coop_things_test(Cpu *c, double t) {
    static const float when[] = {0, 6, 12, 18, 24, 28, 32};
    static int read, log, at;
    static double from, push_at, drop_at, break_at, next;
    static char what[64], item[64], brk[64];
    static int reason;
    static float speed, kill_m, stand_m;
    static char before[64];
    static double stand_at;
    static double kill_at, foes_next;
    static int kill, foes_log;
    if (!read) {
        const char *k = cfg_get("TOTK_COOP_KILL"), *fl = cfg_get("TOTK_COOP_FOES_LOG");
        kill = COOP_LIFE_MOST, foes_log = fl && *fl == '1';
        if (!k || sscanf(k, "%f@%lf~%d", &kill_m, &kill_at, &kill) < 2) kill_at = 0;
        const char *s = cfg_get("TOTK_COOP_THINGS"), *p = cfg_get("TOTK_COOP_PUSH"), *l = cfg_get("TOTK_COOP_THINGS_LOG"), *d = cfg_get("TOTK_COOP_ITEM_DROP"), *b = cfg_get("TOTK_COOP_BREAK");
        const char *st = cfg_get("TOTK_COOP_STAND");
        if (!st || sscanf(st, "%63[^@]@%lf~%f", before, &stand_at, &stand_m) != 3) stand_at = 0;
        from = s ? atof(s) : 0, log = l && *l == '1', read = 1;
        if (!p || sscanf(p, "%63[^@]@%lf~%f", what, &push_at, &speed) != 3) push_at = 0;
        if (!d || sscanf(d, "%63[^@]@%lf", item, &drop_at) != 2) drop_at = 0;
        if (!b || sscanf(b, "%63[^@]@%lf~%d", brk, &break_at, &reason) != 3) break_at = 0;
    }
    if (from && at < (int)(sizeof when / sizeof when[0]) && t >= from + when[at]) step(c, at++);
    if (push_at && t >= push_at) push(c, what, speed), push_at = 0;
    if (stand_at && t >= stand_at) stand_at = 0, stand(before, stand_m);
    if (break_at && t >= break_at) break_one(c, brk, reason), break_at = 0;
    if (drop_at && t >= drop_at && drop(c, item)) drop_at = 0;
    if (kill_at && t >= kill_at) foes(kill_m, kill), kill_at = 0;
    if (foes_log && (t >= foes_next || foes_next - t > 2)) foes_next = t + 0.1, foes(120, -1);
    if (log && (t >= next || next - t > 2)) next = floor(t) + 1, where();
}
