// Blows on this game's Link that do not come from an enemy of the game: a friend's weapon in a duel, a friend's arrow.
//
// They go through the game's own damage, so Link flinches, falls and loses hearts as with any hit. The game's damage step
// (main+0x2f9910, any actor, worker threads) first collects what touched the actor in a list and then hands that to
// main+0x315dd4. In between (patch set hithook, coop_hooks.c host_hit) a hit is added for Link.
//
// The list: x0 +0x78, +0x228, +0x428, +0x50, each a pointer; there +8 how many hits fit, +0x10 the hits, +0x18 how many.
//
// Duels (TOTK_COOP_DUEL=1): every player's game decides about its own Link, so one who has it off cannot be hurt. A friend's
// attack counts once (none from a team mate: coop_player.h), from 150 ms after its animation starts, when what their figure
// holds touches Link, or when they stand right before him; a shield held towards them stops it; armour does not count, or a blow between two well-dressed players would be nothing. Nobody dies: the last blow or arrow leaves a quarter heart, and a moment later all hearts are back.
//
// TOTK_HIT_TEST=<s>[,<s>...]: a blow from the front at those times.
#include "coop_strike.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_actors.h"
#include "coop_figures.h"
#include "coop_game.h"
#include "coop_hooked.h"
#include "coop_player.h"
#include "cpu.h"

typedef struct {   // a hit, with the values an enemy's has
    uint64_t unknown0;
    uint8_t kind[4];
    float towards[3];           // the attacker, from Link
    uint32_t unknown1[4], unknown2, unknown3, group, unknown4;
    uint32_t attack[2];         // a number for each attack, and 2
    float point[3], velocity[3];
    uint32_t unknown5[12];
    int32_t none, one;          // +0x88
    uint8_t type, intensity, unknown6, knock, unknown7[2];
    uint16_t elements;
    uint32_t body[2];           // another number, and 2
    int32_t power;
    float factor, impulse;
    uint32_t unknown8;
    float from[3], unset[58];
    uint32_t unknown9[3];
    uint64_t attributes;
    uint64_t unknown10;
} Hit;
_Static_assert(sizeof(Hit) == 0x1c0 && offsetof(Hit, towards) == 0xc && offsetof(Hit, group) == 0x30 && offsetof(Hit, attack) == 0x38 && offsetof(Hit, velocity) == 0x4c &&
               offsetof(Hit, none) == 0x88 && offsetof(Hit, elements) == 0x96 && offsetof(Hit, power) == 0xa0 && offsetof(Hit, from) == 0xb0 &&
               offsetof(Hit, unset) == 0xbc && offsetof(Hit, attributes) == 0x1b0, "the game's hit");
enum { WAITING = 4, FIRST_NUMBER = 0x4000 };   // the game's own attack numbers are small

static int on;
static PlatMutex lock = PLAT_MUTEX_INIT;
static CoopHit waiting[WAITING];
static int waiting_n;
static int fixed_blow;                   // what it has to take
static uint64_t spared_until, heal_at;   // the game's damage step has a friend's blow; when all hearts come back, 0 never
enum { SPARED_MS = 200, HEAL_MS = 1200 };

int coop_strike_as(const CoopHit *hit) {
    if (!on) return 0;
    plat_mutex_lock(&lock);
    if (waiting_n < WAITING) waiting[waiting_n++] = *hit;
    plat_mutex_unlock(&lock);
    return 1;
}
static int sword(const float from[3], int quarters, int spare) {
    CoopHit h = {.factor = 1, .type = 1, .intensity = 2, .knock = 1, .power = quarters, .attr = 0x0100000000000001ull, .spare = spare, .fixed = spare};
    memcpy(h.from, from, sizeof h.from);
    return quarters >= 0 && coop_strike_as(&h);
}
int coop_strike(const float from[3], int quarters) { return sword(from, quarters, 0); }
int coop_strike_damage(int quarters) {
    int fixed = __atomic_exchange_n(&fixed_blow, 0, __ATOMIC_ACQ_REL);
    return quarters < fixed && plat_now_ms() < __atomic_load_n(&spared_until, __ATOMIC_ACQUIRE) ? fixed : quarters;
}
int coop_strike_spares(void) {
    uint64_t now = plat_now_ms();
    if (now >= __atomic_load_n(&spared_until, __ATOMIC_ACQUIRE)) return 0;
    __atomic_store_n(&heal_at, now + HEAL_MS, __ATOMIC_RELEASE);
    return 1;
}

