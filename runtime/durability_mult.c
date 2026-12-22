// Weapon durability multiplier (TOTK_DURABILITY_MULT, the Gameplay slider "Weapon durability"): weapons, bows and
// shields wear 1 to 10 times slower (the slider moves in steps of 0.5) and still break.
//
// A weapon, bow or shield is an actor with a life component, and its uses are that component's life: a hit it lands or
// takes is damage to it. The component's update (1.2.1 main+0x64b264, 1.4.3 main+0x4400b0, the same for every actor) adds
// the two parts of the damage with `add w9, w8, w9` before it takes the sum from the life; x19 is the component, its
// actor at +0x18. The set `durability_mult` turns that add into a call here (page+0xef0), which changes the sum only
// for actors whose name starts with Weapon_. Wear is whole uses, mostly one a hit, so dividing it would round every hit
// to zero or one: instead each component keeps a remainder. The multiplier is held as a reduced fraction num/den; a
// hit's wear times den goes into the remainder, and as many whole uses as fit (the remainder over num) are taken: at
// 1.5x (3/2) a weapon takes 0, 1, 1, 0, 1, 1, ..., at 2.5x (5/2) two uses in five hits and at 3x (3/1) one in three.
// Zero or negative sums pass through unchanged.
//
// The remainders sit in a small table keyed by the component's address. A component freed and reused for another
// item may inherit a remainder, which is under one use. The table holds the last 256 components; an item pushed out
// starts again from zero and loses the part of a use it had built up, so it wears slower, never faster.
//
// The infinite durability cheat (native_durability) puts the uses back to the maximum whatever was taken; the menu hides
// this row while it is on.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define HOST_DURABILITY_MULT (RT_PATCH_PAGE + 0xef0)

// The multiplier as a reduced fraction num/den from the setting, to two decimals and clamped to 1..10: "2.5" 5/2,
// "3" 3/1. 1, 0 (an older "game's wear" value) and anything unreadable give 1/1, the game's wear. Read again whenever
// the settings changed (cfg_version), so a change applies at the next hit. Called with the lock held.
static void mult_ratio(uint32_t *num, uint32_t *den) {
    static unsigned seen = ~0u;
    static uint32_t n = 1, d = 1;
    unsigned v = cfg_version();
    if (v != seen) {
        double x = strtod(cfg_value("TOTK_DURABILITY_MULT"), NULL);
        n = 1, d = 1;
        if (x > 1) {
            if (x > 10) x = 10;
            n = (uint32_t)(x * 100 + 0.5), d = 100;
            uint32_t a = n, b = d;   // gcd(n, d)
            while (b) { uint32_t t = a % b; a = b, b = t; }
            n /= a, d /= a;
        }
        seen = v;
    }
    *num = n, *den = d;
}

#define SLOTS 256
static struct { uint64_t comp; uint32_t rem; uint32_t used; } slots[SLOTS];
static uint32_t tick;
static PlatMutex lock = PLAT_MUTEX_INIT;

// The uses to take now for `wear` uses of wear on component `comp`, at num/den. Called with the lock held.
static uint32_t take(uint64_t comp, uint32_t wear, uint32_t num, uint32_t den) {
    int at = -1, old = 0;
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].comp == comp) { at = i; break; }
        if (slots[i].used < slots[old].used) old = i;
    }
    if (at < 0) at = old, slots[at].comp = comp, slots[at].rem = 0;
    slots[at].used = ++tick;
    uint64_t units = (uint64_t)slots[at].rem + (uint64_t)wear * den;
    slots[at].rem = (uint32_t)(units % num);
    return (uint32_t)(units / num);
}

// 1 when life component comp belongs to a weapon, bow or shield: its actor at +0x18, the actor's name at +0x218
static int is_gear(uint64_t comp) {
    static const char prefix[] = "Weapon_";
    enum { N = sizeof prefix - 1 };
    if (!mem_guest_readable(comp + 0x18, 8)) return 0;
    uint64_t actor = *(volatile uint64_t *)(uintptr_t)(comp + 0x18);
    if (!actor || !mem_guest_readable(actor + 0x218, 8)) return 0;
    uint64_t name = *(volatile uint64_t *)(uintptr_t)(actor + 0x218);
    return name && mem_guest_readable(name, N) && !memcmp((const void *)(uintptr_t)name, prefix, N);
}

static void host_durability_mult(Cpu *c) {
    uint32_t sum = (uint32_t)c->x[8] + (uint32_t)c->x[9], num, den, t = sum;   // the original add w9, w8, w9
    c->x[9] = sum;   // a 32-bit write zeroes the upper half
    if ((int32_t)sum <= 0 || !is_gear(c->x[19])) return;   // every actor's update comes here, nearly always with 0
    plat_mutex_lock(&lock);
    mult_ratio(&num, &den);
    if (num != den) t = take(c->x[19], sum, num, den);
    plat_mutex_unlock(&lock);
    c->x[9] = t;
    // TOTK_DURABILITY_MULT_LOG=1 (environment only): the first 40 hits
    static int logged;
    const char *lg = cfg_get("TOTK_DURABILITY_MULT_LOG");
    if (logged < 40 && lg && !strcmp(lg, "1"))
        logged++, rt_log("durability mult: comp %#llx wear %u at %u/%u -> takes %u", (unsigned long long)c->x[19], sum, num,
                         den, t);
}

__attribute__((constructor)) static void durability_mult_register(void) {
    rt_register_host(HOST_DURABILITY_MULT, host_durability_mult);
}

#endif
