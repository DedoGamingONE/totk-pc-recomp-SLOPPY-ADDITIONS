// A device goes on or off when the game says so: a message (the steering stick, a build's own switch, Link's), or a hit. That
// moment is caught, not the device's state, which has more reasons to change. If it was this game's player who did it, the others
// are told, "v <key> <on> <player>", and do the same to theirs. Who switched it last pays with their battery (it runs free in the
// other games) and moves it, with all it is glued to; "on" is said again now and then for whoever comes later, marked r, so that
// it never undoes a switch it crossed on the way.
//
// A build whose own part switches it (its steering stick was taken) is driven here until that part lets go: held, for
// coop_moves.c, and deaf to the others' switches.
#include "coop_devices.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "coop_game.h"
#include "coop_glue.h"
#include "coop_made.h"
#include "coop_moves.h"
#include "coop_solo.h"
#include "host.h"

#define SEND_MESSAGE 0x7002b76c34ull     // (sender's transceiver, &{u32 to, u32 type, u8 0}, 0)
enum { TURN_ON = 0x6b510000, TURN_OFF = 0x6b510001, TURN_OVER = 0x6b510003 };
enum { DEVICES = 64, DRIVEN = 8, TOLD = 64, HITS = 32, IN = 32 };
enum { TOOK_FRAMES = 90 };               // a switch that has not taken by then never will (no battery, a refusal)
#define AGAIN_S 3.0
#define FIND_S 5.0                       // for a device another player switched that is not here yet
#define CROSSED_S 2.0
#define OURS_S 3.0                       // our own message comes back through the hook
#define GRIP_M 3.0f

typedef struct {
    uint64_t key, actor;                 // key 0: a free place
    int mine, on;                        // mine: this game's player switched it last, to that
    int asked;                           // by us, from another's line: 0 off, 1 on, -1 nothing
    double asked_at, switched, said;
} Device;
typedef struct { uint64_t actor; uint32_t type, from; int before, frames; } Told;
typedef struct { uint64_t key; int on, from, again; double since; } Line;

static PlatMutex lock = PLAT_MUTEX_INIT;
static Told told[TOLD];
static struct { uint64_t actor; int on; } hits[HITS];
static Line in[IN];
static int told_n, hits_n, in_n;
static Device devices[DEVICES];          // the game thread's
static volatile uint64_t others[DEVICES];   // devices[i]'s actor while another player pays for it: read on any thread
static struct { uint64_t build, part, key; } driven[DRIVEN];
static int driven_n;

static int state(uint64_t actor) {       // 0 off, more: on or on its way, -1 no device
    uint64_t t = coop_get64(actor + 0x228), p = t ? coop_get64(t) : 0, d = p ? coop_get64(p + 0x6a0) : 0;
    uint8_t v;
    return d && coop_get(d + 0x38, &v, 1) ? v : -1;
}
static uint32_t transceiver(uint64_t actor) { return actor ? coop_get32(actor + 0x380) : 0; }

// ---- the hooks

void coop_dev_msg(uint64_t actor, uint32_t type, uint32_t sender) {
    if (!actor || !coop_world_role()) return;
    int before = state(actor), i = 0;
    plat_mutex_lock(&lock);
    while (i < told_n && told[i].actor != actor) i++;
    if (i < TOLD) {
        if (i == told_n) told_n++, told[i].actor = actor, told[i].before = before;
        told[i].type = type, told[i].from = sender;
    }
    plat_mutex_unlock(&lock);
}
void coop_dev_switched(uint64_t actor, int asked, int on, uint8_t message, uint8_t message2, uint8_t gear) {
    if (!actor || asked != on || (message & 3) || (message2 & 0x80) || !(gear & 2) || !coop_world_role()) return;   // only a hit
    plat_mutex_lock(&lock);
    if (hits_n < HITS) hits[hits_n].actor = actor, hits[hits_n++].on = on;
    plat_mutex_unlock(&lock);
}
int coop_dev_free(uint64_t actor) {
    for (int i = 0; i < DEVICES; i++) if (others[i] == actor) return 1;
    return 0;
}
void coop_devices_line(const char *text) {
    Line l = {.since = (double)plat_now_ns() / 1e9};
    unsigned long long key;
    char mark = 0;
    if (sscanf(text, "v %llx %d %d %c", &key, &l.on, &l.from, &mark) < 3 || !key || l.from == coop_self() || mark == 'g' || coop_solo_kept(key)) return;
    l.key = key, l.on = l.on != 0, l.again = mark == 'r';
    plat_mutex_lock(&lock);
    int i = 0;
    while (i < in_n && in[i].key != l.key) i++;   // the newest word about each counts
    if (i < IN) in[i] = l, in_n += i == in_n;
    plat_mutex_unlock(&lock);
}

