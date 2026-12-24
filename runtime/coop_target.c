// Who this game's enemies go for: the nearest player, not only this game's own Link. 1.4.3.
//
// The game's enemies know one player, its Link, and many of their steps need the real player actor. So an enemy that goes for
// a friend keeps Link as its target and is told that he stands where the friend is. It learns of Link's place in five ways,
// all of them hooked in coop_hooks.c:
//   - its target records, whose places the game takes anew each frame: moved over to the friend after that;
//   - what its sensors pick up. Every actor has a "thing", a record of where it is and how it can be sensed. For Link's, the
//     enemy gets a copy that lies at the friend's place;
//   - nothing at all, when its sensors do not reach Link: the friend's copy is then offered to it, by the game's own steps;
//   - the place of an actor asked through a reference: answered for the references in the copies and in such an enemy's records;
//   - the point on a thing it looks at: moved over too.
// Its blows land on nobody here. Whether they hit the friend is decided in the friend's own game.
//
// Each game does this for the enemies it runs. Seat 0 is this game's Link and seat k is player k, except that player 0 (the
// host, seen by a guest) sits in this game's own seat, which is free. The last seat is the tests' stand-in.
//
// Memory. Actor: +0x10 its id, +0x2b4 its place, +0x228 its components; there +0x4b0 the targets: 18 records from +0x28, 0xe8
// bytes each: +0x18 the target's id, +0x20 its place and three points on it (12 bytes each), +0xe2 state (2 = has one). A
// thing is 0x268 bytes: +0x1c flags, +0x28 place, +0x34 speed, +0x200 the reference to its actor (whose id is at +0x10 there).
#include "coop_target.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "coop_player.h"
#include "host.h"
#include "platform/platform.h"

enum { SEATS = COOP_PLAYERS + 1, STAND_IN = COOP_PLAYERS, FOES = 64, RECORDS = 18, RECORD = 0xe8, REF_ID = 0x10 };
typedef struct {
    uint8_t a[0x1c];
    uint32_t flags;
    uint8_t b[8];
    float pos[3], speed[3];
    uint8_t c[0x1c0];
    uint8_t ref[0x68];   // of its actor
} Thing;
_Static_assert(offsetof(Thing, pos) == 0x28 && offsetof(Thing, ref) == 0x200 && sizeof(Thing) == 0x268, "the game's thing");
typedef struct { float p[4][3]; } Places;   // a target record's, at +0x20

// An enemy near Link. The network thread fills them in, the game's threads read them; one never moves, and `actor` is
// written last.
typedef struct {
    volatile uint64_t actor;       // 0: free
    uint64_t records;
    volatile int seat;             // who it goes for
    int nearer;                    // someone nearer, since `since`
    double since;
    int near_link;                 // met in this pass
    struct { Places game, ours; int moved; } record[RECORDS];
} Foe;
static Foe foes[FOES];
static volatile int nfoes;

static struct { volatile int here, copied; float pos[3]; } seats[SEATS];
static Thing copies[SEATS] __attribute__((aligned(16)));   // Link's thing at that player's place; the game may keep their address
static volatile int chased;          // some enemy goes for somebody else: else every hook lets the game be
static volatile uint32_t link_id;
static float link_pos[3];
static int my_id;
static float test_pos[3];
static int test_on;
static volatile uint32_t counts[4];
enum { MOVED, SHOWN, OFFERED, ASKED };

static int get(uint64_t a, void *out, size_t n) { return plat_mem_read(a, out, n); }
static uint64_t get_ptr(uint64_t a) {
    uint64_t v = 0;
    return get(a, &v, 8) && v >= 0x10000000ull && v < RT_ADDRESS_LIMIT && !(v & 7) ? v : 0;
}
static uint32_t word(uint64_t a) { return *(volatile uint32_t *)(uintptr_t)a; }
static void count(int what) { __atomic_add_fetch(&counts[what], 1, __ATOMIC_RELAXED); }

static float apart2(const float a[3], const float b[3]) {
    float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return x * x + y * y + z * z;
}

