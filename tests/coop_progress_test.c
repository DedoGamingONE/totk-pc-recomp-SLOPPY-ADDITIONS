// Shared progress (runtime/coop_progress.c, coop_gifts.c, coop_story.c, coop_marks.c, coop_tallies.c) against a game played by this file.
//   clang -std=gnu2x -Wall -Wextra -O1 -Iruntime tests/coop_progress_test.c runtime/coop_{progress,gifts,story,marks,tallies}.c -o t
//   ./t host && ./t guest
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_game.h"
#include "coop_known.h"
#include "coop_progress.h"
#include "coop_share.h"
#include "cpu.h"
#include "platform/platform.h"

static int failed;
static void check(int ok, int line, const char *what) { if (!ok) failed++, printf("line %d: %s\n", line, what); }
#define CHECK(x) check(!!(x), __LINE__, #x)

// ---- the game
#define H game_flag_hash
enum { VALUES = 20000 };
typedef struct { int32_t live, saved; } Value;   // a bool: two bytes
static uint32_t name_of[VALUES];
static Value value[VALUES], save[VALUES];
static int nvalues, hosting, leads, menu, running_event;
static uint64_t now_ms = 100000;
static uint32_t loads;
static char given[8192], said[200000], calls[8192], map[64];
static int32_t life[8] = {12, 0, 0, 0, 12};
static uint32_t stamp_layer[300], stamp_kind[300], pin_colour[6];
static float stamp_place[300][2], pin_place[6][3];
static char keys[64][64], powers[64][64];
static int32_t key_count[64];
static uint64_t opened[32];
static int nopened;

uint32_t game_flag_hash(const char *s) {
    uint32_t h = 0, k, n = (uint32_t)strlen(s), i = 0;
    for (; i < n; i += 4) {
        k = 0;
        memcpy(&k, s + i, n - i < 4 ? n - i : 4);
        k *= 0xcc9e2d51, k = k << 15 | k >> 17, k *= 0x1b873593, h ^= k;
        if (n - i >= 4) h = h << 13 | h >> 19, h = h * 5 + 0xe6546b64;
    }
    h ^= n, h ^= h >> 16, h *= 0x85ebca6b, h ^= h >> 13, h *= 0xc2b2ae35;
    return h ^ h >> 16;
}
static int32_t *at(uint32_t h) {
    static uint32_t index[65536];
    uint32_t i = h & 65535;
    while (index[i] && name_of[index[i] - 1] != h) i = (i + 1) & 65535;
    if (!index[i]) name_of[nvalues] = h, index[i] = (uint32_t)++nvalues;
    return &value[index[i] - 1].live;
}
uint64_t game_flag_value_at(uint32_t h, char type) { (void)type; return (uint64_t)(uintptr_t)at(h); }
uint64_t game_flag_copy_at(uint32_t h, char type) { (void)type; return (uint64_t)(uintptr_t)(at(h) + 1); }
int game_flag_write_at(uint64_t a, char type, int32_t v) {
    if (type == 'B') ((uint8_t *)(uintptr_t)a)[0] = ((uint8_t *)(uintptr_t)a)[1] = v != 0; else *(int32_t *)(uintptr_t)a = v;
    return 1;
}
int game_flag_tables(uint64_t b[3], uint64_t s[3]) { b[0] = b[1] = b[2] = 1, s[0] = s[1] = s[2] = 1; return 1; }
int game_flag_get(uint32_t f) { return *(uint8_t *)at(f) != 0; }
int game_int_get(uint32_t f, int32_t *v) { *v = *at(f); return 1; }
int game_int_set(uint32_t f, int32_t v) { *at(f) = v; return 1; }
int game_str64_get(uint32_t f, char out[64]) { (void)f; strcpy(out, map); return 1; }
int game_str_array_get(uint32_t f, int i, char *out) {
    if (i >= 64) return 0;
    strcpy(out, f == H("Pouch.KeyItem.Content.Name") ? keys[i] : powers[i]);
    return 1;
}
int game_int_array_get(uint32_t f, int i, int32_t *v) { (void)f; *v = key_count[i]; return i < 64; }
int game_array_elems(uint32_t f, uint64_t *live, uint64_t *saved, uint32_t *count, int *size) {
    void *p = f == 0xd2025694 ? (void *)stamp_layer : f == 0x14d7f4c4 ? (void *)stamp_kind : f == 0xf24fc2e7 ? (void *)stamp_place
              : f == 0x1b62aa42 ? (void *)pin_colour : (void *)pin_place;
    *live = (uint64_t)(uintptr_t)p, *saved = 0;
    *size = p == (void *)stamp_place ? 8 : p == (void *)pin_place ? 12 : 4, *count = p == (void *)pin_colour || p == (void *)pin_place ? 6 : 300;
    return 1;
}
uint64_t game_player_life_addr(void) { return (uint64_t)(uintptr_t)life; }
int game_player_life_set(int q) { life[0] = q; return 1; }
uint64_t game_player_actor(void) { return 0x20000000; }

uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    uint64_t a[8] = {0};
    va_list v;
    va_start(v, n);
    for (int i = 0; i < n; i++) a[i] = va_arg(v, uint64_t);
    va_end(v);
    (void)c;
    if (fn == 0x70020986b0ull) {   // the pouch
        const char *item = *(const char **)(uintptr_t)a[1];
        char got[96];
        sprintf(given + strlen(given), "%s*%d ", item, (int)a[4]);
        snprintf(got, sizeof got, "IsGet.%s", item), *at(H(got)) = 1;
        for (int i = 0; i < 64 && !strncmp(item, "Obj_Story", 9); i++) if (!*keys[i]) { strcpy(keys[i], item), key_count[i] = -1; break; }
    }
    if (fn == 0x7001a43d9cull) sprintf(calls + strlen(calls), "%08x:%08x:%d ", (uint32_t)a[1], (uint32_t)a[2], (int)a[3]);
    if (fn == 0x7000b54c30ull) strcat(calls, "depths ");
    if (fn == 0x7002ab6dccull) opened[nopened++] = a[2];
    if (fn == 0x7002ab6c98ull) {
        for (int i = 0; i < nopened; i++) if (opened[i] == a[2]) return *(uint8_t *)(uintptr_t)a[1] = 1;
        return 0;
    }
    return 0;
}
int plat_mem_read(uint64_t a, void *out, size_t n) {
    uint64_t v = 0x20000000;
    if (a >> 32 == 0x70 || a < 0x30000000) memcpy(out, &v, n < 8 ? n : 8); else memcpy(out, (void *)(uintptr_t)a, n);
    return 1;
}
void coop_put(uint64_t a, const void *v, size_t n) { memcpy((void *)(uintptr_t)a, v, n); }
uint64_t coop_actor_near(const char *name, int whole, float m) { (void)name, (void)whole, (void)m; return 0; }
int coop_thing_remove(Cpu *c, uint64_t a) { (void)c, (void)a; return 1; }
uint64_t coop_record_place(uint64_t r) { (void)r; return 0; }
uint32_t menu_ui_open_mask(const char *const *names, int n) { (void)names, (void)n; return menu ? 3 : 1; }

