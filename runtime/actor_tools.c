// What the actor watcher (ui/actor_page.cpp) does to one actor. The menu queues a request with the actor's handle; the
// game thread that reads the pad (ov_input.c npad_states) carries it out between two of the game's own calls, as it does
// the spawner's work, after it has looked the handle up again: an actor that is gone by then is left alone.
//
//   - Freeze: the actor's table of virtual functions is swapped for a copy in which two of the phases of its frame, the
//     ones that run its behaviour and its motion, do nothing. Those two also advance its animation and its loose parts
//     (ears, cloth, necklaces), so it holds its pose; the rest goes on, so it is still drawn. Hits
//     do nothing to it, also not after it is let go. The game's own way to stop an actor (BaseProc's pause request) also
//     stops drawing it.
//   - Hide: the model component's "drawn" byte with its "changed" bit, as fuse_hide.c show(). The game sets it again on
//     its own, so what is hidden is hidden anew at every pad read, with what the actor holds.
//   - Move: the call the free camera's teleport uses (freecam.c warp_move), with the actor's own rotation.
//   - Delete: BaseProc::requestDelete, as spawner.c. It comes back when the game places it again.
#include "actor_tools.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "garments.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"

typedef struct { uint64_t nothing, remove, place; } Game;   // nothing: a function that only returns
static const Game g121 = {0x26B5C24, 0x83AA68, 0x6BA86C}, g143 = {0x1956D0C, 0x63BAA8, 0x45CE70};
static const Game *game(void) { return rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : 0; }

enum {
    PHASE_BEHAVIOUR = 0x188, PHASE_MOTION = 0x190,   // in an actor's table of virtual functions, on both versions
    PART_EQUIPMENT = 0x230, PART_MODEL = 0x280, PART_PIECE = 0x208,
    EQUIPMENT_LINKS = 0x20, LINK_SIZE = 0x18, EQUIPMENT_PLACES = 6, PIECE_FUSED = 0xb0,
    MODEL_SHOWN = 0x9c, MODEL_CHANGED = 0xac, MODEL_CHANGED_SHOWN = 0x100000,
    ACTOR_STATE = 0x24, ACTOR_ROT = 0x2c0,
};

typedef struct { int what; ActorRef ref; float pos[3]; } Request;
// A frozen actor does not take a new place, so a move lets it go, waits until it runs (or gives up after MOVE_WAIT pad
// reads, when the game itself keeps it paused), places it and freezes it again MOVE_SETTLE reads later.
static struct { Request q; int step, placed; } moving = {.step = -1};
enum { MOVE_WAIT = 120, MOVE_SETTLE = 10, STATE_PAUSED = 5, STATE_ASLEEP = 6 };
#define QUEUE 16
#define HELD 64
static Request queue[QUEUE];
static ActorRef frozen[HELD], hidden[HELD];
static int queued, frozen_n, hidden_n, release;
static char command[128];
static ActorRef last_ref = {0, ACTOR_NO_ID};   // the script's last actor, named = in the next line
static PlatMutex lock = PLAT_MUTEX_INIT;

static int at_of(const ActorRef *set, int n, ActorRef r) {
    for (int i = 0; i < n; i++)
        if (set[i].slot == r.slot && set[i].id == r.id) return i;
    return -1;
}

int actor_tools_do(int what, ActorRef r, const float pos[3]) {
    if (!game()) return 0;
    Request q = {what, r, {0}};
    if (pos) memcpy(q.pos, pos, sizeof q.pos);
    plat_mutex_lock(&lock);
    int ok = queued < QUEUE;
    if (ok) queue[queued++] = q;
    plat_mutex_unlock(&lock);
    return ok;
}

int actor_tools_frozen(ActorRef r) {
    plat_mutex_lock(&lock);
    int on = at_of(frozen, frozen_n, r) >= 0;
    plat_mutex_unlock(&lock);
    return on;
}

int actor_tools_hidden(ActorRef r) {
    plat_mutex_lock(&lock);
    int on = at_of(hidden, hidden_n, r) >= 0;
    plat_mutex_unlock(&lock);
    return on;
}

