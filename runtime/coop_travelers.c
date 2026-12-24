// Road travelers, carriages and the roaming dragons, in the same places for everyone.
//
// The game walks those that are far away along their routes by a step for each update, and shuffles the travelers at every
// rest, so two games soon disagree. The reference says where its own are:
//   K n <list> <count> <n>:<progress>:<1|-1> ...    travelers: how far along the route, in route points, and which way.
//                                                   list: a hash of all names in order; another list is not followed
//   K d <key> <12 floats>                           a dragon: a 3 x 4 matrix, rotation and place
// A follower moves only those that are too far off, with the game's own functions, and only while they are not actors in its
// world: one that Link can see is never moved. Nor does the reference send a traveler that is an actor there (its route
// progress stands still meanwhile); a dragon's is always up to date.
//
// Both managers update theirs from worker threads; the hooks run at the start of that.
// Traveler manager: +0x70 how many, +0x78 the travelers, 0x1e0 bytes each: +0x10 their actor's number (-1 none), +0x20 the
// name, +0xb8 the place, +0xe8 the way (signed byte), +0xf0 a point on the route, +0xfc the progress, +0x140 how many route
// points, +0x198 flags. main+0x1d73f2c(traveler, point, way) puts one at a point; main+0x8a10f0(route point; s0 progress)
// moves that along.
// Dragon manager: +0x30 how many, +0x38 the dragons, 0x68 bytes each: +0 its info (+0x5c the flag that forbids it, +0x60 the
// flag its place is saved in: its key), +0x48 the mover (+0x18 its state: 9 floats rotation, 3 place; +0x28 the rail, +0x30
// the rail's data, +0x41 there: closed), +0x50 the placement (+0x20 the actor; there +0x24 is 4 once it lives), +0x58 flags:
// 1 placed, 4 wants an actor, 0x40 an event has it. main+0x1c6940c(dragon, matrix) puts one down;
// main+0x5f3280(rail, place, rotation) gives the nearest point of the rail.
#include "coop_travelers.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_actors.h"
#include "cpu.h"
#include "game_flags.h"
#include "host.h"

#define MAIN 0x7000000000ull
enum { TRAVELERS = 64, DRAGONS = 4, SAY_MS = 4000, LOOK_MS = 1000 };
#define TRAVELER_OFF 3.0f   // route points; the fastest walks about 1.2 a second
#define DRAGON_OFF 30.0f    // metres; they fly 5 m a second

typedef struct {
    uint64_t unknown0[2];
    int32_t actor, unknown1;
    uint64_t unknown2, name;   // +0x18, +0x20
    uint8_t unknown3[0xb8 - 0x28];
    float place[3];
    uint8_t unknown4[0xe8 - 0xc4];
    int8_t way;
    uint8_t unknown5[7];
    float point[3], progress;
    uint8_t unknown6[0x140 - 0x100];
    int32_t points;
    uint8_t unknown7[0x198 - 0x144];
    uint16_t flags;
    uint8_t unknown8[0x1e0 - 0x19a];
} Traveler;
_Static_assert(sizeof(Traveler) == 0x1e0 && offsetof(Traveler, name) == 0x20 && offsetof(Traveler, way) == 0xe8 && offsetof(Traveler, progress) == 0xfc &&
               offsetof(Traveler, flags) == 0x198, "the game's traveler");
enum { HAS_ACTOR = 0x1 | 0x8 | 0x10 | 0x200 | 0x400, ON_ROUTE = 0x100, MOVED = 0x2000 };

typedef struct { float progress; int8_t way; uint8_t known; } Walk;
typedef struct { uint32_t key; float m[12]; } Flight;   // key 0: none
typedef struct { Walk walk[TRAVELERS]; int count; uint32_t list; } Walks;
static PlatMutex lock = PLAT_MUTEX_INIT;
static Walks my_walks, ref_walks;
static Flight my_flights[DRAGONS], ref_flights[DRAGONS];
static int walks_came, flights_came;

