// The Dream Home's part of the save layout. The game reads the names, types, sizes and first values of everything it
// saves from GameData/GameDataList.Product.<n>.byml, and the house code (main+0x159ece0 of 1.2.1) refuses a room table
// of another length than its own. So the larger Dream Home (runtime/dream_home.c) grows these entries of the served
// list at start: seven columns of the room table, two of the connection table, the list of rooms seen, the transient
// limit the shop's event checks, and the save's total size.
//
// BYML shares equal nodes, so an entry's array of first values may serve others too: the grown arrays are added at the
// end of the file and only the entries' own references move. Every length and value is compared with the game's first;
// a list that differs there (a mod's own larger house) is refused whole. Nothing here uses the rest of the runtime, so
// tests/house_schema_check.py runs it on its own.
#include "house_schema.h"

#include <stdlib.h>
#include <string.h>

enum { T_ARRAY = 0xc0, T_DICT = 0xc1, T_STRINGS = 0xc2, T_BOOL = 0xd0, T_INT = 0xd1, T_FLOAT = 0xd2, T_UINT = 0xd3 };

// Hashes of the entries, as the list names them
#define ROOM_TABLE 0xae42add5u
#define LINK_TABLE 0xa102b1e7u
#define HOUSE_STRUCT 0x21095911u      // holds both tables and the rest of the house
#define LINK_A 0xb14bbc7du            // the two rooms of a connection
#define LINK_B 0x1490c82du
#define SEEN 0x8c826fcfu              // rooms seen: one bool each, true at first
#define OUTPUT_LIMIT 0xc0bbb7b2u      // MyHomeBuilder_OutputHouseNumCheck: not saved, the limit the shop checks
#define NOT_SAVED 0xffffffffu

static const struct { const char *kind; uint32_t hash; uint8_t type; int factor; uint32_t first; } COLUMNS[] = {
    {"BoolArray", 0x6920f183u, T_BOOL, 1, 0},   {"IntArray", 0xdef0c1e8u, T_INT, 1, 0},
    {"EnumArray", 0x03d73841u, 0, 1, 0},        {"Vector3Array", 0x4c0f73c3u, T_DICT, 1, 0},
    {"Vector3Array", 0xb2c356c9u, T_DICT, 1, 0}, {"Vector3Array", 0x6ff2a262u, T_DICT, 1, 0},
    {"Vector3Array", 0xd246120au, T_DICT, 1, 0},
#define ROOM_COLUMNS 7
    {"IntArray", LINK_A, T_INT, 3, 0xffffffffu}, {"IntArray", LINK_B, T_INT, 3, 0xffffffffu},
#define TABLE_COLUMNS 9
    {"BoolArray", SEEN, T_BOOL, 1, 1},
};
#define NCOLUMNS (sizeof COLUMNS / sizeof *COLUMNS)

// What a save grows by: four vectors, an integer and an enum a room, the two rooms of three connections a room, and two
// sets of bits kept in 32-bit words.
#define BITS(n) (((n) + 31) / 32 * 4)
#define EXTRA_BYTES ((HOUSE_ROOMS - HOUSE_BASE) * (4 * 12 + 4 + 4 + 3 * 8) + 2 * (BITS(HOUSE_ROOMS) - BITS(HOUSE_BASE)))

typedef struct { uint8_t *p; size_t n, cap, source; int big; uint32_t keys; const char *why; } Doc;

static uint32_t rd(const Doc *d, size_t at) {
    uint32_t v;
    memcpy(&v, d->p + at, 4);
    return d->big ? __builtin_bswap32(v) : v;
}
static void wr(Doc *d, size_t at, uint32_t v) {
    if (d->big) v = __builtin_bswap32(v);
    memcpy(d->p + at, &v, 4);
}
static int bad(Doc *d, const char *why) {
    if (!d->why) d->why = why;
    return 0;
}

// The number of children of the node of this type at `at`, or -1. Its first word holds the type in the first byte and
// the count in the other three, in the document's byte order.
static int64_t count_of(const Doc *d, size_t at, uint8_t type) {
    if (at < 16 || at > d->source - 4 || (at & 3) || d->p[at] != type) return -1;
    const uint8_t *b = d->p + at + 1;
    return d->big ? (int64_t)(b[0] << 16 | b[1] << 8 | b[2]) : (int64_t)(b[2] << 16 | b[1] << 8 | b[0]);
}

static const char *key_name(const Doc *d, uint32_t i) {
    int64_t n = count_of(d, d->keys, T_STRINGS);
    if (n < 0 || i >= n || d->keys + 4 + 4 * ((uint64_t)i + 1) > d->source) return NULL;
    uint64_t at = (uint64_t)d->keys + rd(d, d->keys + 4 + 4 * (size_t)i);
    return at < d->source && memchr(d->p + at, 0, d->source - at) ? (const char *)d->p + at : NULL;
}