// ---- the rest of the co-op
static uint32_t completed[64];
static int ncompleted;
// No coop_role here on purpose: the session begins after shared progress, which has to be told who hosts.
int coop_world_role(void) { return leads ? 1 : 2; }
void coop_say(const char *line) { strcat(said, line); }
void coop_rewards_start(int on) { (void)on; }
void coop_rewards_connected(void) {}
int coop_rewards_wants_all(void) { return 0; }
size_t coop_rewards_lines(char *o, size_t c, int r, const uint32_t *d, int n) { (void)o, (void)c, (void)r, (void)d, (void)n; return 0; }
void coop_rewards_line(const char *l) { (void)l; }
void coop_rewards_other(uint32_t q) { completed[ncompleted++] = q; }
void coop_rewards_step(uint32_t quest, uint32_t step, int in_event, int took) { (void)quest, (void)step, (void)in_event, (void)took; }
void coop_rewards_tick(Cpu *c, int r) { (void)c, (void)r; }
int coop_rewards_event_running(void) { return running_event; }
void coop_rewards_minigame_won(uint32_t f) { (void)f; }
int coop_rewards_had(const char *item) {
    char got[96];
    snprintf(got, sizeof got, "IsGet.%s", item);
    return game_flag_get(H(got));
}
const char *cfg_get(const char *n) { return strcmp(n, "TOTK_COOP_PROGRESS") ? NULL : "1"; }
uint64_t plat_now_ns(void) { return now_ms * 1000000; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint32_t fs_save_load_count(void) { return loads; }
void rt_log(const char *fmt, ...) { if (getenv("V")) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); puts(""); } }

// ---- helpers
static uint64_t stack[64];
static Cpu cpu;
static void run(double seconds) {
    for (int i = 0; i < seconds * 50; i++) {
        now_ms += 20, cpu.sp = (uint64_t)(uintptr_t)(stack + 40);
        coop_progress_tick(&cpu);
    }
}
static const char *sent(void) {   // since the last time
    static char out[600000];
    size_t n = coop_progress_lines(out, sizeof out - sizeof said);
    memcpy(out + n, said, strlen(said) + 1), *said = 0;
    return out;
}
static int has(const char *text, const char *fmt, ...) {
    char want[200];
    va_list a;
    va_start(a, fmt), vsnprintf(want, sizeof want, fmt, a), va_end(a);
    return strstr(text, want) != NULL;
}
static void hear(const char *fmt, ...) {
    char line[200];
    va_list a;
    va_start(a, fmt), vsnprintf(line, sizeof line, fmt, a), va_end(a);
    coop_progress_line(line);
}
static int took(char *log, const char *what) { int same = !strcmp(log, what); if (!same) printf("  '%s', not '%s'\n", log, what); *log = 0; return same; }
static void begin(uint32_t f, const uint32_t *order) { *at(f) = (int32_t)order[0]; }
static void save_game(void) { memcpy(save, value, sizeof save); }
static void load_game(void) { memcpy(value, save, sizeof save), loads++; }
#define CLEAR 0x62965740
#define SWORD_FLAG H("HaveMasterSword")

static void new_game(void) {
    for (int i = 0; i < COOP_COUNT(kProgressShrines); i++) begin(kProgressShrines[i], kShrinesOrder);
    for (int i = 0; i < COOP_COUNT(kProgressRoots); i++) begin(kProgressRoots[i], kRootsOrder);
    for (int i = 0; i < COOP_COUNT(kProgressPairs); i++) begin(kProgressPairs[i], kPairsOrder);
    for (int i = 0; i < COOP_COUNT(kProgressCrystals); i++) begin(kProgressCrystals[i], kCrystalsOrder);
    for (int i = 0; i < COOP_COUNT(kQuests); i++) *at(kQuests[i].flag) = (int32_t)kQuestSteps[kQuests[i].first];
    for (int i = 0; i < 300; i++) stamp_kind[i] = H("Invalid");
    for (int i = 0; i < 6; i++) pin_colour[i] = H("Invalid");
    *at(H("PlayerStatus.MaxLife")) = 12;
}
static int listed(uint32_t f) { return coop_progress_shared_flag(f); }

static void lists(void) {
    CHECK(listed(SWORD_FLAG) && listed(H("HorseInnMemberPoint")) && listed(H("DungeonState.Dungeon000")));
    CHECK(!listed(H("Npc_Goddess_UtuwaSum")) && !listed(H("ExchangedCaveMasterMedalNum")));   // what one player spent
    for (int i = 0; i < COOP_COUNT(kHeartEvents); i++) CHECK(listed(kHeartEvents[i]));
    for (int i = 0; i < COOP_COUNT(kKills); i++) CHECK(!listed(kKills[i].flag));              // these are sums
    for (int i = 1; i < COOP_COUNT(kTriggers); i++) CHECK(kTriggers[i - 1].group <= kTriggers[i].group);
    CHECK(coop_shrine_enemy(kShrineEnemies[0]) && coop_shrine_enemy(kShrineEnemies[COOP_COUNT(kShrineEnemies) - 1]) && !coop_shrine_enemy(5));
}