int actor_tools_held(void) {
    plat_mutex_lock(&lock);
    int n = frozen_n + hidden_n;
    plat_mutex_unlock(&lock);
    return n;
}

void actor_tools_release_all(void) {
    plat_mutex_lock(&lock);
    release = frozen_n + hidden_n > 0;
    plat_mutex_unlock(&lock);
}

// Link himself, and the weapon, bow and shield he carries
static int links_own(uint64_t actor) {
    uint64_t player = frame_player_actor();
    if (!actor || actor == player) return 1;
    uint64_t gear = actor_part(player, PART_EQUIPMENT);
    for (uint64_t i = 0; gear && i < EQUIPMENT_PLACES; i++) {
        ActorRef r;
        if (actor_link_ref(gear + EQUIPMENT_LINKS + LINK_SIZE * i, &r) && actor_resolve(r) == actor) return 1;
    }
    return 0;
}

int actor_tools_is_link(ActorRef r) {
    uint64_t actor = actor_resolve(r);
    return actor && links_own(actor);
}

// ---- the game thread, under the lock

static uint64_t call2(Cpu *c, uint64_t fn, uint64_t actor, uint64_t arg) {
    Cpu keep = *c;
    c->sp = (c->sp - 0x400) & ~15ull;
    uint64_t got = rt_call(c, MOD_MAIN_BASE + fn, 2, actor, arg);
    *c = keep;
    return got;
}

// The copied tables, one for each class of actor frozen so far. They stay for the whole session: a worker thread of the
// game may be reading one while its actor is let go. Each starts with the two words before a table that the C++ ABI has.
enum { TABLES = 32, TABLE_HEAD = 2, TABLE_WORDS = 512 };
static struct { uint64_t own, copy[TABLE_HEAD + TABLE_WORDS]; } tables[TABLES];
static int table_n;

static int freeze(const Game *g, uint64_t actor) {
    uint64_t own = LD64(actor);
    int i = 0;
    while (i < table_n && tables[i].own != own) i++;
    if (i == table_n) {
        if (i == TABLES || !mem_guest_readable(own - 8 * TABLE_HEAD, sizeof tables->copy)) return 0;
        memcpy(tables[i].copy, (const void *)(uintptr_t)(own - 8 * TABLE_HEAD), sizeof tables->copy);
        tables[i].copy[TABLE_HEAD + PHASE_BEHAVIOUR / 8] = tables[i].copy[TABLE_HEAD + PHASE_MOTION / 8] =
            MOD_MAIN_BASE + g->nothing;
        tables[i].own = own, table_n++;
    }
    ST64(actor, (uint64_t)(uintptr_t)(tables[i].copy + TABLE_HEAD));
    return 1;
}

static void thaw(uint64_t actor) {
    for (int i = 0; i < table_n; i++)
        if (LD64(actor) == (uint64_t)(uintptr_t)(tables[i].copy + TABLE_HEAD)) ST64(actor, tables[i].own);
}

static int place(Cpu *c, const Game *g, uint64_t actor, const float to[3]) {
    float r[9];
    memcpy(r, (const void *)(uintptr_t)(actor + ACTOR_ROT), sizeof r);
    for (int i = 0; i < 9; i++)
        if (!isfinite(r[i]) || fabsf(r[i]) > 2.f) return 0;
    for (int i = 0; i < 3; i++)
        if (!isfinite(to[i]) || fabsf(to[i]) > 20000.f) return 0;
    Cpu keep = *c;
    uint64_t at = (c->sp - 0x400) & ~15ull;   // the matrix, three rows of four, below the guest's stack
    float *m = (float *)(uintptr_t)at;
    for (int i = 0; i < 3; i++) memcpy(m + i * 4, r + i * 3, 3 * sizeof *r), m[i * 4 + 3] = to[i];
    c->sp = at;
    rt_call(c, MOD_MAIN_BASE + g->place, 3, actor, at, (uint64_t)0);
    *c = keep;
    return 1;
}

