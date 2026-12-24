// The game's live actors: 1.4.3. [[main+0x3ad7450]+0xf0]+0x170 begins a ring of them, linked at 0x188 of each.
#include "coop_actors.h"

#include <string.h>

#include "coop_game.h"
#include "host.h"
#include "platform/platform.h"

#define ACTOR_MANAGER 0x7003ad7450ull
enum { RING_AT = 0x188, NAME_AT = 0x218, ACTOR_PLACE = 0x2b4, PARTS_AT = 0x228, STATE_AT = 0x24, MOST = 20000 };

double coop_now(void) { return (double)frame_step_world_us() / 1e6; }
void coop_put(uint64_t at, const void *v, size_t n) {
    mem_thaw(at, n);   // quiet memory is write-protected (host.h)
    memcpy((void *)(uintptr_t)at, v, n);
}

int coop_actor_name(uint64_t actor, char out[48]) {
    uint64_t text = coop_object(actor) ? coop_get64(actor + NAME_AT) : 0;
    *out = 0;
    if (!text || text >= 1ull << 39 || !coop_get(text, out, 47)) return *out = 0;
    out[47] = 0;
    int n = 0;
    while (out[n] > ' ' && out[n] <= '~') n++;
    return !out[n] && n >= 3 ? 1 : (*out = 0);
}

uint64_t coop_actor_each(int (*fn)(uint64_t actor, const char *name, void *ctx), void *ctx) {
    uint64_t first = coop_get64(coop_get64(coop_get64(ACTOR_MANAGER) + 0xf0) + 0x170), at = first;
    char name[48];
    for (int n = 0; n < MOST && coop_object(at); n++) {
        uint64_t actor = at - RING_AT;
        if (coop_actor_name(actor, name) && fn(actor, name, ctx)) return actor;
        if ((at = coop_get64(at)) == first) break;
    }
    return 0;
}

typedef struct { const char *name; size_t n; float at[3], best; uint64_t actor; } Near;
static int is_near(uint64_t actor, const char *name, void *ctx) {
    Near *f = ctx;
    float p[3];
    if (strncmp(name, f->name, f->n) || !coop_actor_place(actor, p)) return 0;
    float x = p[0] - f->at[0], y = p[1] - f->at[1], z = p[2] - f->at[2], d = x * x + y * y + z * z;
    if (d < f->best) f->best = d, f->actor = actor;
    return 0;
}
uint64_t coop_actor_near(const char *name, int whole, float metres) {
    Near f = {.name = name, .n = strlen(name) + (whole != 0), .best = metres * metres};
    if (coop_actor_place(game_player_actor(), f.at)) coop_actor_each(is_near, &f);
    return f.actor;
}

int coop_actor_place(uint64_t actor, float pos[3]) { return coop_object(actor) && coop_get(actor + ACTOR_PLACE, pos, 12); }
int coop_actor_turn(uint64_t actor, float turn[9]) { return coop_object(actor) && coop_get(actor + ACTOR_PLACE + 12, turn, 36); }
void coop_actor_write(uint64_t actor, const float pos[3], const float turn[9]) {
    coop_put(actor + ACTOR_PLACE, pos, 12), coop_put(actor + ACTOR_PLACE + 12, turn, 36);
}

uint64_t coop_actor_part(uint64_t actor, int which) {
    uint64_t parts = coop_object(actor) ? coop_get64(actor + PARTS_AT) : 0, p = coop_object(parts) ? coop_get64(parts + (uint64_t)which) : 0;
    return coop_object(p) ? p : 0;
}

// What it is glued into: the set its grip part names.
uint64_t coop_actor_build(uint64_t actor) { return coop_get64(coop_actor_part(actor, COOP_PART_GRIP) + 0x28); }