static void while_playing(void) {
    uint32_t once = kProgressOnce[7], shrine = kProgressShrines[4], seed = kProgressSeeds[9], pair = kProgressPairs[2], root = kProgressRoots[3];
    uint32_t free_int = kProgressFreeInts[0];
    sent();
    *at(once) = 1, run(1);
    CHECK(has(sent(), "G %x 1\n", once));
    run(1), CHECK(!*sent());
    hear("G %x 0", once), run(1), CHECK(game_flag_get(once));                       // never back

    menu = 1, hear("G %x %d", shrine, CLEAR), run(1);
    CHECK(*at(shrine) == (int32_t)kShrinesOrder[0] && took(given, ""));             // waits for the menu
    menu = 0, run(1), CHECK(*at(shrine) == CLEAR && took(given, "Obj_DungeonClearSeal*1 "));
    hear("G %x %d", shrine, CLEAR), run(1), CHECK(took(given, ""));
    CHECK(!has(sent(), "G %x", shrine));                                            // what came from outside is not said again
    hear("G %x 1", seed), hear("G %x %d", pair, kPairsOrder[1]), run(1), CHECK(took(given, "Obj_KorokNuts*3 "));
    hear("G %x %d", root, kRootsOrder[1]), *calls = 0, run(1), CHECK(took(calls, "depths "));

    // in the shrine another player clears: it waits, and this player's own altar pays
    shrine = H("DungeonState.Dungeon000"), strcpy(map, "Dungeon000");
    hear("G %x %d", shrine, CLEAR), run(2), CHECK(*at(shrine) != CLEAR);
    *at(shrine) = CLEAR, run(2), CHECK(took(given, "")), *map = 0;

    // a gate that goes to and fro says so only now and then, but ends right
    sent();
    int n = 0;
    for (int i = 1; i <= 40; i++) { *at(free_int) = i, run(.5); if (has(sent(), "G %x ", free_int)) n++; }
    CHECK(n == 6);
    run(61), CHECK(has(sent(), "G %x 40\n", free_int));
    // two at the same moment: the game that leads decides
    *at(free_int) = 50, run(.5), sent();
    hear("G %x 51", free_int), run(.5);
    CHECK(*at(free_int) == (leads ? 50 : 51) && has(sent(), "G %x 50\n", free_int) == leads);
    run(3), hear("G %x 52", free_int), run(1), CHECK(*at(free_int) == 52), sent();

    uint32_t heart = kHeartEvents[0];
    int before = life[4];
    hear("G %x 1", heart), run(1), CHECK(life[4] == before + 4 && life[0] == before + 4 && game_flag_get(heart));
}

static void quests(void) {
    int q = 0;
    while (kQuests[q].count < 5) q++;
    uint32_t f = kQuests[q].flag, name = kQuests[q].quest;
    const uint32_t *step = kQuestSteps + kQuests[q].first;
    int last = kQuests[q].count - 1;
    char want[64];
    CHECK(step[last] == COMPLETE_STEP && coop_step_flag(name) == f);
    sent(), *calls = 0;
    hear("G %x %d", f, step[2]), run(1);
    snprintf(want, sizeof want, "%08x:%08x:0 ", name, step[2]);
    CHECK(took(calls, want));
    *at(f) = (int32_t)step[1], run(1), CHECK(!*sent());                 // on its way
    *at(f) = (int32_t)step[2], run(1), CHECK(!*sent());
    *at(f) = (int32_t)step[3], run(1), CHECK(has(sent(), "G %x %d\n", f, (int)step[3]));
    run(12);
    CHECK(coop_progress_quest_state(name) == 0);
    hear("G %x %d", f, COMPLETE_STEP), run(1), CHECK(coop_progress_quest_state(name) == 1 && completed[ncompleted - 1] == name);
    *calls = 0, *at(f) = (int32_t)step[1], run(12);                     // the game's book did not take it: again
    CHECK(has(calls, "%08x:%08x", name, COMPLETE_STEP));
    run(2), hear("G %x %d", f, step[1]), run(1), CHECK(*at(f) == COMPLETE_STEP);
    CHECK(coop_progress_quest_state(0x12345) == -2);
    *calls = 0;
}

