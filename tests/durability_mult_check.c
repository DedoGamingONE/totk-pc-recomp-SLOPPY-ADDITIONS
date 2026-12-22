// The weapon durability multiplier's wear hook (runtime/durability_mult.c host_durability_mult) without the game: the
// registered handler runs on a Cpu set up as the game's `msub w8, w10, w9, w8` finds it (x19 the item's durability
// component, w8 its current uses, w10 * w9 the wear), with the setting stubbed.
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

static void set(const char *m) { mult = m, version++; }

// One hit on component comp with `uses` left and wear w10 * w9: the uses left afterwards (the hook's w8)
static uint32_t hit(uint64_t comp, uint32_t uses, uint32_t w10, uint32_t w9) {
    static Cpu c;
    memset(&c, 0, sizeof c);
    c.x[8] = 0xdeadbeef00000000ull | uses, c.x[9] = w9, c.x[10] = w10, c.x[19] = comp;
    hook(&c);
    assert(c.x[8] >> 32 == 0);   // a 32-bit result, as the msub writes it
    return (uint32_t)c.x[8];
}

// Hits until `uses` reaches 0 at the current setting; the number of hits
static int hits_to_break(uint64_t comp, uint32_t uses) {
    int n = 0;
    while (uses) uses = hit(comp, uses, 1, 1), n++;
    return n;
}

int main(void) {
    assert(hook && hook_at == RT_PATCH_PAGE + 0xef0);
    // 1 (the default) and an older 0: the game's wear, exactly the msub (any product, negative included)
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
        for (int i = 0; i < 600; i++) many[i] = hit(0x100000 + 0x10 * (uint64_t)i, many[i], 1, 1);
    for (int i = 0; i < 600; i++) assert(1000 - many[i] <= 10);
    // a few items in turn stay in the table and wear exactly
    for (int i = 0; i < 8; i++) many[i] = 1000;
    for (int r = 0; r < 30; r++)
        for (int i = 0; i < 8; i++) many[i] = hit(0x900000 + 0x10 * (uint64_t)i, many[i], 1, 1);
    for (int i = 0; i < 8; i++) assert(many[i] == 990);
    // back to 1 mid-way: the next hit is the game's again
    set("1");
    assert(hit(0x2000, 7, 1, 1) == 6);
    printf("durability_mult_check: ok\n");
    return 0;
}