static void fill(Hit *r, const CoopHit *h, const float link[3]) {
    static uint32_t number = FIRST_NUMBER;
    float x = h->from[0] - link[0], z = h->from[2] - link[2], far = hypotf(x, z);
    if (far > 1e-3f) x /= far, z /= far; else x = 0, z = 1;
    memcpy(r->kind, (const uint8_t[4]){7, 0xff}, sizeof r->kind);
    memcpy(r->towards, (const float[3]){x, 0, z}, sizeof r->towards);
    r->unknown2 = 0x16, r->group = 0x82000000u;
    r->attack[0] = number++, r->attack[1] = 2, r->body[0] = number++, r->body[1] = 2;
    memcpy(r->point, (const float[3]){link[0] + 0.3f * x, link[1] + 0.9f, link[2] + 0.3f * z}, sizeof r->point);
    memcpy(r->velocity, h->vel, sizeof r->velocity);
    r->none = -1, r->one = 1;
    r->type = (uint8_t)h->type, r->intensity = (uint8_t)h->intensity, r->unknown6 = 0, r->knock = (uint8_t)h->knock;
    r->elements = (uint16_t)h->elem;
    r->power = h->power, r->factor = h->factor, r->impulse = h->impulse, r->unknown8 = 0xc;
    memcpy(r->from, h->from, sizeof r->from);
    for (int i = 0; i < 58; i++) r->unset[i] = -1;
    r->attributes = h->attr;
}

static void test(void) {
    static const char *next;
    static int begun;
    if (!begun++) next = cfg_get("TOTK_HIT_TEST");
    if (!next || !*next || (double)frame_step_world_us() / 1e6 < atof(next)) return;
    next = strchr(next, ',');
    if (next) next++;
    float me[3], yaw;
    if (game_player_pose(me, &yaw)) coop_strike((const float[3]){me[0] + 1.5f * sinf(yaw), me[1], me[2] + 1.5f * cosf(yaw)}, 2);
}

void coop_strike_step(Cpu *c) {
    if (!c->x[19] || c->x[19] != game_player_actor()) return;
    test();
    if (!__atomic_load_n(&waiting_n, __ATOMIC_RELAXED)) return;
    uint64_t list = c->x[0];
    static const uint16_t way[] = {0x78, 0x228, 0x428, 0x50};
    for (int i = 0; i < 4 && list; i++) list = coop_get64(list + way[i]);
    struct { uint32_t fit, unknown; uint64_t hits; uint32_t n; } at;
    float link[3];
    if (!list || !coop_get(list + 8, &at, sizeof at) || !at.hits || at.fit > 64 || !game_player_pos(link)) return;
    plat_mutex_lock(&lock);
    int took = 0;
    for (; took < waiting_n && at.n < at.fit; took++) {
        fill((Hit *)(uintptr_t)at.hits + at.n++, &waiting[took], link);
        if (waiting[took].fixed) __atomic_store_n(&fixed_blow, waiting[took].power, __ATOMIC_RELEASE);
        if (waiting[took].spare) __atomic_store_n(&spared_until, plat_now_ms() + SPARED_MS, __ATOMIC_RELEASE);
    }
    waiting_n -= took;   // no room for the others: next time
    memmove(waiting, waiting + took, sizeof *waiting * (size_t)waiting_n);
    plat_mutex_unlock(&lock);
    if (took) *(volatile uint32_t *)(uintptr_t)(list + 0x18) = at.n;
}

void coop_strike_start(void) {
    const char *coop = cfg_get("TOTK_COOP"), *t = cfg_get("TOTK_HIT_TEST");
    if (!(coop && *coop) && !(t && *t)) return;
    int set = rt_patch_set("hithook");
    if (set >= 0) rt_patch_switch(set, 1), on = 1;
}

// ---- duels

