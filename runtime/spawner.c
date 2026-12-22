// The actor spawner: makes enemies, weapons, materials, Zonai devices, animals and objects in front of Link with the
// game's own ActorMgr::requestCreateActorAsync, optionally with the gear and fuse a placed actor of the map carries,
// and takes them away again with BaseProc::requestDelete. The Cheats tab's Spawn group (ui/cheats_tab.cpp
// spawn_rows) picks the actor and its options, the spawn-again key (input.c, TOTK_SPAWN_AGAIN_KEY / _PAD) repeats the
// last spawn, and the input script's SPAWN line asks for one by name (input.c script_load).
//
// The list. tools/make_spawn_list.py writes spawn-list.tsv into the install from the player's own RomFS: the actors the
// game names in its item, picture book and horse messages that have an actor pack, by category, with those names. That
// keeps out the test, manager and placement-only actors that do nothing or crash on their own. A name typed into the
// menu's Actor name row is spawned as typed when the list does not know it: that is the way to everything else, and
// the player's choice.
//
// The calls, on the game thread that reads the pad (ov_input.c npad_states), as the free camera's teleport and the
// quick save do: the menu and the key only queue a request. Addresses (1.2.1 / 1.4.3 main+):
//   - ActorMgr::requestCreateActorAsync 0xAB92CC / 0x599670 and the ActorMgr instance 0x4722920 / 0x3AD7450. The 1.2.1
//     pair and the call's arguments are those of the MIT-licensed totk-mods by HanSoloBlaster and afiaka87 (bivouac
//     ActorRuntime.cpp requestSpawn, cryonis CryonisWorld.cpp spawnPillar); both versions' create call and the 1.4.3
//     instance come from the per-version symbol table inside the Dream Home Limit++ 2.0 module (recomp/dream_home.py),
//     which names ActorMgr_requestCreateActorAsync and sActorMgrPtrPtr for every game version.
//     bool create(ActorMgr *, const char *const *name, const CreateArg *, BaseProcHandle * (NULL), u32 priority (1),
//                 NULL, NULL, NULL, bool (false), u32 *result, PreActor **preactor): the last three on the stack.
//     CreateArg (0x98 bytes): position at +0x00, 3x3 rotation rows at +0x0C, scale at +0x30, a name ("") at +0x40, the
//     property overrides at +0x58 (below) and flags 7 at +0x90. The actor shows up at [preactor + 0x20] once made.
//   - BaseProc::requestDelete(actor, reason 0) 0x83AA68 / 0x63BAA8. The 1.2.1 address is the totk-mods' (cryonis
//     Totk121Offsets.hpp kBaseProcRequestDelete); the 1.4.3 one was found by matching its callers in both
//     versions and checked by hand: the same state test (+0x24 in 7..11), flag test (+0x28 bit 17) and reason
//     mask (0x159).
//   - The property overrides (the game's OverwriteParam, the same table the map's placed actors carry their "Dynamic"
//     values in): a count of 32 at +0, a pointer to the entries at +8 (the table's +0x18), the number used at +0x10;
//     entries of 0xC8 bytes: the type at +0 (1 a string pointer, 2 an int), a pointer to the key at +8 (the entry's
//     inline 0x80-byte buffer at +0x14, its size at +0x10) and the value at +0x98. That is the layout the game's
//     OverwriteParam::setInt (1.2.1 0xD4270C, 1.4.3 0xAF2B90) and its inlined string setter (1.2.1 0xD41BF0, for
//     Equipment_Attachment) write; the spawner writes the entries itself, so no setter address is needed. The keys:
//     EquipmentUser_Weapon / _Shield / _Bow and EquipmentUser_Attachment_Weapon (an enemy's gear and the fuse on its
//     weapon) and Equipment_Attachment (the fuse of a weapon spawned on the ground).
//
// Every argument the game reads sits in this file's static storage, which outlives the request: the actor and gear
// names in an append-only pool (the game may keep a name's pointer), the argument and overrides in a ring of 32 slots
// that a request reuses only after 31 more. The spawner remembers the actors it made (up to 128) to take them away;
// before the delete it checks that the pointer still holds an actor of the name it made, since the game frees actors
// on its own (killed, picked up, out of range).
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "garments.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"
#include "spawner.h"

typedef struct {
    uint64_t create, manager, remove;
} Game;
static const Game g121 = {0xAB92CC, 0x4722920, 0x83AA68}, g143 = {0x599670, 0x3AD7450, 0x63BAA8};
static const Game *game(void) { return rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : 0; }

