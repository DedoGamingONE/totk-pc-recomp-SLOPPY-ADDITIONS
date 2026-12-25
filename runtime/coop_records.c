// A placed thing nobody has touched is a record and a piece of scenery; the game makes an actor of it when something needs one.
// The records of an area stand in one row, and the game's manager lists the rows of the areas loaded now. The rows are read
// here a little every frame, only while someone asks, into a table from place to record. An entry is used only while its
// record still stands in a listed row: the memory of an unloaded area is freed but not cleared.
#include "coop_records.h"

#include <string.h>

#include "coop_math.h"
#include "host.h"

#define MAIN 0x7000000000ull
#define MANAGER (MAIN + 0x395dfe8)
#define WAKE (MAIN + 0x5993d0)          // (record, &options): as the manager does for one that Ultrahand marks
#define RECORD_KIND (MAIN + 0x2d027d8)
enum { ROWS = 2048, ROW_SIZE = 0x68, RECORD = 0x100, TABLE = 1 << 17, A_FRAME = 1500, ASKED_MS = 10000, ROWS_MS = 200 };
enum { AT_ACTOR = 0x20, AT_POS = 0x40, AT_FLAGS = 0x98, MAKING = 0xc0000 };

typedef struct { uint64_t at, first; uint32_t n, read; } Row;   // first: its first record's place, so a row used again is seen
static Row rows[ROWS];
static int rows_n, all_read;
static uint64_t asked_at, rows_at;
static struct { uint64_t place, record; } table[TABLE];
static int filled;

static void rows_read(void) {
    static uint8_t raw[ROWS * ROW_SIZE];
    static Row was[ROWS];
    int had = rows_n;
    memcpy(was, rows, sizeof was[0] * (size_t)had);
    rows_n = 0;
    uint64_t m = coop_get64(MANAGER);
    if (!coop_object(m) || !coop_object(m = coop_get64(m))) return;
    for (int list = 0; list < 2; list++) {
        uint32_t n = coop_get32(m + 0xa8 + 16 * (uint64_t)list), room = (uint32_t)(ROWS - rows_n);
        uint64_t at = coop_get64(m + 0xb0 + 16 * (uint64_t)list);
        if (n > room) n = room;
        if (!n || !coop_object(at) || !coop_get(at, raw, (size_t)n * ROW_SIZE)) continue;
        for (uint32_t i = 0; i < n; i++) {
            Row r = {0};
            memcpy(&r.at, raw + i * ROW_SIZE + 8, 8), memcpy(&r.n, raw + i * ROW_SIZE + 16, 4);
            if (r.at && r.n) r.first = coop_record_place(r.at), rows[rows_n++] = r;
        }
    }
    int same = 0;   // they mostly stay in order: what was read of a row stays read
    for (int i = 0; i < rows_n; i++) {
        int k = same;
        while (k < had && was[k].at != rows[i].at) k++;
        if (k == had) for (k = 0; k < same && was[k].at != rows[i].at; k++) {}
        if (k == had || was[k].at != rows[i].at) continue;
        if (was[k].first == rows[i].first) rows[i].read = was[k].read < rows[i].n ? was[k].read : rows[i].n;
        same = k + 1;
    }
}
static int listed(uint64_t record) {
    for (int i = 0; i < rows_n; i++) if (record >= rows[i].at && record - rows[i].at < (uint64_t)rows[i].n * RECORD) return !((record - rows[i].at) % RECORD);
    return 0;
}
static uint32_t slot_of(uint64_t place) { return (uint32_t)((place * 0x9e3779b97f4a7c15ull) >> 47); }
static void enter(uint64_t place, uint64_t record) {
    if (filled > TABLE * 3 / 4) {   // of areas long gone, mostly: again from the ones there are
        memset(table, 0, sizeof table), filled = 0;
        for (int i = 0; i < rows_n; i++) rows[i].read = 0;
    }
    uint32_t i = slot_of(place);
    while (table[i].place && table[i].place != place) i = (i + 1) % TABLE;
    filled += !table[i].place;
    table[i].place = place, table[i].record = record;
}
void coop_records_tick(void) {
    uint64_t now = plat_now_ms();
    if (!asked_at || now - asked_at > ASKED_MS) return;
    if (now - rows_at >= ROWS_MS) rows_at = now, rows_read();
    int left = A_FRAME;
    for (int i = 0; i < rows_n && left; i++)
        for (Row *r = &rows[i]; r->read < r->n && left; r->read++, left--) {
            uint64_t record = r->at + (uint64_t)r->read * RECORD, place = coop_record_place(record);
            if (place) enter(place, record);
        }
    all_read = left > 0 && rows_n > 0;
}
int coop_records_ready(void) { return all_read; }

uint64_t coop_record(uint64_t place) {
    asked_at = plat_now_ms();
    for (uint32_t i = slot_of(place); table[i].place; i = (i + 1) % TABLE) {
        if (table[i].place != place) continue;
        uint64_t r = table[i].record;
        if (listed(r) && coop_get64(r + 0xf8) == RECORD_KIND && coop_record_place(r) == place) return r;
        break;
    }
    return 0;
}
uint64_t coop_record_actor(uint64_t record) {
    uint64_t a = coop_get64(record + AT_ACTOR);
    return coop_object(a) && coop_record_of(a) == record ? a : 0;
}
static int making(uint64_t record) { return (coop_get32(record + AT_FLAGS) & MAKING) != 0; }

int coop_record_get(uint64_t record, float raw[12]) { return coop_get(record + AT_POS, raw, 48); }
void coop_record_put(uint64_t record, const float raw[12]) {
    if (making(record)) return;   // changed under its making, the actor stays half made
    mem_thaw(record + AT_POS, 48);
    memcpy((void *)(uintptr_t)(record + AT_POS), raw, 48);
}
int coop_record_place_at(uint64_t record, const CoopSpot *s) {
    float raw[12];
    if (making(record)) return 0;
    memcpy(raw, s->p, 12), quat_to_matrix(s->q, raw + 3);
    coop_record_put(record, raw);
    return 1;
}
int coop_record_wake(Cpu *c, uint64_t record) {
    static uint32_t options[12] __attribute__((aligned(16)));
    memset(options, 0, sizeof options);
    options[3] = 1 << 8, options[6] = 1;   // byte 0xd
    return (int)rt_call(c, WAKE, 2, record, (uint64_t)(uintptr_t)options);
}