// What an attack does by the kind of weapon, which its animation begins with: Spear_Attack_S1, Lsword_Blunt_Attack_Ninja.
// close: so near it always strikes. blade, thick: the capsule the game itself gives a player's weapon of that kind, from the
// hand along it; one with something fused on goes as far as that thing does.
typedef struct { const char *start; int quarters; float close, blade, thick; } Weapon;
static const Weapon weapons[] = {{"Lsword", 6, 2.4f, 2.2f, 0.3f}, {"Spear", 4, 2.8f, 4.43f, 0.2f}, {"Sword", 4, 1.9f, 1.5f, 0.15f}};
enum { WINDUP_MS = 150, BLADE_STEPS = 4 };
#define FUSED 0.6f       // how far a fused thing that is no weapon goes on from where it is fixed
#define BODY 0.45f       // Link's half width, and a little for what the connection takes
#define BODY_FEET 0.3f   // the line up his middle, from and to
#define BODY_HEAD 1.4f
#define FARTHEST 8.0f
#define HEIGHT 2.0f
#define FACING 0.34f   // cosine of the angle a blow may be off: 70 degrees
#define GUARDED 0.17f  // and of the one a shield covers: 80

static const Weapon *weapon_kind(const char *name) {
    for (size_t i = 0; i < sizeof weapons / sizeof *weapons; i++) if (!strncmp(name, weapons[i].start, strlen(weapons[i].start))) return &weapons[i];
    return NULL;
}
static const Weapon *weapon_of(const char *anim) { return strstr(anim, "_Attack") && !strstr(anim, "_Tired") ? weapon_kind(anim) : NULL; }
static int damage_of(const Weapon *w, const char *anim) {
    return strstr(anim, "Charge") ? w->quarters * 2 : strstr(anim, "Jump") || strstr(anim, "Fall") ? w->quarters * 3 / 2 : w->quarters;
}
static int shield_up(void) {
    char layer[3][64];
    int n = game_player_anim_layers(layer, 3);
    while (n-- > 0) if (strstr(layer[n], "_Guard")) return 1;
    return 0;
}

// How far two lines come together, squared: from a to b, and straight up from foot by tall.
static float lines_apart(const float a[3], const float b[3], const float foot[3], float tall) {
    float best = 1e9f;
    for (int i = 0; i <= 16; i++) {   // along the blade: exact enough at a quarter metre apart
        float u = (float)i / 16, p[3];
        for (int k = 0; k < 3; k++) p[k] = a[k] + (b[k] - a[k]) * u - foot[k];
        float up = p[1] < 0 ? p[1] : p[1] > tall ? p[1] - tall : 0, d = p[0] * p[0] + p[2] * p[2] + up * up;
        if (d < best) best = d;
    }
    return best;
}
// What the figure of that player holds, from the hand to its end. 0: nothing yet.
typedef struct { float hand[3], end[3]; } Blade;
static int blade_of(int id, const Weapon *w, Blade *b) {
    uint64_t held = coop_worn(coop_figure_of(id), 0), fused = coop_fused_to(held);
    float turn[9], on[3], length = w->blade;
    if (!held || !coop_actor_place(held, b->hand) || !coop_actor_turn(held, turn)) return 0;
    if (fused && coop_actor_place(fused, on)) {
        char name[48];
        const Weapon *also = coop_actor_name(fused, name) && !strncmp(name, "Weapon_", 7) ? weapon_kind(name + 7) : NULL;
        float far = sqrtf((on[0] - b->hand[0]) * (on[0] - b->hand[0]) + (on[1] - b->hand[1]) * (on[1] - b->hand[1]) + (on[2] - b->hand[2]) * (on[2] - b->hand[2]));
        far += also ? also->blade : FUSED;
        if (far > length && far < FARTHEST) length = far;
    }
    for (int k = 0; k < 3; k++) b->end[k] = b->hand[k] + length * turn[3 * k + 2];
    return isfinite(b->end[0] + b->end[1] + b->end[2]);
}
// How near the middle of Link's body it came on its way from where it was to where it is.
static float passes(const Blade *was, const Blade *is, const float link[3]) {
    float foot[3] = {link[0], link[1] + BODY_FEET, link[2]}, best = 1e9f;
    for (int i = 1; i <= BLADE_STEPS; i++) {
        Blade at;
        for (int k = 0; k < 3; k++) {
            float u = (float)i / BLADE_STEPS;
            at.hand[k] = was->hand[k] + (is->hand[k] - was->hand[k]) * u, at.end[k] = was->end[k] + (is->end[k] - was->end[k]) * u;
        }
        best = fminf(best, lines_apart(at.hand, at.end, foot, BODY_HEAD - BODY_FEET));
    }
    return sqrtf(best);
}

