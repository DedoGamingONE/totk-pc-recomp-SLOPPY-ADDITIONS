#include "coop_body.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "coop_math.h"
#include "host.h"

#define MAIN 0x7000000000ull
#define SET_VELOCITY (MAIN + 0x567750)     // (body, &v, 0): asks the body for it, for the next step; wakes one that rests
#define SET_TURNING (MAIN + 0x25a1f0)      // (body, &w, 0)
#define MOVE_BODY (MAIN + 0x25a450)         // (body, &3x4): there from the next step on, its speed kept
#define PUT_BODIES (MAIN + 0x9d98dc)       // (physics object, &3x4, 0)
#define MAKE_ACTOR (MAIN + 0x599670)       // (manager, &name, &request, watcher, 1, 0, 0, 0; 0, &result, &record)
#define TAKE_MADE (MAIN + 0x50d6bc)        // (ticket, 1, 0): its actor, set going; the ticket is used up
#define DROP_TICKET (MAIN + 0x2ae4d2c)     // (&ticket)
#define CALL_OFF (MAIN + 0x97df04)         // (&ticket, 0)
#define KILL (MAIN + 0x1b4b738)            // (life, reason, 0, 0)
#define UNMAKE_ACTOR (MAIN + 0x63baa8)     // (actor, 0): off the live list, gone some seconds later; nothing is dropped
#define ACTOR_MANAGER (MAIN + 0x3ad7450)
enum { STATE_AT = 0x24 };

static uint64_t object_at(uint64_t a) { uint64_t p = a ? coop_get64(a) : 0; return coop_object(p) ? p : 0; }
static uint64_t bodies(uint64_t actor) { uint64_t p = coop_actor_part(actor, COOP_PART_BODIES); return p ? object_at(p + 0x20) : 0; }

uint64_t coop_body(uint64_t actor) { uint64_t b = bodies(actor); return b ? object_at(b + 0x150) : 0; }

int coop_body_spot(uint64_t body, CoopSpot *s) {
    float m[12], turn[9];
    if (!body || !coop_get(body + 0x98, m, sizeof m)) return 0;
    for (int i = 0; i < 12; i++) if (!isfinite(m[i])) return 0;
    for (int row = 0; row < 3; row++) memcpy(turn + 3 * row, m + 4 * row, 12), s->p[row] = m[4 * row + 3];
    return quat_from_matrix(turn, s->q);
}
int coop_body_velocity(uint64_t body, float v[3]) {
    return body && coop_get(body + 0xf8, v, 12) && isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]);
}
int coop_body_steered(uint64_t body) { return (int)(coop_get64(body + 0x68) >> 7 & 1); }

void coop_body_drive(Cpu *c, uint64_t body, const float v[3], const float *w) {
    static float ask[2][4] __attribute__((aligned(16)));   // the game reads (and may clamp) them where they are
    memcpy(ask[0], v, 12);
    rt_call(c, SET_VELOCITY, 3, body, (uint64_t)(uintptr_t)ask[0], (uint64_t)0);
    if (!w) return;
    memcpy(ask[1], w, 12);
    rt_call(c, SET_TURNING, 3, body, (uint64_t)(uintptr_t)ask[1], (uint64_t)0);
}
static void spot_matrix(const CoopSpot *s, float m[12]) {
    float turn[9];
    quat_to_matrix(s->q, turn);
    for (int row = 0; row < 3; row++) memcpy(m + 4 * row, turn + 3 * row, 12), m[4 * row + 3] = s->p[row];
}
void coop_body_move(Cpu *c, uint64_t body, const CoopSpot *s) {
    static float m[12] __attribute__((aligned(16)));
    spot_matrix(s, m);
    rt_call(c, MOVE_BODY, 2, body, (uint64_t)(uintptr_t)m);
}