static void put(uint64_t a, const void *v, size_t n) {
    mem_thaw(a, n);
    memcpy((void *)(uintptr_t)a, v, n);
}
static uint32_t hash(uint32_t h, const char *s) {   // FNV-1a, each name with a bar after it
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return (h ^ '|') * 16777619u;
}

static int put_traveler(Cpu *c, uint64_t at, const Traveler *t, const Walk *to) {
    int way = to->way, point = (int)(way > 0 ? floorf(to->progress) : ceilf(to->progress));
    if (point < 0 || point >= t->points) return 0;
    if (point + way < 0 || point + way >= t->points) way = -way;   // the end of the route: the game turns there too
    if (point + way < 0 || point + way >= t->points) return 0;
    if (way == t->way && fabsf(to->progress - t->progress) < TRAVELER_OFF) return 0;
    if (!rt_call(c, MAIN + 0x1d73f2c, 3, at, (uint64_t)point, (uint64_t)(int64_t)way)) return 0;
    __uint128_t keep = c->v[0];
    uint32_t bits;
    memcpy(&bits, &to->progress, sizeof bits);
    c->v[0] = bits;
    rt_call(c, MAIN + 0x8a10f0, 1, at + offsetof(Traveler, point));
    c->v[0] = keep;
    float place[3];
    uint16_t flags = t->flags;
    if (coop_get(at + offsetof(Traveler, point), place, sizeof place)) put(at + offsetof(Traveler, place), place, sizeof place);
    coop_get(at + offsetof(Traveler, flags), &flags, sizeof flags);
    flags = (uint16_t)((flags & ~ON_ROUTE) | MOVED);
    put(at + offsetof(Traveler, flags), &flags, sizeof flags);
    return 1;
}