static int guarded(const float from[3], const float link[3], float yaw) {   // does he hold a shield towards it?
    float x = link[0] - from[0], z = link[2] - from[2], far = hypotf(x, z);
    return far >= 0.1f && isfinite(yaw) && -(x * sinf(yaw) + z * cosf(yaw)) / far > GUARDED && shield_up();
}
// Does someone there, turned like that, stand right before Link?
static int faces(const float pos[3], const float q[4], float reach, const float link[3]) {
    float x = link[0] - pos[0], z = link[2] - pos[2], far = hypotf(x, z);
    if (far > reach || fabsf(link[1] - pos[1]) > HEIGHT) return 0;
    if (far < 0.1f) return 1;
    float ahead_x = 2 * (q[0] * q[2] + q[3] * q[1]), ahead_z = 1 - 2 * (q[0] * q[0] + q[1] * q[1]), flat = hypotf(ahead_x, ahead_z);
    return flat >= 1e-3f && (far <= 0.3f || (ahead_x * x + ahead_z * z) / (flat * far) >= FACING);
}

void coop_duel_tick(int me) {
    static struct { char anim[64]; float frame; uint64_t began; int done, held; Blade blade; float near, far; } attack[COOP_PLAYERS];
    uint64_t now = plat_now_ms(), heal = __atomic_load_n(&heal_at, __ATOMIC_ACQUIRE);
    int life = 0, most = 0;
    if (heal && now >= heal) {
        __atomic_store_n(&heal_at, 0, __ATOMIC_RELEASE);
        if (game_player_life(&life, &most) && most > 0) game_player_life_set(most), rt_log("coop: duel: lost, and all hearts are back");
    }
    if (!cfg_bool("TOTK_COOP_DUEL") || coop_down_token()) return;
    float link[3], yaw;
    if (!game_player_pose(link, &yaw)) return;
    for (int id = 0; id < COOP_PLAYERS; id++) {
        char name[COOP_NAME], anim[64];
        float pos[3], rot[4], frame;
        const Weapon *w = id != me && coop_player_peer(id, name, pos, rot, anim, &frame) ? weapon_of(anim) : NULL;
        int next = !w || strcmp(attack[id].anim, anim) || frame + 1 < attack[id].frame;
        static int told;
        if (next && *attack[id].anim && !attack[id].done && attack[id].far < FARTHEST && told < 60)
            told++, rt_log("coop: duel: player %d's %s missed us: from %.1f m, past us by %.1f m", id, attack[id].anim, attack[id].far, attack[id].near);
        if (!w) { *attack[id].anim = 0, attack[id].held = 0; continue; }
        if (next) attack[id].near = attack[id].far = 1e9f, memcpy(attack[id].anim, anim, sizeof anim), attack[id].began = now, attack[id].done = 0;
        attack[id].frame = frame;
        Blade was = attack[id].blade, is;
        int held = blade_of(id, w, &is), swept = held && attack[id].held;
        attack[id].held = held;
        if (held) attack[id].blade = is;
        if (attack[id].done || now - attack[id].began < WINDUP_MS) continue;
        int close = faces(pos, rot, w->close, link);
        float near = held ? passes(swept ? &was : &is, &is, link) : 1e9f;
        attack[id].near = fminf(attack[id].near, near), attack[id].far = fminf(attack[id].far, hypotf(link[0] - pos[0], link[2] - pos[2]));
        if (!close && near >= w->thick + BODY) continue;
        attack[id].done = 1;
        int blocked = guarded(pos, link, yaw);
        if (coop_team_mate(id)) { rt_log("coop: duel: %s is a team mate: no harm", name); continue; }
        if (blocked) rt_log("coop: duel: our shield stopped %s's %s", name, anim);
        if (blocked || !game_player_life(&life, &most)) continue;
        int hurt = damage_of(w, anim);
        if (sword(pos, hurt, 1)) rt_log("coop: duel: %s hit us with %s: %d of %d quarters, from %.1f m, %s; what they hold is %.1f m long", name, anim, hurt, life, hypotf(link[0] - pos[0], link[2] - pos[2]),
                                       close ? "close" : "by its reach", held ? sqrtf((is.end[0] - is.hand[0]) * (is.end[0] - is.hand[0]) + (is.end[1] - is.hand[1]) * (is.end[1] - is.hand[1]) + (is.end[2] - is.hand[2]) * (is.end[2] - is.hand[2])) : 0);
    }
}