static void show_model(uint64_t actor, int on) {
    uint64_t model = actor_part(actor, PART_MODEL);
    if (!model || !mem_guest_readable(model + MODEL_SHOWN, 0x14) || LD8(model + MODEL_SHOWN) == on) return;
    ST8(model + MODEL_SHOWN, (uint8_t)on);
    ST32(model + MODEL_CHANGED, LD32(model + MODEL_CHANGED) | MODEL_CHANGED_SHOWN);
}

// The actor with what it holds and what is fused to that
static void show(uint64_t actor, int on) {
    show_model(actor, on);
    uint64_t gear = actor_part(actor, PART_EQUIPMENT);
    for (uint64_t i = 0; gear && i < EQUIPMENT_PLACES; i++) {
        ActorRef r;
        uint64_t held = actor_link_ref(gear + EQUIPMENT_LINKS + LINK_SIZE * i, &r) ? actor_resolve(r) : 0;
        if (!held) continue;
        show_model(held, on);
        uint64_t piece = actor_part(held, PART_PIECE);
        if (piece && actor_link_ref(piece + PIECE_FUSED, &r)) show_model(actor_resolve(r), on);
    }
}

static void say(const char *did, uint64_t actor, ActorRef r);
static void move_step(Cpu *c, const Game *g) {
    uint64_t actor = actor_resolve(moving.q.ref);
    uint8_t state = actor ? (uint8_t)LD32(actor + ACTOR_STATE) : 0;
    int stopped = state == STATE_PAUSED || state == STATE_ASLEEP;
    moving.step++;
    if (actor && !moving.placed && !stopped && place(c, g, actor, moving.q.pos)) {
        moving.placed = moving.step;
        say("moved", actor, moving.q.ref);
    }
    if (actor && moving.step < (moving.placed ? moving.placed + MOVE_SETTLE : MOVE_WAIT)) return;
    if (actor && at_of(frozen, frozen_n, moving.q.ref) >= 0) freeze(g, actor);
    moving.step = -1;
}

static void say(const char *did, uint64_t actor, ActorRef r) {
    ActorInfo e;
    if (actors_find(r, &e))
        rt_log("actors: %s %s (%u:%#x, state %u, flags %#x) at %.1f %.1f %.1f", did, e.name, r.slot, r.id, e.state,
               LD32(actor + 0x28), e.pos[0], e.pos[1], e.pos[2]);
}

static void carry_out(Cpu *c, const Game *g, const Request *q) {
    static const char *const did[] = {"froze", "thawed", "hid", "showed", "deleted", "moved"};
    uint64_t actor = actor_resolve(q->ref);
    int f = at_of(frozen, frozen_n, q->ref), h = at_of(hidden, hidden_n, q->ref);
    if (!actor || links_own(actor)) return;
    switch (q->what) {
    case ACTOR_DO_FREEZE:
        if (f >= 0 || frozen_n == HELD || !freeze(g, actor)) return;
        frozen[frozen_n++] = q->ref;
        break;
    case ACTOR_DO_THAW:
        if (f < 0) return;
        thaw(actor);
        frozen[f] = frozen[--frozen_n];
        break;
    case ACTOR_DO_HIDE:
        if (h >= 0 || hidden_n == HELD) return;
        hidden[hidden_n++] = q->ref;
        break;
    case ACTOR_DO_SHOW:
        if (h < 0) return;
        show(actor, 1);
        hidden[h] = hidden[--hidden_n];
        break;
    case ACTOR_DO_DELETE: call2(c, g->remove, actor, 0); break;
    case ACTOR_DO_MOVE:
        if (f >= 0 && moving.step < 0) {
            thaw(actor);
            moving.q = *q, moving.step = moving.placed = 0;
            return;
        }
        if (!place(c, g, actor, q->pos)) return;
        break;
    default: return;
    }
    say(did[q->what], actor, q->ref);
}

// ---- an input script's line: ACTOR <freeze|thaw|hide|show|delete|move|log> <start of a name> [x y z], for the nearest
// such actor; move takes metres from where Link is. ACTOR dump <name> logs the numbers around its place, for research.