void coop_travelers_frame(Cpu *c, uint64_t manager) {
    static uint64_t next;
    static int busy;
    int role = coop_world_role();
    uint64_t now = plat_now_ms();
    if (!role || now < __atomic_load_n(&next, __ATOMIC_RELAXED) || __atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&next, now + LOOK_MS, __ATOMIC_RELAXED);
    static Traveler t[TRAVELERS];
    static Walks mine, ref;
    int n = (int)coop_get32(manager + 0x70), follow = 0;
    uint64_t at = coop_get64(manager + 0x78);
    if (n <= 0 || n > TRAVELERS || !coop_object(at) || !coop_get(at, t, sizeof *t * (size_t)n)) goto out;
    memset(&mine, 0, sizeof mine);
    mine.count = n, mine.list = 2166136261u;
    for (int i = 0; i < n; i++) {
        char name[48] = "";   // counted only at an aligned address and up to 47 letters: what every version's list goes by
        if (coop_object(t[i].name)) coop_get(t[i].name, name, sizeof name - 1);
        for (char *s = name; *s; s++) if (*s < 0x20 || *s > 0x7e) *s = 0;
        mine.list = hash(mine.list, name);
        Walk *w = &mine.walk[i];
        w->progress = t[i].progress, w->way = t[i].way < 0 ? -1 : 1;
        w->known = !(t[i].flags & HAS_ACTOR) && t[i].actor == -1 && isfinite(t[i].progress);
    }
    plat_mutex_lock(&lock);
    my_walks = mine;
    if (walks_came && role == 2) ref = ref_walks, follow = 1;
    walks_came = 0;
    plat_mutex_unlock(&lock);
    if (follow && ref.list != mine.list) {
        static int told;
        if (!told++) rt_log("coop: travelers: the other game has other travelers (a mod?): not followed");
        follow = 0;
    }
    int moved = 0;
    for (int i = 0; follow && i < n; i++)
        if (ref.walk[i].known && mine.walk[i].known) t[i].way = mine.walk[i].way, moved += put_traveler(c, at + sizeof *t * (size_t)i, &t[i], &ref.walk[i]);
    static uint64_t told_at;
    if (moved && (!told_at || now - told_at > 60000)) told_at = now, rt_log("coop: travelers: %d put where the others have them", moved);
out:
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

typedef struct { uint64_t info, unknown[8], mover, placement; uint32_t flags, unknown2; uint64_t unknown3; } Dragon;
_Static_assert(sizeof(Dragon) == 0x68 && offsetof(Dragon, mover) == 0x48 && offsetof(Dragon, flags) == 0x58, "the game's dragon");
typedef struct { float rot[9], place[3]; } Fly;

static float apart(const Flight *a, const Flight *b) {
    float x = a->m[3] - b->m[3], y = a->m[7] - b->m[7], z = a->m[11] - b->m[11];
    return sqrtf(x * x + y * y + z * z);
}

// Where a dragon flies, 1 when that can be said; *free: this game may move it.
static int flight_of(const Dragon *d, Flight *f, int *is_free) {
    Fly fly;
    uint32_t forbid = coop_get32(d->info + 0x5c), key = coop_get32(d->info + 0x60);
    uint64_t state = coop_get64(d->mover + 0x18), actor = coop_get64(d->placement + 0x20) & ~3ull;
    if (!coop_object(d->info) || !key || !coop_object(d->mover) || !coop_object(state) || !coop_get(state, &fly, sizeof fly)) return 0;
    if (!(d->flags & 1) || d->flags & 0x40 || (forbid && game_flag_get(forbid) > 0)) return 0;
    f->key = key;
    for (int r = 0; r < 3; r++) memcpy(&f->m[r * 4], &fly.rot[r * 3], 12), f->m[r * 4 + 3] = fly.place[r];
    *is_free = !(d->flags & 4) && !(coop_object(actor) && coop_get32(actor + 0x24) == 4);
    return 1;
}

static void put_dragon(Cpu *c, uint64_t at, const Dragon *d, const Flight *to) {
    static float m[12];
    static Fly rail;
    memcpy(m, to->m, sizeof m);
    rt_call(c, MAIN + 0x1c6940c, 2, at, (uint64_t)(uintptr_t)m);
    // It lands near its rail, not on it, and may then hang in the air: so onto the rail, as the game does at a load. One
    // that an event flies elsewhere has no rail this near.
    uint64_t data = coop_get64(d->mover + 0x30), state = coop_get64(d->mover + 0x18);
    uint8_t closed = 0;
    if (!coop_object(data) || !coop_get(data + 0x41, &closed, 1) || !closed || !coop_object(state)) return;
    rt_call(c, MAIN + 0x5f3280, 3, d->mover + 0x28, (uint64_t)(uintptr_t)rail.place, (uint64_t)(uintptr_t)rail.rot);
    float x = rail.place[0] - m[3], y = rail.place[1] - m[7], z = rail.place[2] - m[11];
    if (x * x + y * y + z * z < 1) put(state, &rail, sizeof rail);
}

void coop_dragons_frame(Cpu *c, uint64_t manager) {
    static int busy;
    static uint64_t next;
    int role = coop_world_role();
    uint64_t now = plat_now_ms();
    if (!role || (now < __atomic_load_n(&next, __ATOMIC_RELAXED) && !(role == 2 && __atomic_load_n(&flights_came, __ATOMIC_RELAXED))) ||
        __atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&next, now + LOOK_MS / 4, __ATOMIC_RELAXED);
    Dragon d[DRAGONS];
    Flight mine[DRAGONS] = {{0}}, ref[DRAGONS];
    int n = (int)coop_get32(manager + 0x30), is_free[DRAGONS] = {0}, follow = 0;
    uint64_t at = coop_get64(manager + 0x38);
    if (n <= 0 || n > DRAGONS || !coop_object(at) || !coop_get(at, d, sizeof *d * (size_t)n)) goto out;
    for (int i = 0; i < n; i++) if (!flight_of(&d[i], &mine[i], &is_free[i])) mine[i].key = 0;
    plat_mutex_lock(&lock);
    memcpy(my_flights, mine, sizeof mine);
    if (flights_came && role == 2) memcpy(ref, ref_flights, sizeof ref), follow = 1;
    __atomic_store_n(&flights_came, 0, __ATOMIC_RELAXED);
    plat_mutex_unlock(&lock);
    for (int i = 0; follow && i < n; i++)
        for (int k = 0; k < DRAGONS; k++) {
            if (!mine[i].key || !is_free[i] || ref[k].key != mine[i].key || apart(&ref[k], &mine[i]) < DRAGON_OFF) continue;
            put_dragon(c, at + sizeof *d * (size_t)i, &d[i], &ref[k]);
            rt_log("coop: dragon %08x put where the others have it, %.0f m away", mine[i].key, (double)apart(&ref[k], &mine[i]));
        }
out:
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

size_t coop_travelers_lines(char *out, size_t cap, int at_once) {
    static uint64_t next;
    uint64_t now = plat_now_ms();
    size_t n = 0;
    plat_mutex_lock(&lock);
    if (at_once || now >= next) {
        if (!at_once) next = now + SAY_MS;
        if (my_walks.count && cap > 64) {
            n = (size_t)snprintf(out, cap, "K n %08x %d", my_walks.list, my_walks.count);
            for (int i = 0; i < my_walks.count && n + 32 < cap; i++)
                if (my_walks.walk[i].known) n += (size_t)snprintf(out + n, cap - n, " %d:%.2f:%d", i, (double)my_walks.walk[i].progress, my_walks.walk[i].way);
            out[n++] = '\n';
        }
        for (const Flight *f = my_flights; f < my_flights + DRAGONS; f++) {
            if (!f->key || n + 240 >= cap) continue;
            n += (size_t)snprintf(out + n, cap - n, "K d %08x", f->key);
            for (int i = 0; i < 12; i++) n += (size_t)snprintf(out + n, cap - n, i % 4 == 3 ? " %.1f" : " %.4f", (double)f->m[i]);
            out[n++] = '\n';
        }
    }
    plat_mutex_unlock(&lock);
    return n;
}

int coop_travelers_line(const char *line) {
    char *end;
    if (!strncmp(line, "K n ", 4)) {
        Walks w = {.list = (uint32_t)strtoul(line + 4, &end, 16)};
        w.count = (int)strtol(end, &end, 10);
        int i, way, used;
        float progress;
        for (; sscanf(end, " %d:%f:%d%n", &i, &progress, &way, &used) == 3; end += used)
            if (i >= 0 && i < TRAVELERS && isfinite(progress)) w.walk[i] = (Walk){progress, way < 0 ? -1 : 1, 1};
        plat_mutex_lock(&lock);
        ref_walks = w, walks_came = 1;
        plat_mutex_unlock(&lock);
        return 1;
    }
    if (!strncmp(line, "K d ", 4)) {
        Flight f = {.key = (uint32_t)strtoul(line + 4, &end, 16)};
        for (int i = 0; i < 12; i++) {
            const char *s = end;
            f.m[i] = strtof(s, &end);
            if (end == s || !isfinite(f.m[i])) return 1;
        }
        plat_mutex_lock(&lock);
        int k = 0;
        while (k < DRAGONS && ref_flights[k].key && ref_flights[k].key != f.key) k++;
        if (f.key && k < DRAGONS) ref_flights[k] = f, __atomic_store_n(&flights_came, 1, __ATOMIC_RELAXED);
        plat_mutex_unlock(&lock);
        return 1;
    }
    return 0;
}

int coop_roaming_dragon(const char *name) { return !strncmp(name, "Enemy_Dragon_", 13) && strncmp(name + 13, "Darkness", 8); }