// The game never trusts an actor's address: it keeps where the actor's data are and its number, and asks whether both still agree.
static uint64_t named_by(uint64_t data, uint32_t id) {
    uint8_t d[12];
    uint64_t actor;
    uint32_t there;
    if (id == ~0u || !coop_object(data) || !coop_get(data + 0x40, d, sizeof d)) return 0;
    memcpy(&actor, d, 8), memcpy(&there, d + 8, 4);
    if (there != id || !coop_object(actor)) return 0;
    uint32_t state = 7;
    return coop_get(actor + STATE_AT, &state, 4) && (state < 7 || state > 11) ? actor : 0;   // 7 to 11: it is leaving
}
uint64_t coop_linked(uint64_t link) {
    uint8_t l[12];
    uint64_t data;
    uint32_t id;
    if (!link || !coop_get(link + 8, l, sizeof l)) return 0;
    return memcpy(&data, l, 8), memcpy(&id, l + 8, 4), named_by(data, id);
}
// The game's own way from a reference to its actor gives nothing but in two states of its actor system: while the actors are updated,
// and then only to who depends on the other, or in state 4, to all. Between the frames, where the co-op runs, the state is 0; it is
// 4 for the length of a call, unless the game has moved on by itself.
// The co-op runs on the thread that hands a frame to the display, while the main thread may be at the next one. One thing there cannot
// stand state 4: the step through the list of actors somebody waits for (main+0x753590) reads through nothing for an actor that has
// come. So either that step runs or the links are open, and who is second goes without: the step comes again with the next frame.
#define ACTOR_SYSTEM 0x7003ad6d80ull
enum { SYSTEM_STATE = 0x424, STATE_IDLE = 0, STATE_ALL = 4 };
static uint8_t *system_state(void) {
    uint64_t s = coop_get64(ACTOR_SYSTEM);
    return coop_object(s) ? (uint8_t *)(uintptr_t)(s + SYSTEM_STATE) : NULL;
}
enum { GATE_FREE, GATE_LINKS, GATE_LIST, GATE_WAIT_NS = 500000 };
static int gate;
static int gate_take(int whose) {
    int free = GATE_FREE;
    return __atomic_compare_exchange_n(&gate, &free, whose, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}
int coop_links_shut(int on) {
    if (on) return gate_take(GATE_LIST);
    __atomic_store_n(&gate, GATE_FREE, __ATOMIC_RELEASE);
    return 1;
}
static int links_open(void) {
    uint8_t *state = system_state(), idle = STATE_IDLE;
    return state && __atomic_compare_exchange_n(state, &idle, STATE_ALL, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}
int coop_links_open(void) {
    uint64_t began = plat_now_ns();
    while (!gate_take(GATE_LINKS)) {   // the step takes microseconds; never longer, or the two threads could wait for one core
        if (plat_now_ns() - began > GATE_WAIT_NS) return 0;
        plat_yield();
    }
    if (links_open()) return 1;
    __atomic_store_n(&gate, GATE_FREE, __ATOMIC_RELEASE);
    return 0;
}
void coop_links_close(int opened) {
    uint8_t *state = opened ? system_state() : NULL, all = STATE_ALL;
    if (state) __atomic_compare_exchange_n(state, &all, STATE_IDLE, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    if (opened) __atomic_store_n(&gate, GATE_FREE, __ATOMIC_RELEASE);
}
void coop_ref_set(CoopRef *r, uint64_t actor) {
    r->actor = r->data = 0;
    if (coop_object(actor) && coop_get(actor + 0x10, &r->id, 4) && (r->data = coop_get64(actor + 0x1a8))) r->actor = actor;
}
uint64_t coop_ref(const CoopRef *r) { return r->actor && named_by(r->data, r->id) == r->actor ? r->actor : 0; }

// What it wears and holds, each a reference: 0 a weapon, 3 a bow, 4 a shield. A piece names what is fused to it.
uint64_t coop_worn(uint64_t who, int slot) {
    uint64_t worn = coop_actor_part(who, COOP_PART_WORN);
    return worn ? coop_linked(worn + 0x20 + 0x18 * (uint64_t)slot) : 0;
}
int coop_clothes_of(uint64_t who, char out[3][48]) {   // 32 places from 0xe0, found by how the names of clothes end
    static const char *const kEnd[3] = {"_Head", "_Upper", "_Lower"};
    uint64_t worn = coop_actor_part(who, COOP_PART_WORN);
    char name[48];
    int found = 0;
    memset(out, 0, 3 * 48);
    for (int i = 0; worn && i < 32; i++) {
        uint64_t piece = coop_linked(worn + 0xe0 + 0x18 * (uint64_t)i);
        if (!piece || !coop_actor_name(piece, name) || strncmp(name, "Armor_", 6)) continue;
        size_t n = strlen(name);
        for (int k = 0; k < 3; k++) {
            size_t e = strlen(kEnd[k]);
            if (n > e && !strcmp(name + n - e, kEnd[k])) memcpy(out[k], name, sizeof name), found++;
        }
    }
    return found;
}
uint64_t coop_fused_to(uint64_t piece) {
    uint64_t p = coop_actor_part(piece, COOP_PART_PIECE);
    return p ? coop_linked(p + 0xb0) : 0;
}

// Its life: a counter of the part that takes damage. Enemies made of many actors have it on the core only.
uint64_t coop_life_at(uint64_t actor) {
    uint64_t counter = coop_get64(coop_actor_part(actor, COOP_PART_DAMAGE) + 0x1830);
    int32_t v;
    return coop_object(counter) && coop_get(counter + 8, &v, 4) && v >= 0 && v <= COOP_LIFE_MOST ? counter + 8 : 0;
}
int coop_life(uint64_t actor) {
    uint64_t at = coop_life_at(actor);
    int32_t v;
    return at && coop_get(at, &v, 4) ? v : -1;
}
int coop_life_set(uint64_t actor, int life) {
    uint64_t at = coop_life_at(actor);
    if (at) coop_put(at, &(int32_t){life}, 4);
    return at != 0;
}
