// Beaten enemies of the map stay beaten for everyone, until a Blood Moon. "D <place>": it was beaten just now; with " r" some time
// ago (told to whoever comes in). "D? <place> <x y z> <player>": one stands here and the game that runs it says nothing of it; that
// game answers with a D line if it is beaten there. The list is kept beside the save, in coop-beaten.txt.
//
// A camp's chest opens once the save says that all of the camp are dead, and what the save calls dead the game does not load. So one
// beaten elsewhere is entered in the save here as if it had died here (coop_keys.c), and taken away if it stands here; the one just
// beaten in sight of this player dies instead, and drops what it has. A shrine is made anew at each visit: what is beaten in there
// is never shared.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_clock.h"
#include "coop_foes.h"
#include "coop_game.h"
#include "coop_keys.h"
#include "coop_known.h"
#include "coop_solo.h"
#include "host.h"

enum { MOST = 2048, SIEVE = 1 << 14, ASKS = 32, A_LOOK = 64 };
#define JUST_NOW_S 10.0
#define IN_SIGHT_M 100.0f
#define AGAIN_S 2.0
typedef struct {
    uint64_t place;
    double at, tried;        // at: when somebody beat it, 0 long ago; tried: when it was last entered in the save
    int32_t hint;            // where the save has it
    uint8_t theirs, unknown; // beaten in another game, or in an earlier session; the save has no such place
} Beaten;
static PlatMutex lock = PLAT_MUTEX_INIT;
static Beaten beaten[MOST];
static int beaten_n;
static uint64_t sieve[SIEVE / 64];   // most enemies are not in the list: one bit says so
static struct { uint64_t place; float p[3]; int by; } asks[ASKS];
static int asks_n;

static uint64_t *sieve_bit(uint64_t place, uint64_t *bit) {
    unsigned n = (unsigned)((place * 0x9e3779b97f4a7c15ull) >> 40) % SIEVE;
    *bit = 1ull << (n & 63);
    return &sieve[n >> 6];
}
static Beaten *entry(uint64_t place) {
    uint64_t bit;
    if (!place || !(*sieve_bit(place, &bit) & bit)) return NULL;
    for (int i = 0; i < beaten_n; i++) if (beaten[i].place == place) return &beaten[i];
    return NULL;
}
static void sieve_all(void) {
    uint64_t bit, *w;
    memset(sieve, 0, sizeof sieve);
    for (int i = 0; i < beaten_n; i++) w = sieve_bit(beaten[i].place, &bit), *w |= bit;
}
int coop_beaten(uint64_t place) {
    plat_mutex_lock_shared(&lock);
    int yes = entry(place) != NULL;
    plat_mutex_unlock_shared(&lock);
    return yes;
}

static void file_name(char *path, size_t n, const char *end) { snprintf(path, n, "%s/coop-beaten.txt%s", rt_config()->profile, end); }
static void file_write(void) {   // all of it, beside the old one first
    char path[1024], fresh[1024];
    file_name(path, sizeof path, ""), file_name(fresh, sizeof fresh, ".tmp");
    FILE *f = fopen(fresh, "w");
    if (!f) return;
    for (int i = 0; i < beaten_n; i++) fprintf(f, "%016llx\n", (unsigned long long)beaten[i].place);
    if (fclose(f)) return;
#ifdef _WIN32
    remove(path);
#endif
    rename(fresh, path);
}
static int enter(uint64_t place, int theirs, double at) {   // 1 when it is new; under the lock
    uint64_t bit;
    if (!place || coop_shrine_enemy(place) || entry(place)) return 0;
    if (beaten_n == MOST) memmove(beaten, beaten + 1, sizeof beaten - sizeof *beaten), beaten_n--, sieve_all();
    beaten[beaten_n++] = (Beaten){.place = place, .at = at, .tried = -1e9, .hint = -1, .theirs = (uint8_t)theirs};
    uint64_t *w = sieve_bit(place, &bit);
    *w |= bit;
    return 1;
}
static void enter_file(uint64_t place) {
    char path[1024];
    file_name(path, sizeof path, "");
    FILE *f = fopen(path, "a");
    if (f) fprintf(f, "%016llx\n", (unsigned long long)place), fclose(f);
}

void coop_beaten_start(void) {
    char path[1024], line[64];
    int shrine = 0;
    file_name(path, sizeof path, "");
    FILE *f = fopen(path, "r");
    if (!f) return;
    plat_mutex_lock(&lock);
    while (fgets(line, sizeof line, f)) {
        uint64_t place = *line == '#' ? 0 : strtoull(line, NULL, 16);
        if (place && coop_shrine_enemy(place)) shrine++, coop_key_forget(place);   // an old version listed them
        else enter(place, 1, 0);
    }
    fclose(f);
    if (shrine) file_write();
    if (beaten_n) rt_log("foes: %d enemies stay beaten until a Blood Moon", beaten_n);
    plat_mutex_unlock(&lock);
}
size_t coop_beaten_list(char *out, size_t cap, int *from, int ours) {
    size_t n = 0;
    plat_mutex_lock(&lock);
    for (; *from >= 0 && n + 32 < cap; ++*from) {
        if (*from >= beaten_n) { *from = -1; break; }
        if (!ours || !beaten[*from].theirs) n += (size_t)snprintf(out + n, cap - n, "D %llx r\n", (unsigned long long)beaten[*from].place);
    }
    plat_mutex_unlock(&lock);
    return n;
}
void coop_beaten_line(const char *line) {
    unsigned long long place;
    float p[3];
    int by;
    if (line[1] == '?') {
        if (sscanf(line, "D? %llx %f %f %f %d", &place, &p[0], &p[1], &p[2], &by) != 5 || by == coop_self()) return;
        plat_mutex_lock(&lock);
        if (asks_n < ASKS) asks[asks_n].place = place, memcpy(asks[asks_n].p, p, 12), asks[asks_n++].by = by;
        plat_mutex_unlock(&lock);
        return;
    }
    if (sscanf(line, "D %llx", &place) != 1) return;
    int late = strstr(line, " r") != NULL;
    plat_mutex_lock(&lock);
    int fresh = enter(place, 1, late ? 0 : coop_now());
    if (fresh) enter_file(place);
    plat_mutex_unlock(&lock);
    if (fresh && !late) rt_log("foes: %016llx was beaten in another game", place);
}
void coop_beaten_ask(uint64_t place, const float p[3]) {
    char line[96];
    snprintf(line, sizeof line, "D? %llx %.2f %.2f %.2f %d\n", (unsigned long long)place, p[0], p[1], p[2], coop_self());
    if (!coop_shrine_enemy(place)) coop_say(line);
}
static void tell(uint64_t place) {
    char line[32];
    snprintf(line, sizeof line, "D %llx\n", (unsigned long long)place);
    coop_say(line);
}

