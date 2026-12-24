// Doors, gates and water levels that one player opens, open for everyone.
//
// Such a thing is moved by a map logic graph that runs in every game by itself and starts when a sensor or a device in this
// game gives its signal: a ball in its cup, a powered wheel. The saved flag only says how it looks after a reload. So the
// signals themselves are shared. The table kTriggers names every signal that leads to a shared flag: its logic group, the
// placement it is bound to, its node in the module, and the output's name (murmur3).
//
//   T <group> <placement> <node> <output> <0|1> <player>    a signal of that player's game; a 1 is said again every few seconds,
//                                                           for a player who reaches the place later
//
// While another player's signal is on, the node's output here is pointed at a word of ours, where its own value keeps going, and
// the word its readers look at is held at 1. When nobody else's is on any more, or they left, the output is put back.
//
// In the game's memory: a logic group has its hash at +8, an object of vtable main+0x3945990 at +0x40, and at +0x20 its holder
// (vtable main+0x36328e0): +0x28 how many bindings, +0x30 the bindings, 0x20 bytes each: the node, and at +0x10 the placement.
// A node: +8 its module (vtable main+0x3920e68; +0x28 its node count, +0x30 its nodes, 0x18 bytes each), +0x1c its number.
// An output is a pointer to a 4-byte word, with flags in its low two bits. A device's outputs are in a tree at +0x20 (left +0,
// right +8, name +0x20, output +0x28); a sensor has IsHit at +0x60 and its opposite at +0x68.
//
// TOTK_COOP_TRIGGERS=0 turns it off.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_actors.h"
#include "coop_known.h"
#include "coop_player.h"
#include "coop_triggers.h"
#include "game_flags.h"
#include "host.h"

#define MAIN 0x7000000000ull
#define IS_HIT 0xbd693427u
#define WORD(output) (*(volatile uint32_t *)(uintptr_t)((output) & ~3ull))
typedef typeof(*kTriggers) Trigger;
enum { COUNT = COOP_COUNT(kTriggers), NEW_MAX = 8192, WATCHED_MAX = 256, PASS_MS = 100, REPEAT_MS = 5000, AWAY_MS = 30000, TRIES = 50 };

typedef struct { uint64_t at, was; uint32_t *ours; } Output;   // where the node keeps it; its own pointer while ours is there
typedef struct {
    uint64_t group, node;   // 0: not in the world
    Output on, off;         // off: a sensor's opposite
    int mine, held;
    uint64_t said_at;
} Signal;

static PlatMutex lock = PLAT_MUTEX_INIT;   // groups come and go on the loader's threads
static struct { uint64_t group; int tries; } fresh[NEW_MAX];   // not looked at yet
static uint64_t watched[WATCHED_MAX];                          // those with a signal in the table
static int fresh_n, watched_n;
static Signal signal[COUNT ? COUNT : 1];
static uint8_t theirs[COUNT ? COUNT : 1];   // atomic; one bit for each player whose signal is on
static uint64_t heard[COOP_PLAYERS];          // atomic; when a player last sent one
static uint32_t *words;                     // two of ours for each signal, where the game can write

static int enabled(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_get("TOTK_COOP_TRIGGERS");
        on = COUNT > 0 && !(e && *e == '0') && (words = mem_kernel_alloc(8ull * COUNT, 16)) != NULL;
        rt_log("coop: triggers: %d shared%s", COUNT, on ? "" : ", off");
    }
    return on;
}

// The table is sorted by group: the first entry of one, or COUNT.
static int first_of(uint64_t group) {
    int from = 0, to = COUNT;
    while (from < to) {
        int mid = (from + to) / 2;
        if (kTriggers[mid].group < group) from = mid + 1; else to = mid;
    }
    return from < COUNT && kTriggers[from].group == group ? from : COUNT;
}

void coop_trg_group(uint64_t group, int alive) {
    if (!group) return;
    plat_mutex_lock(&lock);
    if (alive) {
        static int told;
        if (fresh_n < NEW_MAX) fresh[fresh_n].group = group, fresh[fresh_n++].tries = 0;
        else if (!told++) rt_log("coop: triggers: too many new logic groups at once, some are not watched");
    } else {
        for (int i = fresh_n; i--;) if (fresh[i].group == group) fresh[i] = fresh[--fresh_n];
        for (int i = watched_n; i--;) if (watched[i] == group) {
            watched[i] = watched[--watched_n];
            for (Signal *s = signal; s < signal + COUNT; s++)   // its nodes go now: nothing to put back
                if (s->group == group) s->group = s->node = 0, s->held = 0, s->on = s->off = (Output){0};
        }
    }
    plat_mutex_unlock(&lock);
}