// Where the value of a dictionary's key lies (its type in *type), or 0.
static size_t field(const Doc *d, size_t dict, const char *key, uint8_t *type) {
    int64_t n = count_of(d, dict, T_DICT);
    if (n < 0 || dict + 4 + 8 * (uint64_t)n > d->source) return 0;
    for (int64_t i = 0; i < n; i++) {
        size_t e = dict + 4 + 8 * (size_t)i;
        const uint8_t *b = d->p + e;
        const char *k = key_name(d, d->big ? (uint32_t)(b[0] << 16 | b[1] << 8 | b[2]) : (uint32_t)(b[2] << 16 | b[1] << 8 | b[0]));
        if (k && !strcmp(k, key)) {
            *type = b[3];
            return e + 4;
        }
    }
    return 0;
}

static size_t typed(const Doc *d, size_t dict, const char *key, uint8_t type) {
    uint8_t t = 0;
    size_t at = field(d, dict, key, &t);
    return at && t == type ? at : 0;
}
static size_t number(const Doc *d, size_t dict, const char *key) {
    uint8_t t = 0;
    size_t at = field(d, dict, key, &t);
    return at && (t == T_INT || t == T_UINT) ? at : 0;
}

// The first value of the array at `at` and its length; every child must be of `type` (0: T_INT or T_UINT).
static size_t array(const Doc *d, size_t at, uint8_t type, uint32_t *len) {
    int64_t n = count_of(d, at, T_ARRAY);
    if (n < 0) return 0;
    size_t values = at + 4 + (((size_t)n + 3) & ~(size_t)3);
    if (values + 4 * (uint64_t)n > d->source) return 0;
    for (int64_t i = 0; i < n; i++) {
        uint8_t t = d->p[at + 4 + (size_t)i];
        if (type ? t != type : t != T_INT && t != T_UINT) return 0;
    }
    *len = (uint32_t)n;
    return values;
}

// The one entry of a kind with this hash, or 0: none, or two.
static size_t record(const Doc *d, size_t data, const char *kind, uint32_t hash) {
    uint32_t n;
    size_t list = typed(d, data, kind, T_ARRAY), found = 0, v = list ? array(d, rd(d, list), T_DICT, &n) : 0;
    if (!v) return 0;
    for (uint32_t i = 0; i < n; i++) {
        size_t e = rd(d, v + 4 * (size_t)i), h = number(d, e, "Hash");
        if (!h || rd(d, h) != hash) continue;
        if (found) return 0;
        found = e;
    }
    return found;
}

static int resize(Doc *d, size_t entry, int factor) {
    size_t s = number(d, entry, "Size");
    if (!s || rd(d, s) != (uint32_t)(HOUSE_BASE * factor)) return bad(d, "a table's length is not the game's");
    wr(d, s, (uint32_t)(HOUSE_ROOMS * factor));
    return 1;
}

// The struct's members are exactly these hashes (exact) or include them.
static int members(Doc *d, size_t entry, const uint32_t *want, int nwant, int exact) {
    uint32_t n;
    size_t list = typed(d, entry, "DefaultValue", T_ARRAY), v = list ? array(d, rd(d, list), T_DICT, &n) : 0;
    if (!v || (exact && n != (uint32_t)nwant)) return bad(d, "a table's columns are not the game's");
    for (int k = 0; k < nwant; k++) {
        int hit = 0;
        for (uint32_t i = 0; i < n; i++) {
            size_t m = number(d, rd(d, v + 4 * (size_t)i), "Value");
            hit |= m && rd(d, m) == want[k];
        }
        if (!hit) return bad(d, "a table's columns are not the game's");
    }
    return 1;
}

static int zero_vector(const Doc *d, size_t at) {
    static const char *const axes[] = {"x", "y", "z"};
    for (int i = 0; i < 3; i++) {
        size_t a = typed(d, at, axes[i], T_FLOAT);
        if (!a || rd(d, a)) return 0;
    }
    return count_of(d, at, T_DICT) == 3;
}