static void story(void) {
    sent(), *given = 0;
    strcpy(keys[0], "Obj_StoryA"), key_count[0] = -1, *at(H("IsGet.Obj_StoryA")) = 1, run(2);
    CHECK(has(sent(), "A Obj_StoryA\n"));
    strcpy(keys[1], "Obj_Counted"), key_count[1] = 3, run(2), CHECK(!*sent());
    hear("A Obj_StoryB"), hear("A Obj_StoryA"), run(4), CHECK(took(given, "Obj_StoryB*1 ") && !*sent());
    CHECK(coop_progress_has_item("Obj_StoryB") == 1 && coop_progress_has_item("Obj_StoryC") == 0);
    *keys[0] = 0, run(3), hear("A Obj_StoryA"), run(4), CHECK(took(given, ""));            // the story took it
    hear("A Obj_Never"), run(70), CHECK(took(given, "Obj_Never*1 "));                      // had it: it is somewhere
    hear("S Obj_SageWill 1 %llx", (unsigned long long)kWillChests[3]), run(4);
    CHECK(took(given, "Obj_SageWill*1 ") && nopened == 1 && opened[0] == kWillChests[3] && !*sent());
    opened[nopened++] = kWillChests[5], run(2), CHECK(has(sent(), "S Obj_SageWill 1 %llx\n", (unsigned long long)kWillChests[5]));
    CHECK(took(given, ""));
    hear("G %x 1", SWORD_FLAG), run(5), CHECK(took(given, "Weapon_Sword_070*1 "));
}

static void marks(void) {
    uint32_t pot = H("Pot"), sword = H("Sword"), none = H("Invalid");
    sent();
    stamp_layer[0] = 7, stamp_place[0][0] = 10.25f, stamp_place[0][1] = -20, stamp_kind[0] = pot, run(2);
    CHECK(has(sent(), "M + 7 %x 10.2 -20.0\n", pot));
    hear("M + 8 %x 10.2 -20.0", sword), run(2), CHECK(stamp_kind[1] == sword && !*sent());
    hear("M + 7 %x 10.0 -20.0", pot), run(1), CHECK(stamp_kind[2] == none);
    hear("M - %x 10.2 -20.0", pot), run(2), CHECK(stamp_kind[0] == none && !*sent());
    stamp_kind[1] = none, run(2), CHECK(has(sent(), "M - %x 10.2 -20.0\n", sword));
    hear("Q 2 %x 1.00 2.00 3.00", H("Yellow")), run(2);
    CHECK(pin_colour[2] == H("Yellow") && pin_place[2][2] == 3 && has(sent(), "Q 2 %x 1.00 2.00 3.00\n", H("Yellow")) == leads);
    pin_colour[2] = none, run(2), CHECK(has(sent(), "Q 2 -\n"));
}

static void tallies(void) {
    int32_t *n = at(kKills[0].flag);
    char want[48];
    sent();
    snprintf(want, sizeof want, "N %08x 2\n", kKills[0].flag);
    *n += 2, run(2), CHECK(!strcmp(sent(), want));
    hear("N %x 5", kKills[0].flag), run(2), CHECK(*n == 7 && !*sent());
    coop_progress_copy_defeated(kKills[0].enemy), ++*n, run(2), CHECK(*n == 7 && !*sent());
}

