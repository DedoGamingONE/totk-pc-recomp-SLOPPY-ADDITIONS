// A bond is a joint between two parts' bodies, and where B is from A. The game whose player glues says so,
// "g + <key A> <body> <key B> <body> <B from A, 3x4> <player>", and the others put their B there and glue it with the game's own
// call; "g - <key A> <key B> <player>" undoes it. The gluer moves the whole build from then on. Whoever moves a build says its
// bonds again now and then, so one that was made before a player came is a build in their game too.
#include "coop_glue.h"

#include <stdio.h>
#include <string.h>

#include "coop_made.h"
#include "coop_math.h"
#include "coop_moves.h"
#include "coop_solo.h"
#include "host.h"

#define MAIN 0x7000000000ull
#define JOIN (MAIN + 0x1c05a98)        // (A's grip part, A's body number, B's body, &frame on A, &frame on B)
#define UNJOIN (MAIN + 0x1cf54d4)      // (actor + 0x378, joint, destroy, soft)
#define NTH_BODY (MAIN + 0x456d70)     // (physics object, number)
enum { JOINT_A = 0x100, JOINT_B = 0x108, JOINT_GLUE = 0xec };
enum { BONDS = 160, NOTES = 48, WAITING = 96 };
#define KEY_WAIT_S 3.0                 // a part just built gets its key from the next walk
#define PART_WAIT_S 30.0               // a part may still be loading here
#define AGAIN_S 10.0

typedef struct { uint64_t key[2]; int body[2]; float b[12]; } Bond;   // b: B from A
typedef struct { Bond is; uint64_t joint; double said; } Known;
typedef struct { uint64_t body[2], joint; float b[12]; double since; } Note;
typedef struct { Bond is; int from, undo, told; double since; } Asked;

static PlatMutex lock = PLAT_MUTEX_INIT;
static Note made[NOTES], undone[NOTES];   // since the last frame
static int made_n, undone_n;
static Asked asked_in[NOTES];
static int asked_in_n;
static Known known[BONDS];                // the game thread writes it, under the lock
static volatile int known_n;
static __thread Note making;              // body[0] 0: none
static __thread int ours;                 // the call is this file's own, not the player's
static __thread uint64_t ours_joint;    // the last one made

// a and b turn and move rigidly, 3x4 row by row: b as seen from a, and back.
static void from(const float a[12], const float b[12], float out[12]) {
    for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) {
        out[4 * i + j] = 0;
        for (int k = 0; k < 3; k++) out[4 * i + j] += a[4 * k + i] * (b[4 * k + j] - (j == 3 ? a[4 * k + 3] : 0));
    }
}
static void with(const float a[12], const float b[12], float out[12]) {
    for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) {
        out[4 * i + j] = j == 3 ? a[4 * i + 3] : 0;
        for (int k = 0; k < 3; k++) out[4 * i + j] += a[4 * i + k] * b[4 * k + j];
    }
}

// ---- the hooks

void coop_glue_frames(uint64_t body_a, uint64_t body_b, uint64_t frame_a, uint64_t frame_b) {
    making.body[0] = 0;
    if (!coop_world_role() || ours || !coop_object(body_a) || !coop_object(body_b) || !frame_a || !frame_b) return;
    from((const float *)(uintptr_t)frame_a, (const float *)(uintptr_t)frame_b, making.b);
    making.body[0] = body_a, making.body[1] = body_b;
}
static void note(Note *list, int *n, uint64_t a, uint64_t b, uint64_t joint, const float *at) {
    if (*n == NOTES) return;
    Note *t = &list[(*n)++];
    *t = (Note){.body = {a, b}, .joint = joint};
    if (at) memcpy(t->b, at, sizeof t->b);
}
void coop_glue_made(uint64_t joint) {
    ours_joint = joint;
    if (ours) return;
    if (!making.body[0] || !joint) return;
    plat_mutex_lock(&lock);
    note(made, &made_n, making.body[0], making.body[1], joint, making.b);
    plat_mutex_unlock(&lock);
    making.body[0] = 0;
}
static void going(uint64_t joint) { note(undone, &undone_n, coop_get64(joint + JOINT_A), coop_get64(joint + JOINT_B), joint, NULL); }
void coop_glue_unbond(uint64_t joint, int destroy) {
    if (!coop_world_role() || ours || !destroy || !coop_object(joint) || !(coop_get32(joint + JOINT_GLUE) & 0xff)) return;
    plat_mutex_lock(&lock);
    going(joint);
    plat_mutex_unlock(&lock);
}
void coop_glue_destroyed(uint64_t object) {   // very often, and nearly never a bond
    if (!known_n || ours || !object) return;
    plat_mutex_lock_shared(&lock);
    int is = 0;
    for (int i = 0; i < known_n; i++) is |= known[i].joint == object;
    plat_mutex_unlock_shared(&lock);
    if (!is) return;
    plat_mutex_lock(&lock);
    going(object);
    plat_mutex_unlock(&lock);
}