// A longer copy of the entry's first values, at the end of the document.
static int grow(Doc *d, size_t entry, uint8_t type, int factor, uint32_t first) {
    uint32_t n, len = (uint32_t)(HOUSE_ROOMS * factor);
    size_t ref = typed(d, entry, "DefaultValue", T_ARRAY), v = ref ? array(d, rd(d, ref), type, &n) : 0;
    if (!v || n != (uint32_t)(HOUSE_BASE * factor)) return bad(d, "a column's length is not the game's");
    for (uint32_t i = 0; i < n; i++) {
        uint32_t x = rd(d, v + 4 * (size_t)i);
        if (type == T_DICT ? !zero_vector(d, x) : x != first) return bad(d, "a column's first values are not the game's");
    }
    size_t at = (d->n + 3) & ~(size_t)3, values = at + 4 + ((len + 3) & ~3u);
    if (values + 4 * (size_t)len > d->cap) return bad(d, "no room");
    memset(d->p + d->n, 0, values - d->n);
    uint8_t *h = d->p + at;
    h[0] = T_ARRAY;
    for (int i = 0; i < 3; i++) h[1 + i] = (uint8_t)(len >> 8 * (d->big ? 2 - i : i));
    memset(h + 4, type, len);
    uint32_t fill = rd(d, v);
    for (uint32_t i = 0; i < len; i++) wr(d, values + 4 * (size_t)i, i < n ? rd(d, v + 4 * (size_t)i) : fill);
    wr(d, ref, (uint32_t)at);
    d->n = values + 4 * (size_t)len;
    return 1;
}

static int expand(Doc *d) {
    if (d->n < 16) return bad(d, "too short");
    d->big = d->p[0] == 'B' && d->p[1] == 'Y';
    if (!d->big && (d->p[0] != 'Y' || d->p[1] != 'B')) return bad(d, "no BYML");
    if (d->p[d->big ? 3 : 2] != 7 || d->p[d->big ? 2 : 3]) return bad(d, "not BYML 7");
    d->keys = rd(d, 4);
    size_t root = rd(d, 12), data = typed(d, root, "Data", T_DICT), meta = typed(d, root, "MetaData", T_DICT);
    if (!data || !meta) return bad(d, "no Data or MetaData");
    data = rd(d, data), meta = rd(d, meta);

    uint32_t hashes[NCOLUMNS];
    for (size_t i = 0; i < NCOLUMNS; i++) hashes[i] = COLUMNS[i].hash;
    static const uint32_t parts[] = {ROOM_TABLE, LINK_TABLE, SEEN};
    size_t house = record(d, data, "Struct", HOUSE_STRUCT), rooms = record(d, data, "Struct", ROOM_TABLE),
           links = record(d, data, "Struct", LINK_TABLE);
    if (!house || !rooms || !links) return bad(d, "no house tables");
    if (!members(d, house, parts, 3, 0) || !members(d, rooms, hashes, ROOM_COLUMNS, 1) ||
        !members(d, links, hashes + ROOM_COLUMNS, TABLE_COLUMNS - ROOM_COLUMNS, 1) || !resize(d, rooms, 1) ||
        !resize(d, links, 3)) return 0;
    for (size_t i = 0; i < NCOLUMNS; i++) {
        size_t e = record(d, data, COLUMNS[i].kind, COLUMNS[i].hash), file = e ? number(d, e, "SaveFileIndex") : 0;
        if (!file || rd(d, file)) return bad(d, "a column is missing or saved elsewhere");
        if (!(COLUMNS[i].type ? grow(d, e, COLUMNS[i].type, COLUMNS[i].factor, COLUMNS[i].first) : resize(d, e, 1))) return 0;
    }

    size_t limit = record(d, data, "Int", OUTPUT_LIMIT), first = limit ? number(d, limit, "DefaultValue") : 0,
           file = limit ? number(d, limit, "SaveFileIndex") : 0;
    if (!first || rd(d, first) != HOUSE_BASE || !file || rd(d, file) != NOT_SAVED)
        return bad(d, "the shop's limit is not the game's");
    wr(d, first, HOUSE_ROOMS);

    uint32_t n = 0;
    size_t total = number(d, meta, "AllDataSaveSize"), sizes = typed(d, meta, "SaveDataSize", T_ARRAY),
           slot = sizes ? array(d, rd(d, sizes), 0, &n) : 0;
    if (!total || !slot || !n) return bad(d, "no save sizes");
    wr(d, total, rd(d, total) + EXTRA_BYTES);
    wr(d, slot, rd(d, slot) + EXTRA_BYTES);
    return 1;
}

int house_schema_expand(const uint8_t *raw, size_t n, uint8_t **out, size_t *out_n, const char **why) {
    Doc d = {.n = n, .source = n, .cap = n + 4 * NCOLUMNS + 5 * (NCOLUMNS + 2 * 2) * (HOUSE_ROOMS + 4)};
    *out = NULL;
    d.p = malloc(d.cap);
    int ok = 0;
    if (d.p) {
        memcpy(d.p, raw, n);
        ok = expand(&d);
    }
    *why = ok ? "" : d.why ? d.why : "no memory";
    if (!ok) {
        free(d.p);
        return 0;
    }
    *out = d.p;
    *out_n = d.n;
    return 1;
}