// ---- the devices known here

static Device *device(uint64_t key, uint64_t actor) {
    int spare = -1;
    for (int i = 0; i < DEVICES; i++) {
        if (devices[i].key == key && devices[i].actor == actor) return &devices[i];
        if (devices[i].actor == actor || devices[i].key == key) devices[i].key = devices[i].actor = 0, others[i] = 0;   // the game used the address again
        if (!devices[i].key && spare < 0) spare = i;
    }
    if (spare < 0) return NULL;
    devices[spare] = (Device){.key = key, .actor = actor, .asked = -1};
    return &devices[spare];
}
static void pays(Device *d, int ours) { others[d - devices] = ours ? 0 : d->actor; }
static void say(const Device *d, int again) {
    char line[64];
    snprintf(line, sizeof line, "v %llx %d %d%s\n", (unsigned long long)d->key, d->on, coop_self(), again ? " r" : "");
    coop_say(line);
}

int coop_devices_driven(uint64_t build) {
    for (int i = 0; build && i < driven_n; i++) if (driven[i].build == build) return 1;
    return 0;
}
static void drive(uint64_t build, uint64_t part, int on, const char *name) {
    int i = 0;
    while (i < driven_n && driven[i].build != build) i++;
    if (on == (i < driven_n) || (on && i == DRIVEN)) return;
    if (on) driven[i].build = build, driven[i].part = part, driven[i].key = coop_key(part), driven_n++;
    else driven[i] = driven[--driven_n];
    rt_log("devices: a build is %s here by its %s", on ? "steered" : "let go", name);
}

// ---- whose switch it was

typedef struct { uint64_t build; uint32_t id; uint64_t actor; char name[48]; } Sender;
static int is_sender(uint64_t actor, const char *name, void *ctx) {
    Sender *s = ctx;
    if (transceiver(actor) != s->id) return 0;
    s->actor = actor, s->build = coop_actor_build(actor);
    snprintf(s->name, sizeof s->name, "%s", name);
    return 1;
}
static int in_grip(const Sender *s) {    // a stick this player holds: of another build here, when the glue between never came
    float a[3], b[3];
    return !strncmp(s->name, "SpObj_ControlStick", 18) && coop_actor_place(s->actor, a) && coop_actor_place(game_player_actor(), b) &&
           hypotf(hypotf(a[0] - b[0], a[1] - b[1]), a[2] - b[2]) <= GRIP_M;
}
static int by_player(uint64_t actor, uint64_t key, uint32_t from, int on) {
    uint64_t build = coop_actor_build(actor);
    if (!build || from == transceiver(game_player_actor())) return 1;
    Sender s = {.id = from};
    if (from) coop_actor_each(is_sender, &s);
    if (s.actor && s.build == build) { drive(build, s.actor, on, s.name); return 1; }
    return coop_moves_mine(key) || (s.actor && in_grip(&s));   // else another game's build, busy with itself
}
static void switched(uint64_t actor, int on, const char *how, uint32_t from, double now) {   // from 0: nobody's message
    char name[48] = "?";
    uint64_t key = coop_key(actor);
    coop_actor_name(actor, name);
    if (!key) { rt_log("devices: %s went %s (%s): only here, it has no key", name, on ? "on" : "off", how); return; }
    if (coop_solo_actor(actor, "(device)")) { coop_solo_keep(key); return; }
    Device *d = device(key, actor);
    if (!d) return;
    if (d->asked == on && now - d->asked_at < OURS_S) { d->asked = -1; return; }
    if (from && !by_player(actor, key, from, on)) return;
    int parts = coop_build_turn(actor, 1, now);
    d->mine = 1, d->on = on, d->asked = -1, d->switched = d->said = now;
    pays(d, 1);
    say(d, 0);
    rt_log("devices: %s (%016llx) went %s here (%s): to the others, %d parts ours", name, (unsigned long long)key, on ? "on" : "off", how, parts);
}

