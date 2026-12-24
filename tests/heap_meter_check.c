// The texture heap meter (runtime/heap_meter.c) on an allocator laid out by hand: the sum over several size classes, the
// peak, and lists that are broken or caught half changed. Built once per game version (-DTEST_VERSION), whose offsets
// and link units differ.
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "heap_meter.c"

const int rt_game_version = TEST_VERSION;
uint64_t test_base;
static uint64_t now_ms = 1000;
uint64_t plat_now_ns(void) { return now_ms * 1000000; }
void rt_log(const char *fmt, ...) { (void)fmt; }

static _Alignas(16) uint8_t mem[1 << 20];
int mem_guest_readable(uint64_t a, uint64_t n) {
    uint64_t lo = (uint64_t)(uintptr_t)mem;
    return a >= lo && a + n <= lo + sizeof mem;
}

#define V143 (TEST_VERSION == 143)
#define POOL 0x130000000ull
#define SIZE (6000ull << 20)
static uint8_t *const alloc = mem + 0x1000;
static uint8_t *block(int i) { return mem + 0x8000 + 0x48 * i; }
static void put(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

static void link_to(int from, int to) {
    int64_t d = block(to) - block(from);
    put32(block(from) + 0x28, from == to ? (uint32_t)(V143 ? 0 : -10) : (uint32_t)(V143 ? d / 8 : (d - 0x28) / 4));
}
static void make(int i, uint64_t at, uint64_t n) {
    put32(block(i), 0xd15ab1ed), put(block(i) + 0x18, POOL + at), put(block(i) + 0x20, n);
}
static void list(int row, int class, int first) {
    uint32_t rows, classes;
    memcpy(&rows, alloc + 0x40, 4), memcpy(&classes, alloc + 0x44 + 4 * row, 4);
    put32(alloc + 0x40, rows | 1u << row), put32(alloc + 0x44 + 4 * row, classes | 1u << class);
    put(alloc + (V143 ? 0xc0 : 0xb0) + row * 256 + class * 8, (uint64_t)(uintptr_t)block(first));
}
static int sample(uint64_t *u, uint64_t *p, uint64_t *s) {
    now_ms += 1000;
    heap_meter_frame();
    return heap_meter_tex(u, p, s);
}

int main(void) {
    // main+slot -> variable -> manager -> allocator, all inside mem
    uint64_t slot = V143 ? 0x3966068 : 0x4635730, u, p, s;
    uint8_t *manager = mem + 0x200;
    test_base = (uint64_t)(uintptr_t)mem + 0x100 - slot;
    assert(!sample(&u, &p, &s));   // no pool yet
    put(mem + 0x100, (uint64_t)(uintptr_t)(mem + 0x180));
    put(mem + 0x180, (uint64_t)(uintptr_t)manager);
    assert(!sample(&u, &p, &s));
    put(manager + 0x40, (uint64_t)(uintptr_t)alloc);
    put(alloc + (V143 ? 0x1f28 : 0x1c18), POOL), put(alloc + (V143 ? 0x1f30 : 0x1c20), SIZE);
    assert(sample(&u, &p, &s) && u == SIZE && p == SIZE && s == SIZE);   // no free block: full
    M.peak = 0;

    // three blocks in one class (forward and backward links), one in the last row, one alone in the first
    make(0, 0, 5 << 20), make(1, 8 << 20, 6 << 20), make(2, 16 << 20, 7 << 20);
    link_to(0, 2), link_to(2, 1), link_to(1, 0), list(18, 3, 0);
    make(3, 32 << 20, 4500ull << 20), link_to(3, 3), list(V143 ? 29 : 26, 31, 3);
    make(4, 5000ull << 20, 24), link_to(4, 4), list(0, 1, 4);
    uint64_t want = SIZE - ((5 + 6 + 7 + 4500ull) << 20) - 24;
    assert(sample(&u, &p, &s) && u == want && p == want && s == SIZE);
    assert(M.largest == 4500ull << 20 && M.blocks == 5);

    // more in use raises the peak, less keeps it
    put(block(3) + 0x20, 4000ull << 20);
    assert(sample(&u, &p, &s) && u == want + (500ull << 20) && p == u);
    put(block(3) + 0x20, 4500ull << 20);
    assert(sample(&u, &p, &s) && u == want && p == want + (500ull << 20));

    // a broken list keeps the last good values: a taken block, a link out of the memory, a size past the pool, a loop
    // that never returns to its head
    uint64_t misses = M.misses;
    put32(block(1), 0xa110c8ed);
    assert(sample(&u, &p, &s) && u == want && M.misses == ++misses);
    put32(block(1), 0xd15ab1ed), put32(block(1) + 0x28, 0x7ffffff0);
    assert(sample(&u, &p, &s) && u == want && M.misses == ++misses);
    link_to(1, 0), put(block(1) + 0x20, SIZE);
    assert(sample(&u, &p, &s) && u == want && M.misses == ++misses);
    make(1, 8 << 20, 0), link_to(2, 1), link_to(1, 2);
    assert(sample(&u, &p, &s) && u == want && M.misses == ++misses);
    make(1, 8 << 20, 6 << 20), link_to(1, 0);
    assert(sample(&u, &p, &s) && u == want && M.misses == misses);

    // two samples closer than the interval: one read
    uint64_t tries = M.tries;
    heap_meter_frame();
    assert(M.tries == tries);
    puts("heap meter: ok");
    return 0;
}
