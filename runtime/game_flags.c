// The game's saved state (GameData) in memory, 1.4.3 (game_flags.h).
//
// The game keeps one table per kind of value, 0x60 bytes apart inside its GameData manager. A table's header is five
// words: a vtable, the number of entries (low half), the entries, a hash map, and the map's size (high half). The map is
// open addressed: pairs (name hash, entry number), a name's place hash % size or the next free one after it. The very
// first entry has number 0, so only the pair (0, 0) is a hole. Every entry starts with its own vtable, which tells the
// size of an entry: the distance to the next one.
//
// Each value is stored twice: the one the game works with, and the one the next save writes. kKinds says where both are.
//
// Reading guest memory costs a system call, and a name's search several. So where a flag was found is remembered; the
// tables stay where they are as long as the manager does, and that is checked on every use.
#include "game_flags.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_game.h"
#include "host.h"
#include "platform/platform.h"

#define MANAGER_AT 0x7003ad66b0ull     // the main module's pointer to the manager
#define BOOL_VTABLE 0x70039403d0ull    // proves that the pointer leads to one
enum { TABLES = 8, TABLE_STEP = 0x60, MOST = 200000 };

typedef enum { F_BOOL, F_INT, F_FLOAT, F_ENUM, F_VEC3, F_STR64, F_INTS, F_ENUMS, F_VEC2S, F_VEC3S, F_STRS, KINDS } Kind;

// A plain value lies inside its entry at live / saved. Texts and arrays are elsewhere: a text's address is the word
// there, an array has its element count there and the elements' address in the next word.
typedef struct { char letter; uint8_t table, elem, array, pointer; uint16_t entry, live, saved, text; } Layout;
static const Layout kKinds[KINDS] = {
    [F_BOOL] = {'B', 0, 1, .entry = 24, .live = 22, .saved = 23},
    [F_INT] = {'I', 2, 4, .entry = 40, .live = 28, .saved = 32},
    [F_INTS] = {'i', 3, 4, .array = 1, .entry = 64, .live = 0x20, .saved = 0x30},
    [F_FLOAT] = {'F', 4, 4, .entry = 40, .live = 28, .saved = 32},
    [F_ENUM] = {'E', 6, 4, .entry = 56, .live = 28, .saved = 32},
    [F_ENUMS] = {'e', 7, 4, .array = 1, .live = 0x20, .saved = 0x30},
    [F_VEC2S] = {'2', 9, 8, .array = 1, .live = 0x28, .saved = 0x38},
    [F_VEC3] = {'V', 10, 12, .entry = 64, .live = 0x24, .saved = 0x30},
    [F_VEC3S] = {'3', 11, 12, .array = 1, .live = 0x28, .saved = 0x38},
    [F_STR64] = {'S', 16, 64, .pointer = 1, .entry = 264, .live = 0x68, .saved = 0xb8},
    [F_STRS] = {'s', 17, 0x50, .array = 1, .entry = 144, .live = 0x70, .saved = 0x80, .text = 0xc},
};

typedef struct { uint64_t entries, map; uint32_t count, slots, entry; int state; } Table;   // state: 1 found, -1 not as expected
typedef struct { uint32_t hash, kind1; uint64_t entry; } Known;   // kind1: the kind + 1, 0 an empty place
enum { KNOWN = 8192 };

static struct {
    PlatMutex lock;
    uint64_t manager;
    Table table[KINDS];
    Known known[KNOWN];
} S = {.lock = PLAT_MUTEX_INIT};

static int peek(uint64_t at, void *out, size_t n) { return at && plat_mem_read(at, out, n); }

static int poke(uint64_t at, const void *value, size_t n) {
    if (!at || !plat_mem_readable(at, n)) return 0;
    if (n == 4) *(volatile uint32_t *)(uintptr_t)at = *(const uint32_t *)value;   // in one piece: the game reads it meanwhile
    else memcpy((void *)(uintptr_t)at, value, n);
    return 1;
}

static uint32_t turn(uint32_t x, int by) { return x << by | x >> (32 - by); }

uint32_t game_flag_hash(const char *name) {   // MurmurHash3, 32 bits, seed 0
    size_t left = strlen(name), size = left;
    uint32_t h = 0;
    while (left) {
        uint32_t word = 0;
        size_t take = left < 4 ? left : 4;
        for (size_t i = 0; i < take; i++) word |= (uint32_t)(uint8_t)name[i] << 8 * i;
        h ^= turn(word * 0xcc9e2d51u, 15) * 0x1b873593u;
        if (take == 4) h = turn(h, 13) * 5 + 0xe6546b64u;
        name += take, left -= take;
    }
    h ^= (uint32_t)size;
    h = (h ^ h >> 16) * 0x85ebca6bu;
    h = (h ^ h >> 13) * 0xc2b2ae35u;
    return h ^ h >> 16;
}