// New groups: the few with a signal in the table are kept, the others never looked at again.
static void sort_new(void) {
    int left = 0;
    for (int i = 0; i < fresh_n; i++) {
        uint64_t g = fresh[i].group;
        if (coop_get64(g + 0x40) != MAIN + 0x3945990) {   // still being made
            if (++fresh[i].tries < TRIES) fresh[left++] = fresh[i];
            continue;
        }
        if (first_of(coop_get64(g + 8)) == COUNT) continue;
        int k = 0;
        while (k < watched_n && watched[k] != g) k++;
        if (k == watched_n && watched_n < WATCHED_MAX) watched[watched_n++] = g;
    }
    fresh_n = left;
}

static uint64_t device_output(uint64_t branch, uint32_t name, int depth) {
    if (!branch || depth > 24) return 0;
    char text[48] = "";
    uint64_t s = coop_get64(branch + 0x20);
    if (s && coop_get(s, text, sizeof text - 1) && game_flag_hash(text) == name) return branch + 0x28;
    uint64_t found = device_output(coop_get64(branch), name, depth + 1);
    return found ? found : device_output(coop_get64(branch + 8), name, depth + 1);
}

typedef struct { uint64_t node, unknown, placement, module; } Binding;

// The signal's node in the group: what is bound to the placement, or its neighbour in the same module (a sensor beside its area).
static uint64_t find_node(const Binding *b, int n, const Trigger *t) {
    for (const Binding *end = b + n; b < end; b++) {
        if (!b->node || b->placement != t->placement) continue;
        uint64_t module = coop_get64(b->node + 8), node = b->node;
        if (coop_get64(module) != MAIN + 0x3920e68) continue;
        if ((uint16_t)coop_get32(node + 0x1c) != t->node) {
            if (t->node >= coop_get32(module + 0x28)) continue;
            node = coop_get64(coop_get64(module + 0x30) + 0x18ull * t->node);
            if (!node || coop_get64(node + 8) != module || (uint16_t)coop_get32(node + 0x1c) != t->node) continue;
        }
        return node;
    }
    return 0;
}

static void find_outputs(Signal *s, uint32_t name) {
    uint64_t kind = coop_get64(s->node) - MAIN;
    s->on = s->off = (Output){0};
    if (kind == 0x3945ee0) s->on.at = device_output(coop_get64(s->node + 0x20), name, 0);
    else if ((kind == 0x36bf260 || kind == 0x36bf7c0) && name == IS_HIT) s->on.at = s->node + 0x60, s->off.at = s->node + 0x68;
    if (!s->on.at) s->node = 0;
}

static void take(Output *o, uint32_t *ours) {
    uint64_t was = o->at ? coop_get64(o->at) : 0;
    if (!(was & ~3ull)) return;
    *ours = WORD(was);
    o->was = was, o->ours = ours;
    *(volatile uint64_t *)(uintptr_t)o->at = (uint64_t)(uintptr_t)ours | (was & 3);
}
static void give_back(Output *o) {
    if (o->was && coop_get64(o->at) == ((uint64_t)(uintptr_t)o->ours | (o->was & 3))) {
        WORD(o->was) = *o->ours;
        *(volatile uint64_t *)(uintptr_t)o->at = o->was;
    }
    o->was = 0;
}
static void hold(Signal *s) {
    if (s->on.was) WORD(s->on.was) = 1;
    if (s->off.was) WORD(s->off.was) = 0;
}

static void say(const Trigger *t, int on, int me) {
    char line[128];
    snprintf(line, sizeof line, "T %llx %llx %u %x %d %d\n", (unsigned long long)t->group, (unsigned long long)t->placement, (unsigned)t->node, t->output, on, me);
    coop_say(line);
}
static void tell(const Trigger *t, const char *what) {
    rt_log("coop: triggers: %016llx/%016llx node %u %s", (unsigned long long)t->group, (unsigned long long)t->placement, (unsigned)t->node, what);
}