// The engine's record of how a body moves: [world+0x150] + 0x80 each, a turn, the centre of its mass in doubles, its speeds. A body
// knows its number in the world and which of the two worlds it is in; the world knows the body back.
#define PHYSICS (MAIN + 0x3ad27c8)
enum { MOTION = 0x80, MOTIONS = 0x4000, ENTRY = 0xc0 };
static uint64_t motion_of(uint64_t body) {
    uint64_t number = coop_get64(object_at(body + 0x70) + 8), worlds = object_at(object_at(PHYSICS) + 0xc8);
    uint64_t world = worlds && number != ~0ull ? object_at(object_at(worlds + 0xc0 + 8 * (coop_get32(body + 0x68) >> 5 & 1)) + 0xe0) : 0;
    uint64_t entries = object_at(world + 0x38), entry = entries ? entries + (number & 0xffffff) * ENTRY : 0, motions = object_at(world + 0x150);
    uint32_t n = entry && coop_get64(entry + 0xb8) == body ? coop_get32(entry + 0x80) : 0;
    return n && n < MOTIONS && motions ? motions + (uint64_t)n * MOTION : 0;
}
int coop_body_hold(CoopHold *h, uint64_t body, const CoopSpot *s, int still) {
    struct { float turn[4]; double centre[3]; } m;
    uint64_t at = body ? motion_of(body) : 0;
    float to[3], back[4];
    if (!at || !coop_get(at, &m, sizeof m)) return 0;
    if (h->body != body) {
        CoopSpot is;
        if (!coop_body_spot(body, &is)) return 0;
        for (int i = 0; i < 3; i++) to[i] = (float)(m.centre[i] - is.p[i]);
        quat_back(is.q, back), quat_turn(back, to, h->centre), quat_times(back, m.turn, h->turn);
        h->body = body;
    }
    quat_turn(s->q, h->centre, to), quat_times(s->q, h->turn, m.turn);
    for (int i = 0; i < 3; i++) m.centre[i] = (double)s->p[i] + to[i];
    coop_put(at, &m, sizeof m);
    if (still) coop_put(at + 0x28, (const char[0x18]){0}, 0x18), coop_put(at + 0x60, (const char[0xc]){0}, 0xc), coop_put(at + 0x70, (const char[0xc]){0}, 0xc);
    return 1;
}
int coop_thing_put(Cpu *c, uint64_t actor, const CoopSpot *s) {
    static float m[12] __attribute__((aligned(16)));
    uint64_t b = coop_body(actor) ? bodies(actor) : 0;
    if (!b) return 0;
    spot_matrix(s, m);
    rt_call(c, PUT_BODIES, 3, b, (uint64_t)(uintptr_t)m, (uint64_t)0);
    return 1;
}
int coop_thing_state(uint64_t actor) { uint32_t s; return actor && coop_get(actor + STATE_AT, &s, 4) ? (int)s : -1; }

int coop_thing_held(uint64_t actor) {
    uint64_t grip = coop_actor_part(actor, COOP_PART_GRIP), body, build = coop_actor_build(actor);
    if (grip) {
        uint64_t f = coop_get64(grip + 0x20);
        if (f >> 16 & 1) return 1;                                        // Ultrahand's
        if ((f >> 41 & 1 || f >> 45 & 1) && !(f >> 51 & 1)) return 1;     // Autobuild pulls it into its plan; bit 51: a ghost
    }
    if ((body = coop_body(actor)) && coop_get64(body + 0x68) >> 38 & 1) return 1;   // Recall
    return build && coop_get32(build + 0x878) & 1;
}
int coop_thing_fused(uint64_t actor) { uint64_t p = coop_actor_part(actor, COOP_PART_ATTACH); return p && coop_get32(p + 0x420) == 4; }

int coop_thing_loose(uint64_t actor) { return coop_actor_part(actor, COOP_PART_GRIP) && coop_body(actor); }

int coop_thing_fused_for(uint64_t actor, uint64_t who) {
    for (int slot = 0; who && slot < 6; slot++)
        if (coop_fused_to(coop_worn(who, slot)) == actor) return 1;
    return 0;
}

// What the game's request takes: where, and a list of settings, empty here.
typedef struct {
    float pos[3], turn[9], scale[3];
    uint32_t pad;
    const char *label;
    uint8_t unused[16];
    void *settings, *others[6];
    uint8_t given, pad2[7];   // 1 pos, 2 turn, 4 scale
} Request;
typedef struct { int32_t most; uint32_t pad; void *list; int32_t n; uint32_t pad2; uint8_t room[32][0xc8]; } Settings;
_Static_assert(offsetof(Request, settings) == 0x58 && offsetof(Request, given) == 0x90 && sizeof(Request) == 0x98, "the game's layout");

// One entry of the list: a kind (1 a text, 2 a number), its key and room for it, the value at 0x98.
static void setting(uint8_t *to, const CoopSetting *from, char *text, size_t cap) {
    char *key = (char *)to + 0x14;
    memcpy(to, &(int32_t){from->text ? 1 : 2}, 4), memcpy(to + 8, &key, 8), memcpy(to + 0x10, &(int32_t){0x80}, 4);
    snprintf(key, 0x80, "%s", from->key);
    if (from->text) snprintf(text, cap, "%s", from->text), memcpy(to + 0x98, &text, 8);
    else memcpy(to + 0x98, &from->number, 4);
}