// ---- the lines

void coop_glue_line(const char *line) {
    Asked a = {.undo = line[1] == ' ' && line[2] == '-', .since = (double)plat_now_ns() / 1e9};
    unsigned long long k[2];
    float *b = a.is.b;
    int ok = a.undo ? sscanf(line, "g - %llx %llx %d", &k[0], &k[1], &a.from) == 3
                    : sscanf(line, "g + %llx %d %llx %d %f %f %f %f %f %f %f %f %f %f %f %f %d", &k[0], &a.is.body[0], &k[1], &a.is.body[1], &b[0], &b[1],
                             &b[2], &b[3], &b[4], &b[5], &b[6], &b[7], &b[8], &b[9], &b[10], &b[11], &a.from) == 17;
    if (!ok || a.from == coop_self()) return;
    a.is.key[0] = k[0], a.is.key[1] = k[1];
    plat_mutex_lock(&lock);
    if (asked_in_n < NOTES) asked_in[asked_in_n++] = a;
    plat_mutex_unlock(&lock);
}
static void say(const Bond *b) {
    char line[400];
    int n = snprintf(line, sizeof line, "g + %llx %d %llx %d", (unsigned long long)b->key[0], b->body[0], (unsigned long long)b->key[1], b->body[1]);
    for (int i = 0; i < 12; i++) n += snprintf(line + n, sizeof line - (size_t)n, " %.5f", b->b[i]);
    snprintf(line + n, sizeof line - (size_t)n, " %d\n", coop_self());
    coop_say(line);
}

// ---- which part, which bond

typedef struct { uint64_t body, actor; } Search;
static int has_body(uint64_t actor, const char *name, void *ctx) {
    (void)name;
    Search *s = ctx;
    return coop_body(actor) == s->body ? (s->actor = actor, 1) : 0;
}
static uint64_t part_of(uint64_t body) {
    uint64_t owner = coop_get64(body + 0x110), a = coop_object(owner) ? coop_get64(owner + 0x18) : 0;
    if (coop_object(a) && coop_body(a) == body) return a;
    Search s = {body, 0};
    coop_actor_each(has_body, &s);
    return s.actor;
}
static int number_of(uint64_t body) { uint32_t f = coop_get32(body + 0x1e8); return f & 2 ? 0 : f & 4 ? 1 : f & 8 ? 2 : 0; }

static void known_put(const Bond *b, uint64_t joint, double now) {
    int i = 0;
    if (!joint) return;
    plat_mutex_lock(&lock);
    while (i < known_n && known[i].joint != joint) i++;
    if (i == BONDS) memmove(known, known + 1, sizeof known[0] * (BONDS - 1)), i--;   // the oldest is forgotten
    else if (i == known_n) known_n++;
    known[i] = (Known){*b, joint, now};
    plat_mutex_unlock(&lock);
}
static void known_drop(int i) {
    plat_mutex_lock(&lock);
    known[i] = known[known_n - 1], known_n--;
    plat_mutex_unlock(&lock);
}
static int pair(const Bond *a, const Bond *b) {
    return (a->key[0] == b->key[0] && a->key[1] == b->key[1]) || (a->key[0] == b->key[1] && a->key[1] == b->key[0]);
}
static int stands(const Known *k, uint64_t a, uint64_t b) {   // the joint is still that one, not another at its address
    uint64_t at[2] = {coop_get64(k->joint + JOINT_A), coop_get64(k->joint + JOINT_B)}, is[2] = {coop_body(a), coop_body(b)};
    return is[0] && is[1] && ((at[0] == is[0] && at[1] == is[1]) || (at[0] == is[1] && at[1] == is[0]));
}

typedef struct { uint64_t build, part; int ours, n; double now; } Turn;
static int turn(uint64_t actor, const char *name, void *ctx) {
    (void)name;
    Turn *t = ctx;
    if (actor != t->part && (!t->build || coop_actor_build(actor) != t->build)) return 0;
    uint64_t key = coop_key(actor);
    if (!key) return 0;
    if (t->ours) coop_moves_take(key, actor, t->now);
    else coop_moves_give(key);
    t->n++;
    return 0;
}
int coop_build_turn(uint64_t part, int ours_now, double now) {
    Turn t = {coop_actor_build(part), part, ours_now, 0, now};
    if (t.build) coop_actor_each(turn, &t);
    else turn(part, "", &t);
    return t.n;
}

// ---- the game thread

