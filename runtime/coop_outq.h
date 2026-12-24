// What waits for one connection of the co-op. Every line keeps its order, with one exception: a line that only says how
// something is now (a pose, the clock) replaces the older one of the same thing still waiting, in that one's place. On a slow
// connection the queue then holds each thing once, however long the connection takes, where the game sends 60 poses a second.
//
// A replaced line moves ahead of what was queued after the older one, so nothing about the same thing may stand between:
// every other line that names a thing (its id is a field of the line: "R <id>", "y e <id> ..") ends the replacing for that
// thing (gen below), and the next pose goes behind it. The tables are direct-mapped; a collision only replaces less often.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { COOP_OUTQ_LIMIT = 1 << 20, COOP_OUTQ_ARENA = 3 << 19, COOP_OUTQ_ENTS = 8192, COOP_OUTQ_MAP = 4096,
       COOP_OUTQ_POSES = 5, COOP_OUTQ_LINE = 8192, COOP_OUTQ_TAKE = 6 * COOP_OUTQ_LINE, COOP_OUTQ_VOICE = 32768 };   // voice behind more than this would only play late

typedef struct { uint32_t off, len; uint8_t state; } CoopOutEnt;
typedef struct {
    char *b, *spare;                 // the lines, and where they are moved to when b is full of replaced ones
    size_t used, live;               // bytes of b in use; of those, still to send
    CoopOutEnt ent[COOP_OUTQ_ENTS];  // ring, by sequence number
    uint64_t head, tail;
    struct { uint64_t key, seq; } map[COOP_OUTQ_MAP];
    uint32_t gen[COOP_OUTQ_MAP];
    char *pose;                      // each player's newest P line, and one spare
    size_t npose[COOP_OUTQ_POSES];
    unsigned replaced, voice;        // old lines replaced; voice left out
} CoopOutq;

static inline void coop_outq_reset(CoopOutq *q) {
    q->used = q->live = 0, q->head = q->tail = 1, q->replaced = q->voice = 0;
    memset(q->map, 0, sizeof q->map), memset(q->npose, 0, sizeof q->npose);
}
static inline int coop_outq_init(CoopOutq *q) {
    if (!q->b) q->b = malloc(COOP_OUTQ_ARENA);
    if (!q->spare) q->spare = malloc(COOP_OUTQ_ARENA);
    if (!q->pose) q->pose = malloc((COOP_OUTQ_POSES + 1) * COOP_OUTQ_LINE);
    coop_outq_reset(q);
    return q->b && q->spare && q->pose;
}
static inline size_t coop_outq_waiting(const CoopOutq *q) {
    size_t n = q->live;
    for (int i = 0; i < COOP_OUTQ_POSES; i++) n += q->npose[i];
    return n;
}

static inline uint64_t coop_outq_hash_(uint64_t h, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 1099511628211ull;
    return h;
}
// The k-th field of a line (0: its type), separated by spaces.
static inline const char *coop_outq_field_(const char *s, size_t n, int k, size_t *len) {
    const char *e = s + n;
    for (; s < e; s++) {
        const char *t = s;
        while (s < e && *s != ' ' && *s != '\n') s++;
        if (!k--) { *len = (size_t)(s - t); return t; }
    }
    *len = 0;
    return NULL;
}
static inline uint32_t *coop_outq_gen_(CoopOutq *q, const char *id, size_t n) {
    uint64_t h = coop_outq_hash_(14695981039346656037ull, id, n);
    return &q->gen[(h ^ h >> 32) % COOP_OUTQ_MAP];
}