int spawner_supported(void) { return game() != 0; }

// ---- the list (spawn-list.tsv)

#define MAX_CATEGORIES 16
typedef struct {
    char id[24];
    int n, cap;
    const char **actors, **names;
} Category;
static Category cats[MAX_CATEGORIES];
static int ncats, list_state;   // 0 not read yet, 1 read (or missing)
static PlatMutex list_lock = PLAT_MUTEX_INIT;

static char *dup_str(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

static void list_load(void) {
    plat_mutex_lock(&list_lock);
    if (list_state) {
        plat_mutex_unlock(&list_lock);
        return;
    }
    list_state = 1;
    // Next to totk.exe (an install, or a build folder with a copy), else next to romfs-index.bin (TOTK_ROMFS_INDEX)
    char path[2200];
    FILE *f = NULL;
    if (plat_exe_path(path, sizeof path - 32)) {
        char *sep = plat_last_sep(path);
        strcpy(sep ? sep + 1 : path, "spawn-list.tsv");
        f = fopen(path, "rb");
    }
    if (!f) {
        romfs_install_file("spawn-list.tsv", path, sizeof path);
        f = path[0] ? fopen(path, "rb") : NULL;
    }
    if (!f) {
        rt_log("spawner: no %s (made by the setup); only typed actor names can be spawned", path);
        plat_mutex_unlock(&list_lock);
        return;
    }
    char line[512];
    int total = 0;
    while (fgets(line, sizeof line, f)) {
        char *cat = line, *actor = strchr(cat, '\t'), *name = actor ? strchr(actor + 1, '\t') : NULL;
        if (!name) continue;
        *actor++ = 0, *name++ = 0;
        name[strcspn(name, "\r\n")] = 0;
        if (!*actor || strlen(actor) >= 64 || !*name) continue;
        int c = 0;
        while (c < ncats && strcmp(cats[c].id, cat)) c++;
        if (c == ncats) {
            if (ncats == MAX_CATEGORIES || strlen(cat) >= sizeof cats[0].id) continue;
            snprintf(cats[ncats++].id, sizeof cats[0].id, "%s", cat);
        }
        Category *k = &cats[c];
        if (k->n == k->cap) {
            int cap = k->cap ? k->cap * 2 : 64;
            const char **a = realloc(k->actors, cap * sizeof *a), **n = a ? realloc(k->names, cap * sizeof *n) : NULL;
            if (!a || !n) {
                if (a) k->actors = a;
                break;
            }
            k->actors = a, k->names = n, k->cap = cap;
        }
        const char *a = dup_str(actor), *n = dup_str(name);
        if (!a || !n) break;
        k->actors[k->n] = a, k->names[k->n] = n, k->n++, total++;
    }
    fclose(f);
    rt_log("spawner: %d actors in %d categories from %s", total, ncats, path);
    plat_mutex_unlock(&list_lock);
}

int spawner_list_ready(void) {
    list_load();
    return ncats > 0;
}
int spawner_category_count(void) {
    list_load();
    return ncats;
}
const char *spawner_category(int c) { return c >= 0 && c < ncats ? cats[c].id : ""; }
int spawner_item_count(int c) { return c >= 0 && c < ncats ? cats[c].n : 0; }
const char *spawner_item_actor(int c, int i) { return c >= 0 && c < ncats && i >= 0 && i < cats[c].n ? cats[c].actors[i] : ""; }
const char *const *spawner_item_names(int c) { return c >= 0 && c < ncats ? cats[c].names : NULL; }

const char *spawner_find(const char *typed) {
    list_load();
    for (int c = 0; c < ncats; c++)
        for (int i = 0; i < cats[c].n; i++)
            if (!strcasecmp(cats[c].actors[i], typed) || !strcasecmp(cats[c].names[i], typed)) return cats[c].actors[i];
    return NULL;
}

// ---- names the game reads: an append-only pool, so every pointer handed to the game stays valid

static char pool[64 * 1024];
static size_t pool_used;

// Under req_lock. The pooled copy of s ("" for an empty s), or NULL when the pool is full.
static const char *intern(const char *s) {
    if (!*s) return "";
    for (size_t at = 0; at < pool_used; at += strlen(pool + at) + 1)
        if (!strcmp(pool + at, s)) return pool + at;
    size_t n = strlen(s) + 1;
    if (pool_used + n > sizeof pool) return NULL;
    memcpy(pool + pool_used, s, n);
    pool_used += n;
    return pool + pool_used - n;
}

// ---- requests (menu, key, script) and the actors made

typedef struct {
    const char *actor, *weapon, *shield, *bow, *fuse;   // pooled
    int count;
    float distance;
} Request;
#define QUEUE 8
static Request queue[QUEUE], last;
static int queued, have_last, remove_asked;
static PlatMutex req_lock = PLAT_MUTEX_INIT;
static struct { int code, n; unsigned result; const char *actor; } st;

typedef struct {
    uint64_t preactor, actor, asked_ns;
    const char *name;
} Made;
#define MADE 128
static Made made[MADE];

// Under req_lock: the result the menu shows, also logged
static void set_status(int code, int n, unsigned result, const char *actor) {
    st.code = code, st.n = n, st.result = result, st.actor = actor;
    static const char *const what[] = {"", "made", "the game made none", "no save is loaded", "took away",
                                       "the game has no actor manager now"};
    rt_log("spawner: %s %s: %d (result %u)", actor ? actor : "", what[code], n, result);
}

static int valid_name(const char *s) {
    size_t n = strlen(s);
    if (!n || n >= 64) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)s[i]) && s[i] != '_') return 0;
    return 1;
}