// ---- finding an entry (all with the lock held)

static int manager_ready(void) {
    uint64_t at = 0, vtable = 0;
    if (!RT_V143 || !peek(MANAGER_AT, &at, 8) || !at) return 0;
    if (at == S.manager) return 1;
    if (!peek(at + TABLES, &vtable, 8) || vtable != BOOL_VTABLE) return 0;
    memset(S.table, 0, sizeof S.table);
    memset(S.known, 0, sizeof S.known);
    S.manager = at;
    return 1;
}

static const Table *table_of(Kind kind) {
    Table *t = &S.table[kind];
    if (!manager_ready()) return NULL;
    if (t->state) return t->state > 0 ? t : NULL;
    struct { uint64_t vtable; uint32_t count, pad; uint64_t entries, map; uint32_t pad2, slots; } head;
    if (!peek(S.manager + TABLES + (uint64_t)TABLE_STEP * kKinds[kind].table, &head, sizeof head) || !head.count) return NULL;   // not filled yet
    uint32_t want = kKinds[kind].entry, size = 0;
    int ok = head.vtable >> 32 == 0x70 && head.count <= MOST && head.slots >= head.count && head.slots <= 4 * MOST && head.entries && head.map;
    if (ok && head.count == 1) size = want ? want : 8;   // nothing to measure against, and no second entry to miss
    else if (ok) {
        uint64_t word[65] = {0};
        size_t bytes = want ? want + 8u : sizeof word;
        if (peek(head.entries, word, bytes))
            for (uint32_t i = 1; i < bytes / 8 && !size; i++)
                if (word[i] == word[0]) size = 8 * i;
    }
    if (!size || (want && size != want)) {
        rt_log("flags: table %c is not laid out as 1.4.3 has it (entries of %u bytes); its values are left alone", kKinds[kind].letter, size);
        t->state = -1;
        return NULL;
    }
    *t = (Table){head.entries, head.map, head.count, head.slots, size, 1};
    if (kind == F_BOOL) rt_log("flags: %u on/off flags found", t->count);
    return t;
}

static uint64_t entry_of(Kind kind, uint32_t hash) {   // 0 when there is none
    const Table *t = table_of(kind);
    if (!t) return 0;
    Known *k = &S.known[(hash ^ hash >> 13 ^ (uint32_t)kind * 977u) % KNOWN];
    if (k->hash == hash && k->kind1 == kind + 1u) return k->entry;
    uint32_t pair[16][2], slot = hash % t->slots;
    for (uint32_t seen = 0; seen < t->slots;) {
        uint32_t n = t->slots - slot < 16 ? t->slots - slot : 16;   // up to the end of the map, then from its start
        if (!peek(t->map + 8ull * slot, pair, 8ull * n)) return 0;
        for (uint32_t i = 0; i < n; i++) {
            if (!pair[i][0] && !pair[i][1]) return 0;
            if (pair[i][0] != hash) continue;
            if (pair[i][1] >= t->count) return 0;
            *k = (Known){hash, kind + 1u, t->entries + (uint64_t)t->entry * pair[i][1]};
            return k->entry;
        }
        seen += n, slot = (slot + n) % t->slots;
    }
    return 0;
}

// Where element i of a flag is (i 0 for a single value), the running or the saved one; how many there are.
static uint64_t place(Kind kind, uint32_t hash, int i, int saved, uint32_t *count) {
    const Layout *l = &kKinds[kind];
    uint64_t entry = entry_of(kind, hash), at = entry + (saved ? l->saved : l->live);
    uint32_t n = 1;
    if (!entry || i < 0) return 0;
    if (l->array) {
        struct { uint32_t count, pad; uint64_t first; } a;
        if (!peek(at, &a, sizeof a) || !a.first) return 0;
        n = a.count, at = a.first;
    } else if (l->pointer && !peek(at, &at, 8)) return 0;
    if (count) *count = n;
    return at && (uint32_t)i < n ? at + (uint64_t)l->elem * (uint32_t)i + l->text : 0;
}

static int get(Kind kind, uint32_t hash, int i, void *out, size_t n) {
    plat_mutex_lock(&S.lock);
    int ok = peek(place(kind, hash, i, 0, NULL), out, n);
    plat_mutex_unlock(&S.lock);
    return ok;
}