// The key of a line that a newer one of the same key replaces; 0 for every other line.
static inline uint64_t coop_outq_key_(CoopOutq *q, const char *s, size_t n) {
    size_t l1, l2, l3, l4;
    const char *f1 = coop_outq_field_(s, n, 1, &l1);
    if (n < 4 || s[1] != ' ' || !f1) return 0;
    uint64_t h = coop_outq_hash_(14695981039346656037ull, s, 1);
    switch (*s) {
    case 'C': return h;                                               // the clock
    case 'K': {                                                       // a climate, the shown weather, the environment, a dragon (d <key>)
        const char *f2 = l1 == 1 && *f1 == 'd' ? coop_outq_field_(s, n, 2, &l2) : NULL;
        return coop_outq_hash_(h, f1, f2 ? (size_t)(f2 + l2 - f1) : l1);
    }
    case 'B': case 'f': return coop_outq_hash_(h, f1, l1);            // a player's map and ground
    case 'E': case 'O': case 'U': break;                              // an enemy, a placed and an unplaced object
    case 'y':                                                         // a physics object ("y e": it is gone)
        if (l1 == 1 && *f1 == 'e') return 0;
        break;
    case 'F': {                                                       // an enemy's thing: enemy, number, name (field 15)
        const char *f2 = coop_outq_field_(s, n, 2, &l2), *nm = coop_outq_field_(s, n, 15, &l3);
        if (!f2 || !nm) return 0;
        h = coop_outq_hash_(coop_outq_hash_(h, f2, l2 + 1), nm, l3);
        break;
    }
    case 'i': {                                                       // an item lying (o) or flying (w): author, id
        const char *f2 = coop_outq_field_(s, n, 2, &l2), *f3 = coop_outq_field_(s, n, 3, &l4);
        if (l1 != 1 || (*f1 != 'o' && *f1 != 'w') || !f2 || !f3) return 0;
        h = coop_outq_hash_(h, f2, l2 + 1), f1 = f3, l1 = l4;
        break;
    }
    default: return 0;
    }
    h = coop_outq_hash_(h, f1, l1);
    uint32_t g = *coop_outq_gen_(q, f1, l1);
    h = coop_outq_hash_(h, (const char *)&g, sizeof g);
    return h ? h : 1;
}

static inline void coop_outq_compact_(CoopOutq *q) {
    size_t n = 0;
    for (uint64_t i = q->head; i < q->tail; i++) {
        CoopOutEnt *e = &q->ent[i % COOP_OUTQ_ENTS];
        memcpy(q->spare + n, q->b + e->off, e->len);
        e->off = (uint32_t)n, n += e->len;
    }
    char *b = q->b;
    q->b = q->spare, q->spare = b, q->used = n;
}

// The k-th field of a P line (separated by tabs).
static inline const char *coop_outq_tab_(const char *s, size_t n, int k, size_t *len) {
    const char *e = s + n, *t;
    for (; k; k--) {
        if (!(s = memchr(s, '\t', (size_t)(e - s)))) { *len = 0; return NULL; }
        s++;
    }
    if (!(t = memchr(s, '\t', (size_t)(e - s)))) t = e - 1;   // the newline
    *len = (size_t)(t - s);
    return s;
}
// A pose takes the place of the waiting one, but not all of it. Most poses have no bones, or tell only what changed since the
// last whole ones ('*', coop_pose.c): a waiting body stays where the new pose has none, and a whole one also where the new one
// is told from it. Otherwise a slow connection would lose what the next ones start from.
static inline void coop_outq_pose_(CoopOutq *q, int id, const char *s, size_t n) {
    static const struct { int field; const char *none; } bones[] = {{11, ""}, {13, "~"}, {14, "~"}};   // body, horse, glider
    char *old = q->pose + id * COOP_OUTQ_LINE;
    size_t had = q->npose[id], len = 0;
    const char *from = s;
    char *out = q->pose + COOP_OUTQ_POSES * COOP_OUTQ_LINE;   // the spare line
    for (int i = 0; had && i < 3; i++) {
        size_t ln, lo;
        const char *fn = coop_outq_tab_(s, n, bones[i].field, &ln), *fo = coop_outq_tab_(old, had, bones[i].field, &lo);
        if (!fn || !fo || !lo) continue;
        int none = ln == strlen(bones[i].none) && !memcmp(fn, bones[i].none, ln), whole = lo > 1 && !memchr(fo, '*', lo);
        if (!none && !(whole && ln && memchr(fn, '*', ln))) continue;
        size_t before = (size_t)(fn - from), rest = (size_t)(s + n - (fn + ln));
        if (len + before + lo + rest > COOP_OUTQ_LINE) continue;
        memcpy(out + len, from, before), len += before;
        memcpy(out + len, fo, lo), len += lo;
        from = fn + ln;
    }
    memcpy(out + len, from, (size_t)(s + n - from)), len += (size_t)(s + n - from);
    memcpy(old, out, len), q->npose[id] = len;
}

