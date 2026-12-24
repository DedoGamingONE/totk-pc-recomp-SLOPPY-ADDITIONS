// Quest rewards and prizes (runtime/coop_rewards.c, coop_prizes.c) against a game played by this file.
//   clang -std=gnu2x -Wall -Wextra -O1 -Iruntime tests/coop_rewards_test.c runtime/coop_rewards.c runtime/coop_prizes.c -o t && ./t <empty folder>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_game.h"
#include "coop_rewards.h"
#include "cpu.h"
#include "host.h"
#include "platform/platform.h"

static int failed;
#define CHECK(x) do { if (!(x)) failed++, printf("%s:%d: %s\n", __FILE__, __LINE__, #x); } while (0)

// ---- the game
static uint64_t now_ms = 1000, event;
static uint32_t saves, loads;
static char profile[512], given[4096], story[64];
static int room = 1, rupees;
static int32_t points;
static uint32_t flags[64], finished[16];
static int nflags, nfinished;
static RtConfig config;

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
int game_flag_get(uint32_t f) { for (int i = 0; i < nflags; i++) if (flags[i] == f) return 1; return 0; }
int game_flag_set(uint32_t f, int on) { if (on && !game_flag_get(f)) flags[nflags++] = f; return 1; }
int game_int_get(uint32_t f, int32_t *v) { (void)f; *v = points; return 1; }
int game_int_set(uint32_t f, int32_t v) { (void)f; points = v; return 1; }
int game_str_array_get(uint32_t f, int i, char *out) { (void)f, (void)i, (void)out; return 0; }
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    va_list a;
    va_start(a, n);
    if (fn == 0x70021960a0ull) rupees += (int)va_arg(a, uint64_t);
    va_end(a);
    (void)c;
    return fn == 0x70020ae25cull ? (uint64_t)room : 0;
}
int coop_progress_has_item(const char *item) { return !strcmp(item, story); }
void coop_progress_give(Cpu *c, const char *item, int n) { (void)c; sprintf(given + strlen(given), "%s*%d ", item, n); }
int coop_progress_quest_state(uint32_t q) { for (int i = 0; i < nfinished; i++) if (finished[i] == q) return 1; return 0; }
int coop_progress_shared_flag(uint32_t f) { return f == game_flag_hash("HorseInnMemberPoint"); }
int plat_mem_read(uint64_t a, void *out, size_t n) {
    uint64_t v = a == 0x7003ada558ull ? 0x1000 : a == 0x1058 ? event : 0x2000;
    memcpy(out, &v, n);
    return 1;
}
uint64_t plat_now_ns(void) { return now_ms * 1000000; }
int plat_random(void *out, size_t n) { memset(out, 0x11, n); return 1; }
int plat_file_replace(const char *a, const char *b) { remove(b); return !rename(a, b); }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint32_t fs_save_commit_count(void) { return saves; }
uint32_t fs_save_load_count(void) { return loads; }
const RtConfig *rt_config(void) { return &config; }
void rt_log(const char *fmt, ...) { if (getenv("V")) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); puts(""); } }

// ---- helpers
static Cpu cpu;
static void run(int seconds) { for (int i = 0; i < seconds * 20; i++) now_ms += 50, coop_rewards_tick(&cpu, 1); }
static const char *sent(void) {
    static char out[8192];
    out[coop_rewards_lines(out, sizeof out - 1, 1, finished, nfinished)] = 0;
    return out;
}
static int took(const char *what) { int same = !strcmp(given, what); if (!same) printf("  given: '%s', not '%s'\n", given, what); *given = 0; return same; }
static int in_ledger(const char *line) {
    char path[600], text[256];
    int n = 0;
    snprintf(path, sizeof path, "%s/coop-quest-rewards.txt", profile);
    FILE *f = fopen(path, "r");
    while (f && fgets(text, sizeof text, f)) n += !strncmp(text, line, strlen(line));
    if (f) fclose(f);
    return n;
}