static int set(Kind kind, uint32_t hash, int i, const void *value, size_t n, int save_too) {
    plat_mutex_lock(&S.lock);
    int ok = poke(place(kind, hash, i, 0, NULL), value, n);
    if (ok && save_too) poke(place(kind, hash, i, 1, NULL), value, n);
    plat_mutex_unlock(&S.lock);
    return ok;
}

// ---- values

int game_flag_get(uint32_t hash) {
    uint8_t b;
    return get(F_BOOL, hash, 0, &b, 1) ? b != 0 : -1;
}
int game_int_get(uint32_t hash, int32_t *value) { return get(F_INT, hash, 0, value, 4); }
int game_float_get(uint32_t hash, float *value) { return get(F_FLOAT, hash, 0, value, 4); }
int game_vec3_get(uint32_t hash, float out[3]) { return get(F_VEC3, hash, 0, out, 12); }
int game_int_array_get(uint32_t hash, int i, int32_t *value) { return get(F_INTS, hash, i, value, 4); }

static int get_text(Kind kind, uint32_t hash, int i, char out[64]) {
    if (!get(kind, hash, i, out, 64)) return 0;
    out[63] = 0;
    return 1;
}
int game_str64_get(uint32_t hash, char out[64]) { return get_text(F_STR64, hash, 0, out); }
int game_str_array_get(uint32_t hash, int i, char out[64]) { return get_text(F_STRS, hash, i, out); }

int game_flag_set(uint32_t hash, int value) {
    int ok = set(F_BOOL, hash, 0, &(uint8_t){value != 0}, 1, 0);
    if (ok) rt_log("flags: %08x is now %d", hash, value != 0);
    return ok;
}
int game_enum_set(uint32_t hash, uint32_t value) { return set(F_ENUM, hash, 0, &value, 4, 0); }
int game_int_set(uint32_t hash, int32_t value) {
    int ok = set(F_INT, hash, 0, &value, 4, 1);
    if (ok) rt_log("flags: %08x is now %d", hash, value);
    return ok;
}
int game_vec3_set(uint32_t hash, const float value[3]) { return set(F_VEC3, hash, 0, value, 12, 1); }
int game_int_array_set(uint32_t hash, int i, int32_t value) { return set(F_INTS, hash, i, &value, 4, 1); }

static int set_text(Kind kind, uint32_t hash, int i, const char *text) {
    char all[64] = {0};   // the rest cleared: nothing of the old text is left behind the new one
    size_t n = strlen(text);
    if (n >= sizeof all) return 0;
    memcpy(all, text, n);
    return set(kind, hash, i, all, sizeof all, 1);
}
int game_str64_set(uint32_t hash, const char *text) { return set_text(F_STR64, hash, 0, text); }
int game_str_array_set(uint32_t hash, int i, const char *text) { return set_text(F_STRS, hash, i, text); }

// ---- addresses

int game_array_elems(uint32_t hash, uint64_t *live, uint64_t *saved, uint32_t *count, int *size) {
    static const Kind kTry[] = {F_ENUMS, F_VEC2S, F_VEC3S};
    int ok = 0;
    plat_mutex_lock(&S.lock);
    for (int k = 0; k < 3 && !ok; k++) {
        uint32_t n = 0, kept = 0;
        uint64_t a = place(kTry[k], hash, 0, 0, &n);
        if (!a || n > 4096) continue;
        uint64_t b = place(kTry[k], hash, 0, 1, &kept);
        *live = a, *saved = kept >= n ? b : 0, *count = n, *size = kKinds[kTry[k]].elem;
        ok = 1;
    }
    plat_mutex_unlock(&S.lock);
    return ok;
}

static uint64_t address(uint32_t hash, char type, int saved) {
    Kind kind = type == 'B' ? F_BOOL : type == 'E' ? F_ENUM : type == 'I' ? F_INT : F_INTS;
    plat_mutex_lock(&S.lock);
    uint64_t at = place(kind, hash, 0, saved, NULL);
    plat_mutex_unlock(&S.lock);
    return at;
}
uint64_t game_flag_value_at(uint32_t hash, char type) { return address(hash, type, 0); }
uint64_t game_flag_copy_at(uint32_t hash, char type) { return address(hash, type, 1); }