int actor_tools_command(const char *line) {
    if (!game() || strlen(line) >= sizeof command) return 0;
    plat_mutex_lock(&lock);
    snprintf(command, sizeof command, "%s", line);
    plat_mutex_unlock(&lock);
    actors_want(ACTORS_LIST);
    return 1;
}

static void run_command(Cpu *c, const Game *g) {
    static ActorInfo all[8192];
    static const char *const verbs[] = {"freeze", "thaw", "hide", "show", "delete", "move", "log", "dump"};
    char verb[16] = "", name[64] = "";
    float d[3] = {0}, link[3] = {0};
    actors_want(ACTORS_LIST);
    int n = actors_list(all, 8192), best = -1, what = -1;
    if (n < 0) return;   // no list yet: the line waits for it
    int got = sscanf(command, "%15s %63s %f %f %f", verb, name, &d[0], &d[1], &d[2]);
    for (int i = 0; i < 8; i++)
        if (!strcmp(verb, verbs[i])) what = i;
    for (int i = 0; i < n; i++)
        if (!strcmp(name, "=") ? all[i].ref.slot == last_ref.slot && all[i].ref.id == last_ref.id :
            !strncmp(all[i].name, name, strlen(name)) && !actor_tools_is_link(all[i].ref) &&
            (best < 0 || all[i].dist < all[best].dist)) best = i;
    if (got < 2 || what < 0 || best < 0) rt_log("actors: \"%s\": %s", command, what < 0 ? "not known" : "no such actor");
    command[0] = 0;
    if (got < 2 || what < 0 || best < 0) return;
    const ActorInfo *e = &all[best];
    frame_step_player_pos(link);
    uint64_t actor = actor_resolve(e->ref);
    last_ref = e->ref;
    if (what < 6) {
        Request q = {what, e->ref, {link[0] + d[0], link[1] + d[1], link[2] + d[2]}};
        carry_out(c, g, &q);
    } else if (actor) {
        rt_log("actors: %s %u:%#x %.1f m, state %u, flags %#x, life %d/%d, at %.2f %.2f %.2f", e->name, e->ref.slot,
               e->ref.id, e->dist, e->state, LD32(actor + 0x28), e->hp, e->hp_max, e->pos[0], e->pos[1], e->pos[2]);
        for (uint64_t o = 0x280; what == 7 && o < 0x400; o += 0x20) {
            float v[8];
            memcpy(v, (const void *)(uintptr_t)(actor + o), sizeof v);
            rt_log("actors:  +%#llx %g %g %g %g %g %g %g %g", (unsigned long long)o, v[0], v[1], v[2], v[3], v[4], v[5],
                   v[6], v[7]);
        }
    }
}

void actor_tools_guest(Cpu *c) {
    const Game *g = game();
    if (!g || !(queued || hidden_n || frozen_n || release || command[0]) || !plat_mutex_trylock(&lock)) return;
    int in_world = frame_player_actor() && frame_step_world_us() >= 0;
    if (in_world && command[0]) run_command(c, g);
    for (int i = 0; in_world && i < queued; i++) carry_out(c, g, &queue[i]);
    queued = 0;
    if (moving.step >= 0) move_step(c, g);
    if (release) {
        for (int i = 0; i < frozen_n; i++) {
            uint64_t a = actor_resolve(frozen[i]);
            if (a) thaw(a);
        }
        for (int i = 0; i < hidden_n; i++) {
            uint64_t a = actor_resolve(hidden[i]);
            if (a) show(a, 1);
        }
        frozen_n = hidden_n = release = 0, moving.step = -1;
    }
    for (int i = 0; i < hidden_n; i++) {
        uint64_t a = actor_resolve(hidden[i]);
        if (a) show(a, 0);
        else hidden[i--] = hidden[--hidden_n];
    }
    for (int i = 0; i < frozen_n; i++)
        if (!actor_resolve(frozen[i])) frozen[i--] = frozen[--frozen_n];
    plat_mutex_unlock(&lock);
}