void coop_devices_switch(Cpu *c, uint64_t actor, int on) {
    static uint32_t message[3];
    message[0] = transceiver(actor), message[1] = on ? TURN_ON : TURN_OFF, message[2] = 0;
    rt_call(c, SEND_MESSAGE, 3, game_player_actor() + 0x378, (uint64_t)(uintptr_t)message, (uint64_t)0);
}
static int another_s(Cpu *c, const Line *l, double now) {   // 0: it is not here yet
    uint64_t actor = coop_key_actor(l->key), link = game_player_actor();
    int is = actor ? state(actor) : -1;
    if (is < 0 || !link) return now - l->since > FIND_S;
    if (coop_solo_actor(actor, "(device)")) { coop_solo_keep(l->key); return 1; }
    if (coop_devices_driven(coop_actor_build(actor))) return 1;
    Device *d = device(l->key, actor);
    if (!d || (l->again && d->mine && now - d->switched < CROSSED_S)) return 1;
    d->mine = 0, d->on = l->on;
    pays(d, 0);
    if ((is != 0) == l->on) return 1;
    int parts = coop_build_turn(actor, 0, now);
    d->asked = l->on, d->asked_at = now;
    coop_devices_switch(c, actor, l->on);
    char name[48] = "?";
    coop_actor_name(actor, name);
    rt_log("devices: player %d's %s (%016llx) goes %s here, %d parts theirs", l->from, name, (unsigned long long)l->key, l->on ? "on" : "off", parts);
    return 1;
}

void coop_devices_tick(Cpu *c, double now) {
    static Told wait[TOLD];
    static Line lines[2 * IN];
    static int wait_n, lines_n;
    static double look;
    struct { uint64_t actor; int on; } hit[HITS];
    int hit_n;
    plat_mutex_lock(&lock);
    for (int i = 0; i < told_n; i++) {
        int k = 0;
        while (k < wait_n && wait[k].actor != told[i].actor) k++;
        if (k == TOLD) continue;
        int before = k < wait_n ? wait[k].before : told[i].before;
        wait[k] = told[i], wait[k].before = before, wait_n += k == wait_n;
    }
    hit_n = hits_n, memcpy(hit, hits, sizeof hits[0] * (size_t)hit_n);
    for (int i = 0; i < in_n; i++) {
        int k = 0;
        while (k < lines_n && lines[k].key != in[i].key) k++;
        if (k < 2 * IN) lines[k] = in[i], lines_n += k == lines_n;
    }
    told_n = hits_n = in_n = 0;
    plat_mutex_unlock(&lock);
    int kept = 0;
    for (int i = 0; i < wait_n; i++) {
        Told t = wait[i];
        int is = state(t.actor);
        if (is < 0 || (is == t.before && ++t.frames >= TOOK_FRAMES)) continue;
        if (is == t.before) { wait[kept++] = t; continue; }
        switched(t.actor, t.type == TURN_ON || (t.type == TURN_OVER && !t.before), "told to", t.from, now);
    }
    wait_n = kept;
    for (int i = 0; i < hit_n; i++) switched(hit[i].actor, hit[i].on, "hit", 0, now);
    kept = 0;
    for (int i = 0; i < lines_n; i++) if (!another_s(c, &lines[i], now)) lines[kept++] = lines[i];
    lines_n = kept;
    if (now < look && look - now < 1) return;
    look = now + 0.25;
    for (int i = 0; i < driven_n; i++) if (coop_key(driven[i].part) != driven[i].key || coop_actor_build(driven[i].part) != driven[i].build) driven[i--] = driven[--driven_n];
    for (int i = 0; i < DEVICES; i++) {
        Device *d = &devices[i];
        if (!d->key) continue;
        if (coop_key(d->actor) != d->key) { d->key = d->actor = 0, others[i] = 0; continue; }   // gone from here
        if (d->mine && d->on && now - d->said >= AGAIN_S && state(d->actor) > 0) d->said = now, say(d, 1);
    }
}
