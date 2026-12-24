// The low-memory guard's rule (runtime/heap_guard.c heap_guard_fit) and its one-time reading of the system.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "heap_guard.h"

static uint64_t t_room, t_ram;
static int reads, logs, bad;
void plat_mem_start_room(uint64_t *room, uint64_t *ram) { reads++, *room = t_room, *ram = t_ram; }
const char *cfg_get(const char *k) { return getenv(k); }
void rt_log(const char *f, ...) { (void)f, logs++; }

#define GIB (1ull << 30)
#define MIB_KIB 1024ull
static void check(int ok, const char *what) { if (!ok) printf("FAILED: %s\n", what), bad++; }

int main(int argc, char **argv) {
    const uint64_t slider = 16384 * MIB_KIB, pack = 3300 * MIB_KIB, patch = 464 * MIB_KIB, step = 128 * MIB_KIB;
    int low;
    if (argc > 1) {   // off: the setting leaves the growth alone on any PC
        t_room = GIB, t_ram = 8 * GIB;
        check(heap_guard_tex_kib(slider, pack, 13, &low) == slider && !low, "TOTK_TEX_HEAP_GUARD=0");
        return bad;
    }
    check(heap_guard_fit(0, 0, 13, 0, 0, &low) == 0 && !low, "no growth wanted");
    check(heap_guard_fit(slider, pack, 13, UINT64_MAX, UINT64_MAX, &low) == slider && !low, "unknown system");
    check(heap_guard_fit(slider + patch, patch, 13, 100 * GIB, 64 * GIB, &low) == slider + patch && !low, "64 GB PC");
    // a large page file does not help past half of the RAM
    uint64_t k = heap_guard_fit(slider, pack, 13, 90 * GIB, 32 * GIB, &low);
    check(k < slider && k > slider - 2048 * MIB_KIB && k * 113 / 100 <= (16 * GIB >> 10) && !low, "32 GB PC, half the RAM");
    check(k % step == 0, "whole slider steps");
    // little left to hand out
    k = heap_guard_fit(slider, pack, 0, 24 * GIB, 64 * GIB, &low);
    check(k > pack && k <= (24 * GIB >> 10) && k < slider && !low, "short of commit");
    // the packs' room is never cut
    check(heap_guard_fit(slider, pack, 13, GIB, 16 * GIB, &low) == pack && low, "packs keep their room, warned");
    check(heap_guard_fit(pack, pack, 13, GIB, 16 * GIB, &low) == pack && low, "packs alone, warned");
    check(heap_guard_fit(pack, pack, 13, 60 * GIB, 16 * GIB, &low) == pack && !low, "packs alone, enough memory");
    check(heap_guard_fit(slider, 0, 0, GIB, 64 * GIB, &low) == 0 && !low, "no pack: down to none");
    check(heap_guard_fit(pack, slider, 0, GIB, 64 * GIB, &low) == pack && low, "a request already cut by another limit");
    // never more than wanted, never under the need, and never rising as memory falls
    uint64_t last = UINT64_MAX;
    for (uint64_t r = 80 * GIB; r; r -= GIB / 2) {
        k = heap_guard_fit(slider, pack, 13, r, 64 * GIB, &low);
        check(k <= slider && k >= pack && k <= last, "monotonic");
        last = k;
    }
    // one reading per start, though the room shrinks as soon as the game has its heap
    t_room = 30 * GIB, t_ram = 64 * GIB;
    uint64_t a = heap_guard_tex_kib(slider, pack, 13, &low);
    t_room = GIB;
    check(heap_guard_tex_kib(slider, pack, 13, &low) == a && reads == 1 && a < slider, "one reading per start");
    return bad;
}