static uint64_t records_of(uint64_t actor) {
    uint64_t parts = get_ptr(actor + 0x228), targets = parts ? get_ptr(parts + 0x4b0) : 0;
    return targets ? targets + 0x28 : 0;
}

// ---- each present: where everyone is

// One of Link's components (they name him at +0x18) keeps his thing at +0x30.
static uint64_t find_thing(uint64_t link, uint32_t id) {
    uint64_t parts = get_ptr(link + 0x228), part[192];
    if (!parts || !get(parts, part, sizeof part)) return 0;
    for (size_t i = 0; i < sizeof part / sizeof *part; i++) {
        uint32_t of = 0;
        uint64_t thing = part[i] && get_ptr(part[i] + 0x18) == link ? get_ptr(part[i] + 0x30) : 0;
        if (thing && get(thing + offsetof(Thing, ref) + REF_ID, &of, 4) && of == id) return thing;
    }
    return 0;
}

// Link's thing now. It appears a little after he does, so it is looked for once a second until then.
static int link_thing(uint64_t link, uint32_t id, Thing *out) {
    static uint64_t at, look_at;
    uint32_t of = 0;
    for (int again = 0; again < 2; again++) {
        if (at && get(at, out, sizeof *out) && (memcpy(&of, out->ref + REF_ID, 4), of == id)) return 1;
        uint64_t now = plat_now_ms();
        if (again || now < look_at) break;
        look_at = now + 1000;
        at = find_thing(link, id);
    }
    return 0;
}

void coop_target_tick(uint64_t link, int me) {
    CoopTag tags[COOP_PLAYERS];
    int here[SEATS] = {0}, after = 0;
    if (me != my_id) {   // a new number: the seats are other players' now
        coop_target_off();
        for (int k = 1; k < SEATS; k++) seats[k].here = seats[k].copied = 0;
        my_id = me;
    }
    for (int i = coop_player_tags(tags, COOP_PLAYERS) - 1; i >= 0; i--) {
        int k = tags[i].id ? tags[i].id : me;
        // Not a friend who fell and waits for help: the enemies turn to whoever still stands.
        if (k < 1 || k >= COOP_PLAYERS || (tags[i].id && k == me) || !tags[i].same_map || tags[i].down) continue;
        memcpy(seats[k].pos, tags[i].feet, 12), here[k] = 1;
    }
    if (test_on) memcpy(seats[STAND_IN].pos, test_pos, 12), here[STAND_IN] = 1;
    uint32_t id = 0;
    int link_here = link && get(link + 0x10, &id, 4) && get(link + 0x2b4, link_pos, 12);
    for (int k = 1; k < SEATS; k++) seats[k].here = link_here && here[k];
    link_id = id;
    for (int i = 0; i < nfoes; i++)
        if (foes[i].actor) after |= 1 << foes[i].seat;
    after &= ~1;
    Thing thing;
    int have = after && link_here && link_thing(link, id, &thing);
    for (int k = 1; k < SEATS; k++) {
        int copy = have && seats[k].here && (after >> k & 1);
        if (copy) {
            memcpy(thing.pos, seats[k].pos, 12), memset(thing.speed, 0, 12);
            copies[k] = thing;
        }
        seats[k].copied = copy;
    }
    chased = have;
}

void coop_target_test(const float at[3]) { memcpy(test_pos, at, 12), test_on = 1; }

// ---- four times a second: who goes for whom

static float pass_link[3];
static double pass_t;

void coop_target_begin(const float link[3], double t) {
    memcpy(pass_link, link, 12), pass_t = t;
    for (int i = 0; i < nfoes; i++) foes[i].near_link = 0;
}

