// The weapon durability multiplier's wear hook (runtime/durability_mult.c host_durability_mult) without the game: the
// registered handler runs on a Cpu set up as the game's `add w9, w8, w9` finds it (x19 the actor's life component, w8 and
// w9 the two parts of the damage), with the setting stubbed and the actors in host memory.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RT_PATCH_PAGE 0x700472b000ull
#include "durability_mult.c"

static const char *mult = "1";
static unsigned version = 1;
const char *cfg_value(const char *name) { assert(!strcmp(name, "TOTK_DURABILITY_MULT")); return mult; }
const char *cfg_get(const char *name) { (void)name; return NULL; }
unsigned cfg_version(void) { return version; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void rt_log(const char *fmt, ...) { (void)fmt; }
static GuestFn hook;
static uint64_t hook_at;
void rt_register_host(uint64_t addr, GuestFn fn) { hook_at = addr, hook = fn; }

int mem_guest_readable(uint64_t a, uint64_t n) { (void)n; return a >= 0x10000; }

// Life components by number, each with an actor of its own
static struct { uint64_t pad[3], actor; } comps[4096];
static struct { uint64_t pad[0x218 / 8]; const char *name; } actors[4096];
static uint64_t comp_of(uint32_t id, const char *name) {
    static uint32_t ids[4096]; static int n;
    int i = 0;
    while (i < n && ids[i] != id) i++;
    if (i == n) assert(n < 4096), ids[n++] = id;
    actors[i].name = name, comps[i].actor = (uint64_t)(uintptr_t)&actors[i];
    return (uint64_t)(uintptr_t)&comps[i];
}

static void set(const char *m) { mult = m, version++; }

// The damage the hook leaves (its w9) of the parts w8 and w9 on component comp
static uint32_t damage(uint64_t comp, uint32_t w8, uint32_t w9) {
    static Cpu c;
    memset(&c, 0, sizeof c);
    c.x[8] = 0xdeadbeef00000000ull | w8, c.x[9] = 0xdeadbeef00000000ull | w9, c.x[19] = comp;
    hook(&c);
    assert(c.x[9] >> 32 == 0);   // a 32-bit result, as the add writes it
    assert(c.x[8] == (0xdeadbeef00000000ull | w8) && c.x[19] == comp);
    return (uint32_t)c.x[9];
}

// One hit on weapon `id` with `uses` left and wear w10 * w9, given as the second part: the uses left afterwards
static uint32_t hit(uint32_t id, uint32_t uses, uint32_t w10, uint32_t w9) {
    return uses - damage(comp_of(id, "Weapon_Sword_001"), 0, w10 * w9);
}

// Hits until `uses` reaches 0 at the current setting; the number of hits
static int hits_to_break(uint32_t comp, uint32_t uses) {
    int n = 0;
    while (uses) uses = hit(comp, uses, 1, 1), n++;
    return n;
}

int main(void) {
    assert(hook && hook_at == RT_PATCH_PAGE + 0xef0);
    // 1 (the default) and an older 0: the game's wear, exactly the sum (negative included)
    set("0");
    assert(hit(0x1000, 20, 1, 1) == 19 && hit(0x1000, 20, 3, 2) == 14 && hit(0x1000, 5, 0xffffffffu, 1) == 6);
    set("1");
    assert(hit(0x1000, 20, 1, 1) == 19 && hit(0x1000, 20, 3, 2) == 14 && hit(0x1000, 5, 0xffffffffu, 1) == 6);
    assert(hits_to_break(0x1000, 20) == 20);
    // whole multipliers: N times the hits, each item counting for itself
    set("2");
    assert(hits_to_break(0x2000, 20) == 40);
    set("3");
    assert(hits_to_break(0x3000, 20) == 60);
    set("5");
    assert(hits_to_break(0x5000, 20) == 100);
    // 1.5: two uses every three hits, 0, 1, 1, ...
    set("1.5");
    uint32_t u = 30;
    uint32_t seq[6];
    for (int i = 0; i < 6; i++) {
        uint32_t left = hit(0x1500, u, 1, 1);
        seq[i] = u - left, u = left;
    }
    assert(seq[0] == 0 && seq[1] == 1 && seq[2] == 1 && seq[3] == 0 && seq[4] == 1 && seq[5] == 1);
    assert(hits_to_break(0x1501, 30) == 45);
    // the slider's half steps and its top: 2.5 is 5/2, 10 the most, anything above counts as 10, junk as 1
    set("2.5");
    assert(hits_to_break(0x2500, 20) == 50);
    set("10");
    assert(hits_to_break(0x10000, 20) == 200);
    set("25");
    assert(hits_to_break(0x10001, 20) == 200);
    set("1.25");
    assert(hits_to_break(0x1250, 20) == 25);
    set("abc");
    assert(hits_to_break(0x1251, 20) == 20);
    // two items alternating keep separate remainders
    set("2");
    uint32_t a = 10, b = 10;
    for (int i = 0; i < 10; i++) a = hit(0xa000, a, 1, 1), b = hit(0xb000, b, 1, 1);
    assert(a == 5 && b == 5);
    // wear of 3 at 2x: 1, 2, 1, 2 ... (1.5 a hit on average)
    assert(hit(0xc000, 100, 3, 1) == 99 && hit(0xc000, 99, 3, 1) == 97);
    // zero and negative wear pass through untouched (the game adding uses back)
    assert(hit(0xd000, 10, 0, 5) == 10 && hit(0xd000, 10, 0xfffffffeu, 1) == 12);
    // more items than the table holds, each pushed out before its next hit: an item that comes back starts from zero, so
    // it may wear slower than its share but never faster
    set("3");
    static uint32_t many[600];
    for (int i = 0; i < 600; i++) many[i] = 1000;
    for (int r = 0; r < 30; r++)
        for (int i = 0; i < 600; i++) many[i] = hit(0x100000 + 0x10 * (uint32_t)i, many[i], 1, 1);
    for (int i = 0; i < 600; i++) assert(1000 - many[i] <= 10);
    // a few items in turn stay in the table and wear exactly
    for (int i = 0; i < 8; i++) many[i] = 1000;
    for (int r = 0; r < 30; r++)
        for (int i = 0; i < 8; i++) many[i] = hit(0x900000 + 0x10 * (uint32_t)i, many[i], 1, 1);
    for (int i = 0; i < 8; i++) assert(many[i] == 990);
    // both parts count, bows and shields are gear, and every other actor's damage is the game's at any setting
    set("10");
    assert(damage(comp_of(1, "Weapon_Bow_001"), 15, 5) == 2 && damage(comp_of(2, "Weapon_Shield_001"), 5, 15) == 2);
    assert(damage(comp_of(3, "Enemy_Bokoblin_Junior"), 15, 5) == 20 && damage(comp_of(4, "Player"), 0, 4) == 4);
    comps[0].actor = 0;   // no actor, or no name: the game's
    assert(damage((uint64_t)(uintptr_t)&comps[0], 3, 4) == 7);
    comps[0].actor = (uint64_t)(uintptr_t)&actors[0], actors[0].name = NULL;
    assert(damage((uint64_t)(uintptr_t)&comps[0], 3, 4) == 7);
    // back to 1 mid-way: the next hit is the game's again
    set("1");
    assert(hit(0x2000, 7, 1, 1) == 6);
    printf("durability_mult_check: ok\n");
    return 0;
}