static void answer(void) {
    __typeof__(asks) got;
    plat_mutex_lock(&lock);
    int n = asks_n;
    memcpy(got, asks, sizeof asks), asks_n = 0;
    plat_mutex_unlock(&lock);
    for (int i = 0; i < n; i++) {
        uint64_t place = got[i].place;
        if (coop_shrine_enemy(place) || coop_foe_owner(place, got[i].p) != coop_self()) continue;
        if (!coop_beaten(place)) {
            if (coop_key_gone(place, NULL) != 1) continue;
            plat_mutex_lock(&lock);
            if (enter(place, 1, 0)) enter_file(place);   // beaten before this session
            plat_mutex_unlock(&lock);
        }
        rt_log("foes: player %d asked after %016llx: beaten here", got[i].by, (unsigned long long)place);
        tell(place);
    }
}
static void blood_moon(void) {
    static unsigned seen;
    unsigned moons = coop_moons_seen();
    if (moons == seen) return;
    seen = moons;
    plat_mutex_lock(&lock);
    for (int i = 0; i < beaten_n; i++) coop_key_forget(beaten[i].place);
    if (beaten_n) rt_log("foes: Blood Moon: %d beaten enemies may come back", beaten_n);
    beaten_n = 0, memset(sieve, 0, sizeof sieve);
    file_write();
    plat_mutex_unlock(&lock);
}
static void beaten_here(const Foe *f) {
    if (coop_shrine_enemy(f->place) || coop_solo_at(f->pos) >= 0) return;
    plat_mutex_lock(&lock);
    int fresh = enter(f->place, 0, coop_now());
    if (fresh) enter_file(f->place);
    plat_mutex_unlock(&lock);
    if (!fresh) return;
    rt_log("foes: %s (%016llx) is beaten here", f->name, (unsigned long long)f->place);
    tell(f->place);
}
static void beaten_there(Cpu *c, const Foe *f) {   // it stands here, and is beaten
    float me[3];
    plat_mutex_lock_shared(&lock);
    const Beaten *b = entry(f->place);
    double since = b && b->at ? coop_now() - b->at : 1e9;
    plat_mutex_unlock_shared(&lock);
    if (!b) return;
    int now = since < JUST_NOW_S;
    if (f->copy && !now) return;   // its game still has it: another life of it
    if (now && coop_actor_place(game_player_actor(), me)) {
        float x = me[0] - f->pos[0], y = me[1] - f->pos[1], z = me[2] - f->pos[2];
        if (x * x + y * y + z * z < IN_SIGHT_M * IN_SIGHT_M && coop_life_set(f->actor, 0)) {
            rt_log("foes: %s (%016llx) dies here too", f->name, (unsigned long long)f->place);
            return;
        }
    }
    if (coop_thing_state(f->actor) != 4) return;
    coop_mark_dead(c, f->actor);
    if (coop_thing_remove(c, f->actor)) rt_log("foes: %s (%016llx) is beaten elsewhere: taken away", f->name, (unsigned long long)f->place);
}
static void enter_in_save(Cpu *c, const Foe *foes, int n) {   // the ones that are not loaded here; some at each look
    static int next;
    double t = coop_now();
    if (!coop_keys_ready()) return;
    plat_mutex_lock(&lock);
    for (int i = 0; i < A_LOOK && i < beaten_n; i++) {
        Beaten *b = &beaten[next = (next + 1) % beaten_n];
        if (!b->theirs || b->unknown || (t - b->tried < AGAIN_S && t >= b->tried)) continue;
        int gone = coop_key_gone(b->place, &b->hint), loaded = 0;
        b->tried = t, b->unknown = gone == COOP_KEY_NONE;
        if (gone) continue;
        for (int k = 0; k < n && !loaded; k++) loaded = foes[k].place == b->place;
        if (!loaded && !coop_key_set_gone(c, b->place)) break;
    }
    plat_mutex_unlock(&lock);
}
void coop_beaten_tick(Cpu *c) {
    int n;
    const Foe *foes = coop_foes_here(&n);
    blood_moon();
    answer();
    for (int i = 0; i < n; i++) {
        if (!foes[i].place) continue;
        if (!foes[i].life && foes[i].life_was > 0 && !foes[i].copy) beaten_here(&foes[i]);
        else if (foes[i].life > 0) beaten_there(c, &foes[i]);
    }
    enter_in_save(c, foes, n);
}