void coop_trg_line(const char *line) {
    unsigned long long group, placement;
    unsigned node, name;
    int on, from;
    if (sscanf(line, "T %llx %llx %u %x %d %d", &group, &placement, &node, &name, &on, &from) != 6 || from < 0 || from >= COOP_PLAYERS || from == coop_self()) return;
    __atomic_store_n(&heard[from], plat_now_ms(), __ATOMIC_RELAXED);
    for (int i = first_of(group); i < COUNT && kTriggers[i].group == group; i++) {
        if (kTriggers[i].placement != placement || kTriggers[i].node != node || kTriggers[i].output != name) continue;
        if (on) __atomic_fetch_or(&theirs[i], (uint8_t)(1u << from), __ATOMIC_RELAXED);
        else __atomic_fetch_and(&theirs[i], (uint8_t)~(1u << from), __ATOMIC_RELAXED);
    }
}

// A player who left holds nothing any more. One who is only slow says a 1 again within seconds.
static void drop_absent(int me, uint64_t now) {
    static uint64_t here[COOP_PLAYERS];
    uint8_t keep = 0;
    for (int id = 0; id < COOP_PLAYERS; id++) {
        uint64_t said = __atomic_load_n(&heard[id], __ATOMIC_RELAXED);
        if (coop_player_seen(id) || !here[id]) here[id] = now;
        if (said > here[id]) here[id] = said;
        if (now < here[id] + AWAY_MS) keep |= (uint8_t)(1u << id);
    }
    if (me < 0) keep = 0;
    for (int i = 0; i < COUNT; i++)
        if (__atomic_load_n(&theirs[i], __ATOMIC_RELAXED) & ~keep) __atomic_fetch_and(&theirs[i], keep, __ATOMIC_RELAXED);
}

static void group_pass(uint64_t g, int me, uint64_t now) {
    static Binding bound[4096];
    uint64_t holder = coop_get64(g + 0x20), hash = coop_get64(g + 8);
    int n = 0;
    if (coop_get64(holder) == MAIN + 0x36328e0) n = (int)coop_get32(holder + 0x28);
    if (n < 0 || n > (int)(sizeof bound / sizeof *bound) || !coop_get(coop_get64(holder + 0x30), bound, sizeof *bound * (size_t)n)) n = 0;
    for (int i = first_of(hash); i < COUNT && kTriggers[i].group == hash; i++) {
        const Trigger *t = &kTriggers[i];
        Signal *s = &signal[i];
        if (s->group && s->group != g) continue;   // the same group is in the world twice: the first one counts
        uint64_t node = find_node(bound, n, t);
        if (node != s->node) {
            s->group = node ? g : 0, s->node = node, s->held = 0;
            if (node) find_outputs(s, t->output);
        }
        if (!s->node) { s->group = 0; continue; }
        int wanted = __atomic_load_n(&theirs[i], __ATOMIC_RELAXED) != 0;
        if (wanted && !s->held) {
            take(&s->on, &words[2 * i]);
            if (s->on.was) take(&s->off, &words[2 * i + 1]), s->held = 1, hold(s), tell(t, "is on in another game: on here too");
        } else if (!wanted && s->held) {
            give_back(&s->on), give_back(&s->off), s->held = 0, tell(t, "is this game's own again");
        }
        uint64_t output = s->held ? 0 : coop_get64(s->on.at);
        uint32_t value = s->held ? *s->on.ours : output & ~3ull ? coop_get32(output & ~3ull) : 0;
        int on = (value & 0xff) != 0;
        if (me < 0) { s->mine = 0; continue; }
        if (on == s->mine && !(on && now - s->said_at >= REPEAT_MS)) continue;
        if (on != s->mine) tell(t, on ? "on" : "off");
        s->mine = on, s->said_at = now;
        say(t, on, me);
    }
}

void coop_trg_tick(void) {
    static uint64_t next;
    static int busy;   // something may still be held after a session ends
    int me = coop_self();
    if ((me < 0 && !busy) || !enabled()) return;
    uint64_t now = plat_now_ms();
    plat_mutex_lock(&lock);
    for (Signal *s = signal; s < signal + COUNT; s++) if (s->held) hold(s);   // the node may have written since: every frame
    if (now >= next) {
        next = now + PASS_MS;
        drop_absent(me, now);
        sort_new();
        for (int i = 0; i < watched_n; i++) group_pass(watched[i], me, now);
        busy = me >= 0;
    }
    plat_mutex_unlock(&lock);
}