static int request(const char *actor, const SpawnGear *gear, int count);

int spawner_request(const char *actor, const SpawnGear *gear) { return request(actor, gear, -1); }

int spawner_command(const char *line) {
    char actor[64] = "", word[96];
    SpawnGear gear = {0};
    int count = -1, at = 0, n = 0;
    if (sscanf(line, "%63s%n", actor, &n) != 1) return 0;
    if (!strcmp(actor, "remove")) {   // SPAWN remove: Take away spawned actors
        spawner_remove_all();
        return 1;
    }
    for (at = n; sscanf(line + at, "%95s%n", word, &n) == 1; at += n) {
        char *v = strchr(word, '=');
        if (!v) return 0;
        *v++ = 0;
        char *to = !strcmp(word, "weapon") ? gear.weapon : !strcmp(word, "shield") ? gear.shield
                 : !strcmp(word, "bow") ? gear.bow : !strcmp(word, "fuse") ? gear.fuse : NULL;
        if (to) snprintf(to, sizeof gear.weapon, "%s", v);
        else if (!strcmp(word, "count")) count = atoi(v);
        else return 0;
    }
    return request(actor, &gear, count);
}

// count: below 0 for the setting's (TOTK_SPAWN_COUNT)
static int request(const char *actor, const SpawnGear *gear, int count) {
    if (!game() || !actor) return 0;
    const char *known = spawner_find(actor);
    if (known) actor = known;
    if (!valid_name(actor)) return 0;
    SpawnGear none = {0};
    if (!gear) gear = &none;
    const char *g[4] = {gear->weapon, gear->shield, gear->bow, gear->fuse};
    for (int i = 0; i < 4; i++)
        if (g[i][0] && !valid_name(g[i])) return 0;
    if (count < 0) count = cfg_int("TOTK_SPAWN_COUNT");
    int distance = cfg_int("TOTK_SPAWN_DISTANCE");
    Request r = {.count = count < 1 ? 1 : count > 20 ? 20 : count,
                 .distance = (float)(distance < 1 ? 1 : distance > 30 ? 30 : distance)};
    plat_mutex_lock(&req_lock);
    int ok = queued < QUEUE && (r.actor = intern(actor)) && (r.weapon = intern(g[0])) && (r.shield = intern(g[1])) &&
             (r.bow = intern(g[2])) && (r.fuse = intern(g[3]));
    if (ok) {
        queue[queued++] = r;
        last = r, have_last = 1;
    }
    plat_mutex_unlock(&req_lock);
    return ok;
}

int spawner_again(void) {
    plat_mutex_lock(&req_lock);
    int ok = have_last && queued < QUEUE;
    if (ok) queue[queued++] = last;
    plat_mutex_unlock(&req_lock);
    return ok;
}

void spawner_remove_all(void) { __atomic_store_n(&remove_asked, 1, __ATOMIC_RELEASE); }

static uint64_t read_ptr(uint64_t a) {
    uint64_t v = 0;
    return a && plat_mem_read(a, &v, 8) ? v : 0;
}