static void reload(void) {
    uint32_t seed = kProgressSeeds[20], own = kProgressSeeds[21];
    save_game(), sent(), *given = 0;
    hear("G %x 1", seed), *at(own) = 1, run(2), CHECK(took(given, "Obj_KorokNuts*1 "));
    CHECK(has(sent(), "G %x 1\n", own));
    memset(keys, 0, sizeof keys);
    load_game(), run(1), CHECK(!game_flag_get(seed) && took(given, ""));
    run(3), CHECK(game_flag_get(seed) && game_flag_get(own));       // both again, and what belongs to them
    CHECK(has(given, "Obj_KorokNuts*2 ")), *given = 0;
    CHECK(!has(sent(), "G %x", seed));
}

static void emptying(void) {   // "Continue" empties the flags seconds before the save is in them, and a new game begins with some set
    uint32_t first = kProgressOnce[300], gate = kProgressFree[5], quest = kQuests[7].flag;
    for (int i = 200; i < 210; i++) *at(kProgressOnce[i]) = 1;
    *(uint8_t *)at(gate) = 1, run(2), save_game(), load_game(), run(4), sent(), *given = 0;
    memset(value, 0, sizeof value), new_game(), *at(first) = 1, *at(quest) = (int32_t)kQuestSteps[kQuests[7].first + 1];
    run(6), CHECK(!*sent() && !*given);
    load_game(), run(4), CHECK(!*sent() && !*given && !game_flag_get(first) && game_flag_get(gate) && game_flag_get(kProgressOnce[205]));
}

static void joining(void) {   // the guest comes back to a world that went on
    uint32_t mine = kProgressOnce[100], theirs = kProgressOnce[101], shrine = kProgressShrines[50], gate = kProgressFree[2];
    coop_progress_connected(), run(1), sent();
    *at(mine) = 1, *at(shrine) = (int32_t)kShrinesOrder[2], *(uint8_t *)at(gate) = 1, run(1), CHECK(!has(sent(), "G "));
    hear("G %x 1", theirs), hear("G %x %d", shrine, kShrinesOrder[1]), hear("G %x 0", gate), run(1), CHECK(!game_flag_get(theirs));
    hear("G!"), run(1);
    const char *s = sent();
    CHECK(game_flag_get(theirs) && !game_flag_get(gate) && *at(shrine) == (int32_t)kShrinesOrder[2]);
    CHECK(has(s, "G %x 1\n", mine) && has(s, "G %x %d\n", shrine, kShrinesOrder[2]) && !has(s, "G %x", theirs) && !has(s, "G!"));
    // Hestu got further here: all of his is from here
    coop_progress_connected(), run(1);
    *at(H("OldKorok_AtTravel")) = 1, hear("G %x 1", H("OldKorok_Helped")), hear("G!"), run(1);
    CHECK(has(sent(), "G %x 1\n", H("OldKorok_AtTravel")) && !game_flag_get(H("OldKorok_Helped")));
    // the first on a server tells everything
    coop_progress_connected(), hear("G?"), run(1), s = sent();
    CHECK(has(s, "G %x 1\n", mine) && has(s, "\nG!\n"));
}
static void welcoming(void) {   // hosting
    sent(), coop_progress_connected(), run(1);
    const char *s = sent();
    CHECK(has(s, "G %x 1\n", kProgressOnce[7]) && has(s, "\nG!\n") && has(s, "A Obj_StoryB\n") && has(s, "S Obj_SageWill"));
    hear("G!"), run(1), CHECK(!*sent());
}

int main(int n, char **a) {
    hosting = leads = n > 1 && !strcmp(a[1], "host");
    new_game();
    coop_progress_start(hosting);
    run(3);
    if (!hosting) CHECK(!*sent()), coop_progress_connected(), run(1), hear("G!"), run(1);
    lists(), while_playing(), quests(), story();
    if (hosting) welcoming();
    marks(), tallies(), reload(), emptying();
    if (!hosting) joining();
    printf("progress (%s): %s\n", hosting ? "host" : "guest", failed ? "FAILED" : "ok");
    return failed != 0;
}
