// The game keeps "gone" for each placed thing in one sorted table of its save, by the hash of its place: a broken wall, a beaten
// enemy, an opened chest. A thing marked so is left out when its area loads, and a camp counts it as beaten. Writes go through the
// game's own queue, which it works off by itself.
#include "coop_keys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_actors.h"
#include "coop_clock.h"
#include "coop_reset.h"
#include "game_flags.h"
#include "host.h"

#define MAIN 0x7000000000ull
#define SAVE_ROOT (MAIN + 0x395dff0)
#define KEY_WRITE (MAIN + 0x2ab6dcc)      // (table's owner, value, key)
#define MARK_DEAD (MAIN + 0x195321c)      // (actor, 1: in the save too)
#define NOT_SAVED 0x2e23f646u             // while this flag is on, the game itself writes no such key
enum { AT_COUNT = 0xc58, AT_ROWS = 0xc60, AT_ROOM = 0xc68, AT_QUEUED = 0xc78, QUEUED_BITS = 0xfffff };
enum { A_FRAME = 4, FORGET = 4096 };
typedef struct { uint64_t key; uint32_t resets; uint8_t gone, pad[3]; } Row;
_Static_assert(sizeof(Row) == 16, "a row of the game's table");

static PlatMutex lock = PLAT_MUTEX_INIT;
static uint64_t forget[FORGET];
static int forget_n, forget_changed;
static int written;                       // this frame

static uint64_t save(void) {
    uint64_t s = coop_get64(coop_get64(SAVE_ROOT));
    return coop_object(s) && coop_get32(s + AT_COUNT) ? s : 0;
}
int coop_keys_ready(void) { return fs_save_load_count() && save() != 0; }

static int row_read(uint64_t rows, int32_t i, Row *r) { return coop_get(rows + sizeof *r * (uint64_t)(uint32_t)i, r, sizeof *r); }
static int row_of(uint64_t place, int32_t *hint, Row *r) {
    uint64_t s = save(), rows = s ? coop_get64(s + AT_ROWS) : 0;
    int32_t low = 0, high = s ? (int32_t)coop_get32(s + AT_COUNT) - 1 : -1;
    if (!rows || !place) return 0;
    if (hint && *hint >= 0 && *hint <= high && row_read(rows, *hint, r) && r->key == place) return 1;
    while (low <= high) {
        int32_t middle = low + (high - low) / 2;
        if (!row_read(rows, middle, r)) return 0;
        if (r->key == place) { if (hint) *hint = middle; return 1; }
        if (r->key < place) low = middle + 1;
        else high = middle - 1;
    }
    return 0;
}
int coop_key_gone(uint64_t place, int32_t *hint) { Row r; return row_of(place, hint, &r) ? r.gone != 0 : COOP_KEY_NONE; }
uint32_t coop_key_resets(uint64_t place) { Row r; return row_of(place, NULL, &r) ? r.resets : COOP_RESET_NONE; }

static int is_there(uint64_t function, const uint32_t begins[4]) {   // another version's code is never called
    uint32_t has[4];
    static int told;
    if (coop_get(function, has, sizeof has) && !memcmp(has, begins, sizeof has)) return 1;
    if (!told++) rt_log("coop keys: the game's code is not the known one at 0x%llx: what others beat is not kept in this save", (unsigned long long)function);
    return 0;
}
static int key_write(Cpu *c, uint64_t place, int gone) {
    static const uint32_t begins[4] = {0xb40003c2, 0xaa0003e8, 0x91316000, 0xb940000a};
    uint64_t s = save();
    if (!s || written >= A_FRAME || ((coop_get32(s + AT_QUEUED) & QUEUED_BITS) + A_FRAME) * 2 >= coop_get32(s + AT_ROOM) || !is_there(KEY_WRITE, begins)) return 0;
    rt_call(c, KEY_WRITE, 3, s, (uint64_t)gone, place);
    return ++written;
}
int coop_key_set_gone(Cpu *c, uint64_t place) {
    static uint64_t flag;
    if (!flag) flag = game_flag_value_at(NOT_SAVED, 'B');
    if (!coop_keys_ready() || (flag && coop_get32(flag) & 0xff) || coop_moon_playing()) return 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < forget_n; i++) if (forget[i] == place) forget[i--] = forget[--forget_n], forget_changed = 1;
    plat_mutex_unlock(&lock);
    return key_write(c, place, 1);
}
int coop_mark_dead(Cpu *c, uint64_t actor) {
    static const uint32_t begins[4] = {0xd10103ff, 0xa9017bfd, 0xf90013f5, 0xa9034ff4};
    if (!is_there(MARK_DEAD, begins)) return 0;
    rt_call(c, MARK_DEAD, 2, actor, (uint64_t)1);
    return 1;
}

// ---- to come back

// The keys the session set for things the game would not bring back at the same time. The list is a file of the profile until the
// game has saved with all of them cleared: a save from before that has them still.
static void forget_path(char *path, size_t n) { snprintf(path, n, "%s/coop-key-repair.txt", rt_config()->profile); }
static void add(uint64_t place) {   // under the lock
    for (int i = 0; i < forget_n; i++) if (forget[i] == place) return;
    if (place && forget_n < FORGET) forget[forget_n++] = place;
}
static void forget_read(void) {
    char path[1024], line[64];
    forget_path(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) add(strtoull(line, NULL, 16));
    fclose(f);
    if (forget_n) rt_log("coop keys: %d things of an earlier session are still to come back in this save", forget_n);
}
static void forget_write(void) {
    char path[1024];
    forget_path(path, sizeof path);
    if (!forget_n) { remove(path); return; }
    FILE *f = fopen(path, "w");
    if (!f) return;
    for (int i = 0; i < forget_n; i++) fprintf(f, "%016llx\n", (unsigned long long)forget[i]);
    fclose(f);
}
void coop_key_forget(uint64_t place) {
    plat_mutex_lock(&lock);
    add(place), forget_changed = 1;
    plat_mutex_unlock(&lock);
}
void coop_keys_tick(Cpu *c) {
    static int read, at, all_clear;       // all_clear: how many in a row were
    static uint32_t saves;
    written = 0;
    plat_mutex_lock(&lock);
    if (!read) read = 1, forget_read();
    if (forget_changed) forget_changed = 0, all_clear = 0, forget_write();
    // A few a frame, round and round. Not while the game itself resets the table for a Blood Moon.
    for (int n = 0; n < (all_clear < forget_n ? 8 : 1) && forget_n && coop_keys_ready() && !coop_moon_playing(); n++) {
        if (at >= forget_n) at = 0;
        int gone = coop_key_gone(forget[at], NULL);
        if (gone == COOP_KEY_NONE) { forget[at] = forget[--forget_n], forget_changed = 1; continue; }
        if (gone) {
            all_clear = 0;
            if (!key_write(c, forget[at], 0)) break;
        } else if (++all_clear == forget_n) saves = fs_save_commit_count();
        at++;
    }
    if (forget_n && all_clear >= forget_n && fs_save_commit_count() != saves) {
        rt_log("coop keys: %d things may come back, and the save says so", forget_n);
        forget_n = 0, forget_changed = 1;
    }
    plat_mutex_unlock(&lock);
}