// 1 when actor still holds an actor named name (its name pointer at +0x218)
static int is_actor(uint64_t actor, const char *name) {
    char got[64] = {0};
    uint64_t p = read_ptr(actor + 0x218);
    if (!p || !plat_mem_read(p, got, sizeof got - 1)) return 0;
    return !strcmp(got, name);
}

int spawner_alive(void) {
    int n = 0;
    plat_mutex_lock(&req_lock);
    for (int i = 0; i < MADE; i++)
        if (made[i].name && (made[i].preactor || is_actor(made[i].actor, made[i].name))) n++;
    plat_mutex_unlock(&req_lock);
    return n;
}

int spawner_status(int *n, unsigned *result, char *actor, unsigned cap) {
    plat_mutex_lock(&req_lock);
    int code = st.code;
    *n = st.n, *result = st.result;
    snprintf(actor, cap, "%s", st.actor ? st.actor : "");
    plat_mutex_unlock(&req_lock);
    return code;
}

// ---- the game thread

typedef struct {
    _Alignas(16) uint8_t arg[0x100];
    _Alignas(16) uint8_t over[0x1918];
} Slot;
static Slot ring[32];
static unsigned ring_next;

static void over_init(uint8_t *o) {
    memset(o, 0, 0x1918);
    *(uint32_t *)o = 32;
    *(uint64_t *)(o + 8) = (uint64_t)(uintptr_t)(o + 0x18);
    for (int i = 0; i < 32; i++) {
        uint8_t *e = o + 0x18 + 0xc8 * i;
        *(uint64_t *)(e + 8) = (uint64_t)(uintptr_t)(e + 0x14);
        *(uint32_t *)(e + 0x10) = 0x80;
    }
}

// One override: type 1 a string (value: its pooled pointer), 2 an int
static void over_add(uint8_t *o, const char *key, int type, uint64_t value) {
    uint32_t n = *(uint32_t *)(o + 0x10);
    if (n >= 32) return;
    uint8_t *e = o + 0x18 + 0xc8 * n;
    snprintf((char *)(e + 0x14), 0x80, "%s", key);
    if (type == 2) *(int32_t *)(e + 0x98) = (int32_t)value;
    else *(uint64_t *)(e + 0x98) = value;
    *(uint32_t *)e = (uint32_t)type;
    *(uint32_t *)(o + 0x10) = n + 1;
}

#define STR(s) ((uint64_t)(uintptr_t)(s))