static Foe *foe_of(uint64_t actor) {
    int n = __atomic_load_n(&nfoes, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (foes[i].actor == actor) return &foes[i];
    return NULL;
}

static Foe *new_foe(uint64_t actor, uint64_t records) {
    Foe *f = foe_of(0);
    int more = !f;
    if (more && nfoes == FOES) return NULL;
    if (more) f = &foes[nfoes];
    memset(f, 0, sizeof *f);
    f->records = records;
    __atomic_store_n(&f->actor, actor, __ATOMIC_RELEASE);
    if (more) __atomic_store_n(&nfoes, nfoes + 1, __ATOMIC_RELEASE);
    return f;
}

// It changes over when another player has been a metre nearer for two seconds, at once when the one it was after is gone.
void coop_target_enemy(uint64_t actor, const char *name, const float pos[3]) {
    uint64_t records = records_of(actor);
    if (!records) return;
    Foe *f = foe_of(actor);
    if (!f && !(f = new_foe(actor, records))) return;
    f->near_link = 1, f->records = records;
    float dist[SEATS];
    int now = f->seat, best = 0;
    for (int k = 0; k < SEATS; k++) {
        dist[k] = !k ? sqrtf(apart2(pass_link, pos)) : seats[k].here ? sqrtf(apart2(seats[k].pos, pos)) : INFINITY;
        if (dist[k] < dist[best]) best = k;
    }
    if (dist[now] - dist[best] <= 1) best = now;
    if (best != f->nearer) f->nearer = best, f->since = pass_t;
    if (best == now || (isfinite(dist[now]) && pass_t - f->since < 2)) return;
    f->seat = best;
    rt_log("coop: target: %s %#llx goes for player %d, %.1f m away", name, (unsigned long long)actor,
           !best ? my_id : best == my_id ? 0 : best, dist[best]);
}

static void let_go(Foe *f) { f->seat = 0, f->actor = 0; }

void coop_target_end(void) {
    for (int i = 0; i < nfoes; i++)
        if (!foes[i].near_link) let_go(&foes[i]);
}

void coop_target_off(void) {
    for (int i = 0; i < nfoes; i++) let_go(&foes[i]);
}

// ---- the game's steps

static Foe *foe_with_record(uint64_t at) {   // at: anywhere in its records
    int n = __atomic_load_n(&nfoes, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (foes[i].actor && at - foes[i].records < RECORDS * RECORD) return &foes[i];
    return NULL;
}

// The game smooths some of these places from what they were, so it must find its own there, not the moved ones.
void coop_target_before_refresh(uint64_t record) {
    Foe *f = nfoes ? foe_with_record(record) : NULL;
    int i = f ? (int)((record - f->records) / RECORD) : 0;
    if (!f || !f->record[i].moved) return;
    Places *at = (Places *)(uintptr_t)(record + 0x20);
    for (int k = 0; k < 4; k++)   // but not over one that something else set since
        if (!memcmp(at->p[k], f->record[i].ours.p[k], 12)) memcpy(at->p[k], f->record[i].game.p[k], 12);
    f->record[i].moved = 0;
}

void coop_target_after_refresh(uint64_t record) {
    if (!chased || word(record + 0x18) != link_id) return;
    Foe *f = foe_with_record(record);
    int seat = f ? f->seat : 0, i = f ? (int)((record - f->records) / RECORD) : 0;
    if (!seat || !seats[seat].here) return;
    Places *at = (Places *)(uintptr_t)(record + 0x20), game = *at, ours;
    for (int k = 0; k < 4; k++)
        for (int axis = 0; axis < 3; axis++) ours.p[k][axis] = game.p[k][axis] - game.p[0][axis] + seats[seat].pos[axis];
    f->record[i].game = game, f->record[i].ours = ours, f->record[i].moved = 1;
    *at = ours;
    count(MOVED);
}

static int copied_seat(uint64_t enemy) {   // whose copy this enemy is shown, 0 none
    Foe *f = foe_of(enemy);
    int seat = f ? f->seat : 0;
    return seat && seats[seat].copied ? seat : 0;
}

uint64_t coop_target_perceived(uint64_t enemy, uint64_t thing) {
    int seat = chased && word(thing + offsetof(Thing, ref) + REF_ID) == link_id ? copied_seat(enemy) : 0;
    if (!seat) return thing;
    count(SHOWN);
    return (uint64_t)(uintptr_t)&copies[seat];
}

int coop_target_actor_pos(uint64_t ref, uint64_t out) {
    if (!chased || word(ref + REF_ID) != link_id) return 0;
    uint64_t in_copies = ref - (uint64_t)(uintptr_t)copies;
    int seat = 0;
    if (in_copies < sizeof copies) seat = in_copies % sizeof(Thing) == offsetof(Thing, ref) ? (int)(in_copies / sizeof(Thing)) : 0;
    else {
        Foe *f = foe_with_record(ref);
        if (f && out - f->records >= RECORDS * RECORD) seat = f->seat;   // into a record: a refresh, moved after it
    }
    if (!seat || !seats[seat].here) return 0;
    memcpy((void *)(uintptr_t)out, seats[seat].pos, 12);
    count(ASKED);
    return 1;
}

void coop_target_look(uint64_t thing, uint64_t out) {
    uint64_t in_copies = thing - (uint64_t)(uintptr_t)copies;
    int seat = (int)(in_copies / sizeof(Thing));
    if (!chased || in_copies >= sizeof copies || !seats[seat].here) return;
    float *point = (float *)(uintptr_t)out;   // it is on Link: the same point on the friend (not a number: none, and stays so)
    for (int axis = 0; axis < 3; axis++) point[axis] += seats[seat].pos[axis] - link_pos[axis];
}

// The end of main+0x45b930, x19 the enemy's senses (+1 leaves some things out, +8 the range squared, +0x14 where they are, +0x40
// how many sensors, +0xb0 the enemy), x20 the list of what they picked up. The game's steps for one thing: main+0x488258 works
// out how this enemy perceives it, main+0x484b14 (distance squared in s0) puts it into the list unless it is there.
void coop_target_sensed(Cpu *c) {
    uint64_t senses = c->x[19], list = c->x[20];
    int seat = chased && word(senses + 0x40) ? copied_seat(LD64(senses + 0xb0)) : 0;
    if (!seat) return;
    const Thing *thing = &copies[seat];
    const float *from = (const float *)(uintptr_t)(senses + 0x14);
    float range2 = *(const float *)(uintptr_t)(senses + 8);
    if (apart2(from, thing->pos) > range2 || (LD8(senses + 1) && (thing->flags & 1))) return;
    static __thread struct { uint64_t senses; float place[3][4], speed[4]; uint32_t kind; uint8_t kind2, rest[3]; } r;
    r.senses = senses, r.kind = 0, r.kind2 = 0;
#define AT(x) ((uint64_t)(uintptr_t)(x))
    if (!(rt_call(c, 0x7000488258ull, 5, AT(&r.senses), AT(r.place), AT(r.speed), AT(&r.kind), AT(thing)) & 1)) return;
    float dist2 = apart2(from, (float[3]){r.place[0][3], r.place[1][3], r.place[2][3]});
    if (dist2 > range2) return;
    uint32_t bits;
    memcpy(&bits, &dist2, 4);
    c->v[0] = bits;
    if (rt_call(c, 0x7000484b14ull, 6, list, senses, AT(thing), AT(r.place), AT(r.speed), AT(&r.kind)) & 1) count(OFFERED);
}

void coop_target_stats(uint64_t enemy, char *out, int cap) {
    uint64_t records = records_of(enemy);
    uint32_t id = 0;
    uint8_t state = 0;
    float p[3] = {0};
    if (records) get(records + 0x18, &id, 4), get(records + 0xe2, &state, 1), get(records + 0x20, p, 12);
    Foe *f = foe_of(enemy);
    snprintf(out, (size_t)cap, "target %s at %.1f %.1f %.1f, player %d (moved %u, shown %u, added %u, asked %u)",
             state != 2 ? "none" : id == link_id ? "Link" : "other", p[0], p[1], p[2], f ? f->seat : -1, counts[MOVED],
             counts[SHOWN], counts[OFFERED], counts[ASKED]);
}