// One line with its newline; 0 when it does not fit (the caller ends the connection: no line is lost silently).
static inline int coop_outq_line_(CoopOutq *q, const char *s, size_t n) {
    if (n > 3 && n <= COOP_OUTQ_LINE && s[0] == 'P' && s[1] == '\t' && s[2] >= '0' && s[2] < '0' + COOP_OUTQ_POSES && s[3] == '\t') {
        int id = s[2] - '0';
        if (q->npose[id]) q->replaced++;
        coop_outq_pose_(q, id, s, n);
        return 1;
    }
    if (*s == '@' && q->live > COOP_OUTQ_VOICE) { q->voice++; return 1; }
    if (n > COOP_OUTQ_LINE) return 0;
    uint64_t key = coop_outq_key_(q, s, n);
    if (!key && *s != '@' && *s != '!' && *s != '%' && *s != 'G' && *s != '?' && *s != '=' && *s != 'x' && *s != 'h') {   // what happened to a thing
        size_t l;
        const char *f;
        for (int k = 1; k < 24 && (f = coop_outq_field_(s, n, k, &l)); k++) ++*coop_outq_gen_(q, f, l);
    }
    if (q->used + n > COOP_OUTQ_ARENA) coop_outq_compact_(q);
    if (key) {
        uint64_t seq = q->map[key % COOP_OUTQ_MAP].seq;
        if (q->map[key % COOP_OUTQ_MAP].key == key && seq >= q->head) {
            CoopOutEnt *e = &q->ent[seq % COOP_OUTQ_ENTS];
            if (q->live - e->len + n > COOP_OUTQ_LIMIT) return 0;
            memcpy(q->b + q->used, s, n);
            q->live = q->live - e->len + n, q->replaced++;
            e->off = (uint32_t)q->used, e->len = (uint32_t)n, q->used += n;
            return 1;
        }
    }
    if (q->live + n > COOP_OUTQ_LIMIT) return 0;
    CoopOutEnt *last = q->tail > q->head ? &q->ent[(q->tail - 1) % COOP_OUTQ_ENTS] : NULL;
    if (!key && last && !last->state && last->off + last->len == q->used) last->len += (uint32_t)n;
    else {
        if (q->tail - q->head == COOP_OUTQ_ENTS) return 0;
        if (key) q->map[key % COOP_OUTQ_MAP].key = key, q->map[key % COOP_OUTQ_MAP].seq = q->tail;
        q->ent[q->tail++ % COOP_OUTQ_ENTS] = (CoopOutEnt){(uint32_t)q->used, (uint32_t)n, key != 0};
    }
    memcpy(q->b + q->used, s, n), q->used += n, q->live += n;
    return 1;
}
static inline int coop_outq_put(CoopOutq *q, const char *s, size_t n) {   // whole lines
    for (const char *e = s + n, *nl; s < e && (nl = memchr(s, '\n', (size_t)(e - s))); s = nl + 1)
        if (!coop_outq_line_(q, s, (size_t)(nl + 1 - s))) return 0;
    return 1;
}

// The next whole lines, COOP_OUTQ_LINE bytes at most, then every newest pose; out holds COOP_OUTQ_TAKE bytes. Little at a
// time, so what comes after is chosen as late as possible.
static inline size_t coop_outq_take(CoopOutq *q, char *out) {
    size_t n = 0, cap = COOP_OUTQ_LINE;
    while (q->head < q->tail) {
        CoopOutEnt *e = &q->ent[q->head % COOP_OUTQ_ENTS];
        size_t k = e->len;
        if (k > cap - n)
            for (k = cap - n; k && q->b[e->off + k - 1] != '\n'; k--) {}
        memcpy(out + n, q->b + e->off, k), n += k, q->live -= k;
        e->off += (uint32_t)k, e->len -= (uint32_t)k;
        if (e->len) break;
        q->head++;
    }
    if (q->head == q->tail) q->used = 0;
    for (int i = 0; i < COOP_OUTQ_POSES; i++)
        if (q->npose[i])
            memcpy(out + n, q->pose + i * COOP_OUTQ_LINE, q->npose[i]), n += q->npose[i], q->npose[i] = 0;
    return n;
}