static int glued(Note *n, double now) {   // 0: it waits for a key
    uint64_t part[2];
    char name[2][48] = {"?", "?"};
    Bond b;
    if (!n->since) n->since = now;
    for (int i = 0; i < 2; i++) {
        if ((part[i] = part_of(n->body[i]))) coop_actor_name(part[i], name[i]);
        b.key[i] = part[i] ? coop_key(part[i]) : 0, b.body[i] = number_of(n->body[i]);
        if (part[i] && !b.key[i]) coop_made_see(part[i], name[i], now), b.key[i] = coop_key(part[i]);
    }
    memcpy(b.b, n->b, sizeof b.b);
    if (!b.key[0] || !b.key[1]) {
        if (part[0] && part[1] && now - n->since < KEY_WAIT_S) return 0;
        rt_log("glue: %s and %s: only here, %s has no key", name[0], name[1], name[b.key[0] != 0]);
        return 1;
    }
    for (int i = 0; i < 2; i++)
        if (coop_solo_thing(name[i]) || coop_solo_actor(part[i], "(glued)")) { coop_solo_keep(b.key[0]), coop_solo_keep(b.key[1]); return 1; }
    say(&b);
    int parts = coop_build_turn(part[0], 1, now);
    if (coop_actor_build(part[1]) != coop_actor_build(part[0]) || !coop_actor_build(part[0])) parts += coop_build_turn(part[1], 1, now);
    known_put(&b, n->joint, now);
    rt_log("glue: %s and %s: to the others, %d parts ours", name[0], name[1], parts);
    return 1;
}
static void ungluing(const Note *n) {
    static uint64_t lately[16];   // the game says one twice, by two ways
    static int next;
    Bond b = {0};
    for (int i = 0; i < 16; i++) if (lately[i] == n->joint) return;
    lately[next] = n->joint, next = (next + 1) % 16;
    for (int i = 0; i < known_n; i++) if (known[i].joint == n->joint) { b = known[i].is; known_drop(i); break; }
    for (int i = 0; i < 2 && !b.key[1]; i++) {   // from before this session
        uint64_t part = part_of(n->body[i]);
        if (!(b.key[i] = part ? coop_key(part) : 0)) return;
    }
    if (!b.key[1]) return;
    char line[96];
    snprintf(line, sizeof line, "g - %llx %llx %d\n", (unsigned long long)b.key[0], (unsigned long long)b.key[1], coop_self());
    coop_say(line);
    rt_log("glue: %016llx and %016llx apart here: to the others", (unsigned long long)b.key[0], (unsigned long long)b.key[1]);
}

static void part(Cpu *c, uint64_t joint, uint64_t actor) { rt_call(c, UNJOIN, 4, actor + 0x378, joint, (uint64_t)1, (uint64_t)0); }
void coop_glue_part(Cpu *c, uint64_t joint) {
    uint64_t actor = part_of(coop_get64(joint + JOINT_A));
    if (actor) coop_glue_unbond(joint, 1), part(c, joint, actor);   // the hook stands at the player's own calls
}
static int unglue(Cpu *c, Asked *q) {   // 0: later
    // Ultrahand keeps its own list of the joints of what it holds, and is not told of one taken from under it.
    if (coop_moves_held(q->is.key[0]) || coop_moves_held(q->is.key[1])) return 0;
    uint64_t a = coop_key_actor(q->is.key[0]), b = coop_key_actor(q->is.key[1]);
    for (int i = 0; i < known_n; i++) {
        if (!pair(&known[i].is, &q->is)) continue;
        uint64_t joint = known[i].joint;
        if (a && b && stands(&known[i], a, b)) {
            uint64_t of = coop_get64(joint + JOINT_A) == coop_body(a) ? a : b;
            ours = 1;
            part(c, joint, of);
            ours = 0;
            rt_log("glue: player %d took %016llx and %016llx apart", q->from, (unsigned long long)q->is.key[0], (unsigned long long)q->is.key[1]);
        }
        known_drop(i--);
    }
    return 1;
}
static uint64_t inner(uint64_t a, int part, int at) { uint64_t t = coop_get64(a + 0x228), p = coop_object(t) ? coop_get64(t + (uint64_t)part) : 0; return at < 0 || !coop_object(p) ? p : coop_get64(p + (uint64_t)at); }