static int ask_for(Cpu *c, const char *name, const CoopSpot *s, const CoopSetting *with, int n, uint64_t *order, uint64_t *record_at) {
    static Request ask;
    static Settings list;
    static char text[64], values[8][64];
    static const char *text_at;
    static uint32_t result;
    static uint64_t record;
    static const uint32_t entry[2] = {0xa9ba7bfd, 0xa9016ffc};
    uint32_t there[2];
    uint64_t manager = coop_get64(ACTOR_MANAGER);
    if (!manager || !coop_get(MAKE_ACTOR, there, sizeof there) || memcmp(there, entry, sizeof entry)) return 0;
    memset(&ask, 0, sizeof ask);
    memcpy(ask.pos, s->p, 12), quat_to_matrix(s->q, ask.turn);
    ask.scale[0] = ask.scale[1] = ask.scale[2] = 1;
    ask.label = "", ask.settings = &list, ask.given = 7;
    list.most = 32, list.list = list.room, list.n = 0;
    for (int i = 0; i < n && list.n < 8; i++) {
        if (!with[i].key || (with[i].text && !*with[i].text)) continue;
        memset(list.room[list.n], 0, sizeof list.room[0]);
        setting(list.room[list.n], &with[i], values[list.n], sizeof values[0]), list.n++;
    }
    snprintf(text, sizeof text, "%s", name), text_at = text;
    result = 0, record = 0;
    if (order) *order = 0;
    uint64_t sp = c->sp;
    c->sp = (sp - 64) & ~15ull;   // the last three go on the guest's stack
    memcpy((void *)(uintptr_t)c->sp, (const uint64_t[3]){0, (uint64_t)(uintptr_t)&result, (uint64_t)(uintptr_t)&record}, 24);
    uint64_t ok = rt_call(c, MAKE_ACTOR, 8, manager, (uint64_t)(uintptr_t)&text_at, (uint64_t)(uintptr_t)&ask, (uint64_t)(uintptr_t)order, (uint64_t)1, (uint64_t)0, (uint64_t)0, (uint64_t)0);
    c->sp = sp;
    if (record_at) *record_at = record;
    if (ok & 1 && !result && (record || !record_at)) return 1;
    if (order && *order) rt_call(c, DROP_TICKET, 1, (uint64_t)(uintptr_t)order), *order = 0;
    rt_log("things: the game does not make %s (%u)", name, result);
    return 0;
}
uint64_t coop_thing_make(Cpu *c, const char *name, const CoopSpot *s) {
    uint64_t record = 0;
    return ask_for(c, name, s, NULL, 0, NULL, &record) ? record : 0;
}
int coop_thing_order(Cpu *c, const char *name, const CoopSpot *s, const CoopSetting *with, int n, uint64_t *order) {
    return ask_for(c, name, s, with, n, order, NULL);
}
uint64_t coop_order_ready(Cpu *c, uint64_t *order) {
    enum { ASKED = 1, MAKING, MADE, FAILED };
    uint32_t state = *order ? coop_get32(*order) & 0xffff : 0;
    if (state == ASKED || state == MAKING || !*order) return 0;
    uint64_t actor = state == MADE ? rt_call(c, TAKE_MADE, 3, *order, (uint64_t)1, (uint64_t)0) : 0;
    if (state == FAILED) rt_call(c, DROP_TICKET, 1, (uint64_t)(uintptr_t)order);
    *order = 0;
    return actor ? actor : COOP_ORDER_FAILED;
}
void coop_order_drop(Cpu *c, uint64_t *order) {
    if (*order) rt_call(c, CALL_OFF, 2, (uint64_t)(uintptr_t)order, (uint64_t)0);
    *order = 0;
}
void coop_thing_mortal(uint64_t actor, int mortal) {
    enum { FLAGS = 0x2c, SPARED = 0x80 };
    uint64_t life = coop_actor_part(actor, COOP_PART_LIFE);
    uint16_t now, want;
    if (!life || !coop_get(life + FLAGS, &now, 2)) return;
    want = mortal ? now & ~SPARED : now | SPARED;
    if (want != now) coop_put(life + FLAGS, &want, 2);
}
int coop_thing_die(Cpu *c, uint64_t actor, int reason) {
    uint64_t life = coop_thing_live(actor) ? coop_actor_part(actor, COOP_PART_LIFE) : 0;
    return life ? (int)(rt_call(c, KILL, 4, life, (uint64_t)reason, (uint64_t)0, (uint64_t)0) & 1) : -1;
}
int coop_thing_remove(Cpu *c, uint64_t actor) {
    int state = coop_thing_state(actor);
    if (state < 0 || (state >= 7 && state <= 11) || coop_get32(actor + 0x28) & 0x20000) return 0;   // leaving, or asked already
    rt_call(c, UNMAKE_ACTOR, 2, actor, (uint64_t)0);
    return 1;
}