int game_flag_write_at(uint64_t at, char type, int32_t value) {
    if (type == 'A') return poke(at, &value, 4);
    if (type == 'B') return poke(at, (uint8_t[2]){value != 0, value != 0}, 2);
    return poke(at, &value, 4) && poke(at + 4, &value, 4);
}

int game_flag_tables(uint64_t base[3], uint64_t size[3]) {
    static const Kind kWhich[3] = {F_BOOL, F_ENUM, F_INT};
    plat_mutex_lock(&S.lock);
    int ok = table_of(F_BOOL) != NULL;
    for (int k = 0; ok && k < 3; k++) {
        const Table *t = table_of(kWhich[k]);
        base[k] = t ? t->entries : 0, size[k] = t ? (uint64_t)t->count * t->entry : 0;
    }
    plat_mutex_unlock(&S.lock);
    return ok;
}

// ---- the test switch: TOTK_FLAGS=<item>;<item>... with <kind>:<name>[<i>]=<value>, or without =<value> to look only.
// Kinds: kKinds' letters. Names and enum values are names or # and 8 hex digits; points are written x,y,z.
// "life=<quarters>" sets Link's hearts. Every item is logged as it reads afterwards, running and saved.

static uint32_t hash_word(const char *s) { return *s == '#' ? (uint32_t)strtoul(s + 1, NULL, 16) : game_flag_hash(s); }

static void show(Kind kind, uint64_t at, char *out, size_t cap) {
    union { uint8_t b; int32_t i; uint32_t u; float f[3]; char s[64]; } v = {0};
    size_t n = kind == F_STRS ? 64 : kKinds[kind].elem;
    if (!peek(at, &v, n)) snprintf(out, cap, "nothing");
    else if (kind == F_BOOL) snprintf(out, cap, "%u", v.b);
    else if (kind == F_INT || kind == F_INTS) snprintf(out, cap, "%d", v.i);
    else if (kind == F_ENUM || kind == F_ENUMS) snprintf(out, cap, "#%08x", v.u);
    else if (kind == F_FLOAT) snprintf(out, cap, "%g", v.f[0]);
    else if (kind == F_STR64 || kind == F_STRS) snprintf(out, cap, "\"%.63s\"", v.s);
    else snprintf(out, cap, "%g,%g,%g", v.f[0], v.f[1], v.f[2]);
}

static void test_item(char *item) {
    char *value = strchr(item, '='), *index = NULL, text[2][80];
    if (value) *value++ = 0;
    if (!strcmp(item, "life") && value) {
        rt_log("flags: Link's life set to %s: %s", value, game_player_life_set(atoi(value)) ? "done" : "not found");
        return;
    }
    Kind kind = 0;
    while (kind < KINDS && kKinds[kind].letter != item[0]) kind++;
    if (kind == KINDS || item[1] != ':') {
        rt_log("flags: test item \"%s\" has no kind", item);
        return;
    }
    if ((index = strchr(item, '['))) *index++ = 0;
    uint32_t hash = hash_word(item + 2);
    int i = index ? atoi(index) : 0, done = 1;
    if (value) {
        float p[3] = {0};
        if (kind == F_BOOL) done = set(kind, hash, i, &(uint8_t){atoi(value) != 0}, 1, 1);
        else if (kind == F_INT || kind == F_INTS) done = set(kind, hash, i, &(int32_t){atoi(value)}, 4, 1);
        else if (kind == F_ENUM || kind == F_ENUMS) done = set(kind, hash, i, &(uint32_t){hash_word(value)}, 4, 1);
        else if (kind == F_STR64 || kind == F_STRS) done = set_text(kind, hash, i, value);
        else done = sscanf(value, "%f,%f,%f", &p[0], &p[1], &p[2]) == kKinds[kind].elem / 4 && set(kind, hash, i, p, kKinds[kind].elem, 1);
    }
    plat_mutex_lock(&S.lock);
    uint32_t count = 0;
    for (int c = 0; c < 2; c++) show(kind, place(kind, hash, i, c, c ? NULL : &count), text[c], sizeof text[c]);
    plat_mutex_unlock(&S.lock);
    rt_log("flags: %s (%08x) %d of %u: %s, saved %s%s", item, hash, i, count, text[0], text[1], done ? "" : " (NOT WRITTEN)");
}

void game_flags_test(void) {
    const char *all = cfg_get("TOTK_FLAGS");
    char *copy = all && *all ? strdup(all) : NULL;
    for (char *item = copy, *next; item; item = next) {
        if ((next = strchr(item, ';'))) *next++ = 0;
        if (*item) test_item(item);
    }
    free(copy);
}