int main(int argc, char **argv) {
    snprintf(profile, sizeof profile, "%s", argc > 1 ? argv[1] : ".");
    config.profile = profile;
    char path[600];
    snprintf(path, sizeof path, "%s/coop-quest-rewards.txt", profile);
    FILE *f = fopen(path, "w");   // a ledger of an earlier build
    fputs("me 0000abcd\nown 00000001\nother 00000002\nrec 00000002 e i Item_Old 3 00000009\npaid 00000002 e i Item_Old 00000009\n"
          "rec 00000005 e i Item_Waits 1 00000009\n", f);
    fclose(f);
    coop_rewards_start(1);
    finished[nfinished++] = 2;
    run(20);
    CHECK(took(""));   // quest 5 is not finished here
    finished[nfinished++] = 5, coop_rewards_other(5);
    run(3);
    CHECK(took("Item_Waits*1 "));

    // This player's event: twice the same item, one of a story, rupees, stable points
    strcpy(story, "Obj_Story");
    event = 0x5000, run(1);
    coop_rewards_pouch_add("Item_A", 2, 1, 0), coop_rewards_pouch_add("Item_A", 1, 1, 0), coop_rewards_pouch_add("Obj_Story", 1, 1, 0);
    coop_rewards_rupee_add(100), coop_rewards_pouch_add("Armor_Chest", 1, 4, 1), points += 1;
    coop_rewards_step(0x10, 0x4c0a63f4, 1, 1), coop_rewards_step(0x11, 0x1234, 1, 1);
    CHECK(!*sent());
    event = 0, run(1);
    CHECK(!strcmp(sent(), "q 00000010 e i Item_A 3 0000abcd\nq 00000010 e r rupee 100 0000abcd\n"));
    // an event that passes an old quest by, one that ends none but gives armour, one that gives after a refusal
    event = 0x6000, run(1), coop_rewards_attempt(0x12), event = 0, run(1);
    CHECK(!*sent());
    event = 0x6000, run(1), coop_rewards_pouch_add("Armor_005_Head", 1, 4, 0), coop_rewards_pouch_add("Item_B", 1, 1, 0), event = 0, run(1);
    CHECK(!strcmp(sent(), "q 00000000 a i Armor_005_Head 1 0000abcd\n"));
    event = 0x6000, run(1), coop_rewards_attempt(0x13), coop_rewards_rupee_add(5), event = 0, run(1);
    CHECK(!strcmp(sent(), "q 00000013 e r rupee 5 0000abcd\n"));
    coop_rewards_step(0x04fa8876, 0x4c0a63f4, 0, 1);   // no event: the list
    CHECK(!strcmp(sent(), "q 04fa8876 t i PutRupee_Red 1 00000000\n"));

    // Others' lines: not during an event, one record a quest, not what is owned, held while the pouch is full
    finished[nfinished++] = 0x20, coop_rewards_other(0x20), event = 0x7000, run(1);
    coop_rewards_line("q 00000020 e i Item_C 2 00000007"), coop_rewards_line("q 00000020 e r rupee 50 00000007");
    coop_rewards_line("q 00000020 e i Item_D 1 00000008"), coop_rewards_line("q 00000010 e i Item_E 1 00000008");
    coop_rewards_line("q 00000000 a i Armor_005_Head 1 00000008"), coop_rewards_line("q 00000000 a i Armor_006_Head 1 00000008");
    run(5);
    CHECK(took("") && !rupees);
    event = 0, room = 0, run(5);
    CHECK(took(""));
    game_flag_set(game_flag_hash("IsGet.Armor_005_Head"), 1);
    room = 1, run(40);
    CHECK(took("Item_C*2 Armor_006_Head*1 ") && rupees == 50);
    CHECK(!in_ledger("paid 00000020"));
    // a load before the game saved: paid again; then a save: written down
    loads++, run(20);
    CHECK(!strncmp(given, "Item_", 5) && strstr(given, "Item_C*2") && rupees == 100);
    *given = 0;
    saves++, run(1), loads++, run(20);
    CHECK(took("") && in_ledger("paid 00000020") == 2);

    // A join: to a server only this profile's, then all
    coop_rewards_connected(), coop_rewards_world(0x77);
    CHECK(in_ledger("world 00000077") == 1 && in_ledger("own 00000010") == 1 && !in_ledger("rec"));
    coop_rewards_line("q 00000020 e i Item_C 2 00000007");
    CHECK(!strstr(sent(), "Item_C"));
    coop_rewards_connected();
    CHECK(strstr(sent(), "q 00000020 e i Item_C 2 00000007\n") != NULL);
    run(5), *given = 0;

    // Prizes: once, not while one is pending; ores: together, one notice
    game_flag_set(game_flag_hash("ShieldSurfing_Reward1_Get"), 1), game_flag_set(game_flag_hash("SkyIsland0001_ArmorGet"), 1);
    game_flag_set(game_flag_hash("MiniGame_SkyIsland0001_ArmorNotReceived"), 1);
    run(30);
    CHECK(took("Weapon_Shield_001*1 "));
    rupees = 0, coop_rewards_minigame_won(game_flag_hash("BallBring_MiniGame_GetGold")), run(5);
    CHECK(rupees == 300);
    coop_rewards_ore("Item_Ore_A", 1, 1), coop_rewards_ore("Item_Ore_B", 1, 1), coop_rewards_ore("Item_Ore_A", 2, 1), run(3);
    CHECK(took("Item_Ore_A*3 Item_Ore_B*1 "));
    puts(failed ? "FAILED" : "coop_rewards_test: all passed");
    return failed != 0;
}