// Under req_lock: makes r.count actors in front of Link (actor at player), side by side, facing him
static void make(Cpu *c, const Game *g, uint64_t player, const Request *r) {
    float pos[3], rot[9];
    if (!plat_mem_read(player + 0x2b4, pos, sizeof pos) || !plat_mem_read(player + 0x2c0, rot, sizeof rot)) return;
    for (int i = 0; i < 9; i++)
        if (!isfinite(rot[i]) || fabsf(rot[i]) > 2.f) return;
    uint64_t manager = read_ptr(MOD_MAIN_BASE + g->manager);
    if (!manager) {
        set_status(SPAWN_NO_MANAGER, 0, 0, r->actor);
        return;
    }
    // Link's facing is his rotation's third column, his right the first; the actors are turned half way round so they
    // face him (the same two columns negated)
    float fwd[3] = {rot[2], rot[5], rot[8]}, side[3] = {rot[0], rot[3], rot[6]};
    float facing[9] = {-rot[0], rot[1], -rot[2], -rot[3], rot[4], -rot[5], -rot[6], rot[7], -rot[8]};
    int weapon_itself = !strncmp(r->actor, "Weapon_", 7);
    int made_n = 0;
    uint32_t result = 0;
    for (int k = 0; k < r->count; k++) {
        Slot *s = &ring[ring_next++ % 32];
        memset(s->arg, 0, sizeof s->arg);
        float off = ((float)k - (float)(r->count - 1) * 0.5f) * 1.5f, *p = (float *)s->arg;
        for (int a = 0; a < 3; a++) p[a] = pos[a] + fwd[a] * r->distance + side[a] * off;
        p[1] += 0.5f;   // a little above the ground, so nothing starts inside it
        memcpy(s->arg + 0x0c, facing, sizeof facing);
        float one[3] = {1, 1, 1};
        memcpy(s->arg + 0x30, one, sizeof one);
        *(uint64_t *)(s->arg + 0x40) = STR("");
        *(uint8_t *)(s->arg + 0x90) = 7;
        over_init(s->over);
        if (*r->weapon) over_add(s->over, "EquipmentUser_Weapon", 1, STR(r->weapon));
        if (*r->shield) over_add(s->over, "EquipmentUser_Shield", 1, STR(r->shield));
        if (*r->bow) over_add(s->over, "EquipmentUser_Bow", 1, STR(r->bow));
        if (*r->fuse)
            over_add(s->over, weapon_itself ? "Equipment_Attachment" : "EquipmentUser_Attachment_Weapon", 1, STR(r->fuse));
        if (*(uint32_t *)(s->over + 0x10)) *(uint64_t *)(s->arg + 0x58) = STR(s->over);
        // The call on a scratch frame below the guest's sp: the three stack arguments at +0, the result and the preactor
        // at +0x40 and +0x48, the name's pointer at +0x50. Every register is put back afterwards.
        Cpu keep = *c;
        uint64_t sp = (c->sp - 0x400) & ~15ull;
        uint64_t *stack = (uint64_t *)(uintptr_t)sp;
        memset(stack, 0, 0x60);
        stack[1] = sp + 0x40, stack[2] = sp + 0x48;
        stack[10] = STR(r->actor);
        c->sp = sp;
        int ok = (int)(rt_call(c, MOD_MAIN_BASE + g->create, 8, manager, sp + 0x50, STR(s->arg), 0ull, 1ull, 0ull, 0ull,
                               0ull) & 1);
        result = *(uint32_t *)(uintptr_t)(sp + 0x40);
        uint64_t preactor = stack[9];
        *c = keep;
        if (!ok || !preactor) continue;
        made_n++;
        int slot = -1, oldest = 0;   // a free place, else the oldest
        for (int i = 0; i < MADE && slot < 0; i++) {
            if (!made[i].name) slot = i;
            else if (made[i].asked_ns < made[oldest].asked_ns) oldest = i;
        }
        if (slot < 0) slot = oldest;
        made[slot] = (Made){preactor, 0, plat_now_ns(), r->actor};
    }
    if (made_n) set_status(SPAWN_MADE, made_n, 0, r->actor);
    else set_status(SPAWN_REFUSED, 0, result, r->actor);
}

// Under req_lock: the made actors that have appeared, and those that never will
static void follow_made(void) {
    uint64_t now = plat_now_ns();
    for (int i = 0; i < MADE; i++) {
        Made *m = &made[i];
        if (!m->name || !m->preactor) continue;
        uint64_t a = read_ptr(m->preactor + 0x20);
        if (a && is_actor(a, m->name)) m->actor = a, m->preactor = 0;
        else if (now - m->asked_ns > 20000000000ull) {
            rt_log("spawner: %s never appeared", m->name);
            m->name = NULL;
        }
    }
}

// Under req_lock
static void remove_made(Cpu *c, const Game *g) {
    int n = 0;
    for (int i = 0; i < MADE; i++) {
        Made *m = &made[i];
        if (m->name && !m->preactor && is_actor(m->actor, m->name)) {
            Cpu keep = *c;
            c->sp = (c->sp - 0x400) & ~15ull;
            n += (int)(rt_call(c, MOD_MAIN_BASE + g->remove, 2, m->actor, 0ull) & 1);
            *c = keep;
        }
        if (!m->preactor) m->name = NULL;   // an actor still being made stays, to be taken away next time
    }
    set_status(SPAWN_REMOVED, n, 0, NULL);
}

void spawner_guest(Cpu *c) {
    const Game *g = game();
    if (!g) return;
    int removing = __atomic_load_n(&remove_asked, __ATOMIC_ACQUIRE);
    if (!queued && !removing) {
        int any = 0;
        for (int i = 0; i < MADE && !any; i++) any = made[i].name && made[i].preactor;
        if (!any) return;
    }
    plat_mutex_lock(&req_lock);
    follow_made();
    if (removing) {
        __atomic_store_n(&remove_asked, 0, __ATOMIC_RELEASE);
        remove_made(c, g);
    }
    if (queued) {
        Request r = queue[0];
        memmove(queue, queue + 1, (size_t)(--queued) * sizeof *queue);
        uint64_t player = frame_player_actor();
        if (!player || frame_step_world_us() < 0) set_status(SPAWN_NO_SAVE, 0, 0, r.actor);
        else make(c, g, player, &r);
    }
    plat_mutex_unlock(&req_lock);
}