uint64_t coop_glue_join(Cpu *c, uint64_t a, int body_a, uint64_t b, int body_b, const float b_from_a[12], int as_player) {
    static float frame[2][12];
    uint64_t grip = inner(a, 0x480, -1), pa = inner(a, 0x50, 0x20), pb = inner(b, 0x50, 0x20);
    if (!grip || !coop_object(pa) || !coop_object(pb) || !coop_get64(pa + 0xd8) || !inner(a, 0x288, -1)) return 0;   // not up yet
    uint64_t on_a = rt_call(c, NTH_BODY, 2, pa, (uint64_t)body_a), on_b = rt_call(c, NTH_BODY, 2, pb, (uint64_t)body_b);
    float at[12], to[12], turned[9];
    CoopSpot s;
    if (!on_a || !on_b || !coop_get(on_a + 0x98, at, sizeof at)) return 0;
    with(at, b_from_a, to);
    for (int i = 0; i < 3; i++) s.p[i] = to[4 * i + 3], memcpy(turned + 3 * i, to + 4 * i, 12);
    if (!quat_from_matrix(turned, s.q)) return 0;
    coop_thing_put(c, b, &s);
    memset(frame, 0, sizeof frame), frame[0][0] = frame[0][5] = frame[0][10] = 1;
    memcpy(frame[1], b_from_a, sizeof frame[1]);
    if (as_player) coop_glue_frames(on_a, on_b, (uint64_t)(uintptr_t)frame[0], (uint64_t)(uintptr_t)frame[1]);   // the hook stands before Ultrahand's call
    ours = !as_player, ours_joint = 0;
    rt_call(c, JOIN, 5, grip, (uint64_t)body_a, on_b, (uint64_t)(uintptr_t)frame[0], (uint64_t)(uintptr_t)frame[1]);
    ours = 0;
    if (!coop_object(ours_joint)) return 0;
    static const int marks[] = {JOINT_GLUE, 0xef, 0xf1};   // as Ultrahand marks its own: glue, that can be shaken off
    mem_thaw(ours_joint + JOINT_GLUE, 8);
    for (int i = 0; i < 3; i++) *(volatile uint8_t *)(uintptr_t)(ours_joint + (uint64_t)marks[i]) = 1;
    return ours_joint;
}
static int glue(Cpu *c, Asked *q, double now) {   // 0: later
    uint64_t a = coop_key_actor(q->is.key[0]), b = coop_key_actor(q->is.key[1]);
    int late = now - q->since > PART_WAIT_S;
    if (!coop_thing_live(a) || !coop_thing_live(b)) return late;
    if (coop_solo_actor(a, "(glued elsewhere)") || coop_solo_actor(b, "(glued elsewhere)")) return 1;
    uint64_t build = coop_actor_build(a);
    if (build && build == coop_actor_build(b)) return 1;
    if (coop_moves_held(q->is.key[0]) || coop_moves_held(q->is.key[1])) return late;
    uint64_t joint = coop_glue_join(c, a, q->is.body[0], b, q->is.body[1], q->is.b, 0);
    if (!joint) return late;
    coop_build_turn(a, 0, now);
    known_put(&q->is, joint, now);
    rt_log("glue: player %d's %016llx and %016llx: glued here", q->from, (unsigned long long)q->is.key[0], (unsigned long long)q->is.key[1]);
    return 1;
}
// One bond a frame at most: of the builds this game moves, for whoever has the parts but not the build.
static void again(double now) {
    static int next;
    if (!known_n) return;
    next %= known_n;
    Known *k = &known[next++];
    if (now - k->said < AGAIN_S) return;
    k->said = now;
    uint64_t a = coop_key_actor(k->is.key[0]), b = coop_key_actor(k->is.key[1]);
    if (!a || !b || !stands(k, a, b)) { known_drop(--next); return; }
    if (coop_moves_mine(k->is.key[0]) && coop_moves_mine(k->is.key[1])) say(&k->is);
}

void coop_glue_tick(Cpu *c, double now) {
    static Note here[2 * NOTES], apart[NOTES];
    static Asked asked[WAITING];
    static int here_n, asked_n;
    int apart_n;
    plat_mutex_lock(&lock);
    for (int i = 0; i < made_n && here_n < 2 * NOTES; i++) here[here_n++] = made[i];
    apart_n = undone_n, memcpy(apart, undone, sizeof apart[0] * (size_t)apart_n);
    made_n = undone_n = 0;
    for (int i = 0; i < asked_in_n; i++) {
        int keep = 0;   // the newest word about two parts counts
        for (int k = 0; k < asked_n; k++) if (!pair(&asked[k].is, &asked_in[i].is)) asked[keep++] = asked[k];
        asked_n = keep;
        if (asked_n < WAITING) asked[asked_n++] = asked_in[i];
    }
    asked_in_n = 0;
    plat_mutex_unlock(&lock);
    int kept = 0;
    for (int i = 0; i < here_n; i++) if (!glued(&here[i], now)) here[kept++] = here[i];
    here_n = kept;
    for (int i = 0; i < apart_n; i++) ungluing(&apart[i]);
    kept = 0;
    for (int i = 0; i < asked_n; i++) if (!(asked[i].undo ? unglue(c, &asked[i]) : glue(c, &asked[i], now))) asked[kept++] = asked[i];
    asked_n = kept;
    again(now);
}
