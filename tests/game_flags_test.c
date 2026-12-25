// runtime/game_flags.c against a made-up GameData manager at the game's own address: every kind of value is found, read,
// written (with the copy a save keeps, where the function promises one) and refused past its end.
// Build and run: clang -std=gnu2x -Iruntime tests/game_flags_test.c -o game_flags_test (Windows, x86-64)
#include <stdarg.h>
#include <windows.h>

#include "../runtime/game_flags.c"

enum { TABLE_COUNT = 18 };
static uint8_t *manager;
static int bad;
#define CHECK(x) ((x) ? 0 : (bad++, printf("line %d: %s\n", __LINE__, #x)))

const int rt_game_version = 143;
void rt_log(const char *format, ...) { (void)format; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
int plat_mem_readable(uint64_t at, uint64_t n) {
    MEMORY_BASIC_INFORMATION m;
    return n && VirtualQuery((void *)(uintptr_t)at, &m, sizeof m) && m.State == MEM_COMMIT;
}
int plat_mem_read(uint64_t at, void *out, size_t n) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), (void *)(uintptr_t)at, out, n, &got) && got == n;
}
int game_player_life_set(int quarters) { return quarters > 0; }
const char *cfg_get(const char *name) { return getenv(name); }

static void put64(uint8_t *at, uint64_t v) { memcpy(at, &v, 8); }

// A table of n entries of `size` bytes named "<name>0", "<name>1", ..., in a map just big enough to make names collide.
static uint8_t *table(int index, uint32_t size, uint32_t n, const char *name) {
    uint32_t slots = n + n / 8 + 1, (*map)[2] = calloc(slots, 8);
    uint8_t *entries = calloc(n + 1, size), *head = manager + TABLES + index * TABLE_STEP;
    for (uint32_t i = 0; i < n; i++) {
        char full[64];
        snprintf(full, sizeof full, "%s%u", name, i);
        put64(entries + (size_t)size * i, 0x7003900000ull + (uint64_t)index);
        uint32_t s = game_flag_hash(full) % slots;
        while (map[s][0] || map[s][1]) s = (s + 1) % slots;
        map[s][0] = game_flag_hash(full), map[s][1] = i;
    }
    put64(head, index ? 0x7003900100ull : BOOL_VTABLE);
    put64(head + 8, n), put64(head + 16, (uint64_t)(uintptr_t)entries), put64(head + 24, (uint64_t)(uintptr_t)map);
    put64(head + 32, (uint64_t)slots << 32);
    return entries;
}

static uint64_t array(uint8_t *at, uint32_t count, uint32_t size) {
    uint64_t a = (uint64_t)(uintptr_t)calloc(count, size);
    put64(at, count), put64(at + 8, a);
    return a;
}

int main(void) {
    CHECK(game_flag_hash("") == 0 && game_flag_hash("test") == 0xba6bd213u && game_flag_hash("Hello, world!") == 0xc0363e43u);
    CHECK(game_flag_get(1) == -1);   // no manager yet
    uint8_t *page = VirtualAlloc((void *)(uintptr_t)(MANAGER_AT & ~0xffffull), 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    manager = calloc(1, 4096);
    if (!page) return printf("the game's address is taken\n"), 2;
    CHECK(game_flag_get(1) == -1);
    enum { N = 5000 };
    uint8_t *b = table(0, 24, N, "b"), *i = table(2, 40, N, "i"), *f = table(4, 40, 9, "f"), *e = table(6, 56, N, "e"), *v = table(10, 64, 40, "v");
    uint8_t *ia = table(3, 64, 30, "ia"), *ea = table(7, 64, 30, "ea"), *p2 = table(9, 72, 1, "p2"), *p3 = table(11, 72, 3, "p3");
    uint8_t *s = table(16, 264, 20, "s"), *sa = table(17, 144, 20, "sa");
    put64((uint8_t *)(uintptr_t)MANAGER_AT, (uint64_t)(uintptr_t)manager);
    char name[32], text[64];
    for (int k = 0; k < N; k++) {
        int32_t x;
        b[24 * k + 22] = k % 3 == 0, memcpy(i + 40 * k + 28, &k, 4);
        snprintf(name, sizeof name, "b%d", k);
        CHECK(game_flag_get(game_flag_hash(name)) == (k % 3 == 0));
        CHECK(game_flag_value_at(game_flag_hash(name), 'B') == (uint64_t)(uintptr_t)(b + 24 * k + 22));
        snprintf(name, sizeof name, "i%d", k);
        CHECK(game_int_get(game_flag_hash(name), &x) && x == k);
        CHECK(game_int_get(game_flag_hash(name), &x) && x == k);   // from memory now
        snprintf(name, sizeof name, "e%d", k);
        CHECK(game_flag_value_at(game_flag_hash(name), 'E') == (uint64_t)(uintptr_t)(e + 56 * k + 28));
        CHECK(game_flag_get(game_flag_hash(name)) == -1);
    }
    // written: the running value alone, or both
    CHECK(game_flag_set(game_flag_hash("b1"), 7) && b[24 + 22] == 1 && b[24 + 23] == 0);
    CHECK(!game_flag_set(game_flag_hash("nothing"), 1));
    int32_t two[2];
    CHECK(game_int_set(game_flag_hash("i0"), -5) && (memcpy(two, i + 28, 8), two[0] == -5 && two[1] == -5));
    CHECK(game_enum_set(game_flag_hash("e0"), 77) && (memcpy(two, e + 28, 8), two[0] == 77 && two[1] == 0));
    CHECK(game_flag_write_at(game_flag_value_at(game_flag_hash("e0"), 'E'), 'E', 78) && (memcpy(two, e + 28, 8), two[0] == 78 && two[1] == 78));
    CHECK(game_flag_write_at(game_flag_value_at(game_flag_hash("b4"), 'B'), 'B', 1) && b[24 * 4 + 22] == 1 && b[24 * 4 + 23] == 1);
    float x = 2.5f, y, pos[3] = {1, 2, 3}, got[3];
    memcpy(f + 40 * 8 + 28, &x, 4);
    CHECK(game_float_get(game_flag_hash("f8"), &y) && y == x);
    CHECK(game_vec3_set(game_flag_hash("v39"), pos) && game_vec3_get(game_flag_hash("v39"), got) && !memcmp(pos, got, 12) &&
          !memcmp(v + 64 * 39 + 0x30, pos, 12));
    // arrays
    int32_t *live = (int32_t *)(uintptr_t)array(ia + 64 * 7 + 0x20, 5, 4), *kept = (int32_t *)(uintptr_t)array(ia + 64 * 7 + 0x30, 5, 4), z;
    uint32_t h = game_flag_hash("ia7");
    CHECK(game_int_array_set(h, 4, 9) && live[4] == 9 && kept[4] == 9 && game_int_array_get(h, 4, &z) && z == 9);
    CHECK(!game_int_array_get(h, 5, &z) && !game_int_array_get(h, -1, &z) && !game_int_array_set(h, 5, 1));
    CHECK(game_flag_value_at(h, 'A') == (uint64_t)(uintptr_t)live && game_flag_copy_at(h, 'A') == (uint64_t)(uintptr_t)kept);
    CHECK(!game_flag_value_at(game_flag_hash("ia8"), 'A'));   // an empty one
    uint8_t *names = (uint8_t *)(uintptr_t)array(sa + 0x70, 3, 0x50), *names2 = (uint8_t *)(uintptr_t)array(sa + 0x80, 3, 0x50);
    h = game_flag_hash("sa0");
    CHECK(game_str_array_set(h, 2, "Item_Fruit_A") && !strcmp((char *)names + 0xac, "Item_Fruit_A") && !strcmp((char *)names2 + 0xac, "Item_Fruit_A"));
    CHECK(game_str_array_get(h, 2, text) && !strcmp(text, "Item_Fruit_A") && game_str_array_get(h, 1, text) && !text[0] && !game_str_array_get(h, 3, text));
    char *map = calloc(1, 64), *map2 = calloc(1, 64);
    put64(s + 264 + 0x68, (uint64_t)(uintptr_t)map), put64(s + 264 + 0xb8, (uint64_t)(uintptr_t)map2);
    h = game_flag_hash("s1");
    CHECK(game_str64_set(h, "MainField") && !strcmp(map2, "MainField") && game_str64_get(h, text) && !strcmp(text, "MainField"));
    CHECK(!game_str64_set(h, "0123456789012345678901234567890123456789012345678901234567890123") && !strcmp(map, "MainField"));
    uint64_t at, saved, base[3], size[3];
    uint32_t count;
    int each;
    uint64_t a = array(ea + 0x20, 300, 4), a2 = array(ea + 0x30, 300, 4), q = array(p2 + 0x28, 300, 8), q2 = array(p2 + 0x38, 300, 8);
    uint64_t r = array(p3 + 72 * 2 + 0x28, 6, 12), r2 = array(p3 + 72 * 2 + 0x38, 6, 12);
    CHECK(game_array_elems(game_flag_hash("ea0"), &at, &saved, &count, &each) && at == a && saved == a2 && count == 300 && each == 4);
    CHECK(game_array_elems(game_flag_hash("p20"), &at, &saved, &count, &each) && at == q && saved == q2 && count == 300 && each == 8);
    CHECK(game_array_elems(game_flag_hash("p32"), &at, &saved, &count, &each) && at == r && saved == r2 && count == 6 && each == 12);
    CHECK(!game_array_elems(game_flag_hash("ea1"), &at, &saved, &count, &each));
    CHECK(game_flag_tables(base, size) && base[1] == (uint64_t)(uintptr_t)e && size[0] == 24 * N && size[2] == 40 * N);
    // a new manager: nothing remembered from the old one
    CHECK(game_flag_get(game_flag_hash("b0")) == 1);
    manager = calloc(1, 4096);
    table(0, 24, N, "c");
    put64((uint8_t *)(uintptr_t)MANAGER_AT, (uint64_t)(uintptr_t)manager);
    CHECK(game_flag_get(game_flag_hash("b0")) == -1 && game_flag_get(game_flag_hash("c0")) == 0 && !game_int_get(game_flag_hash("i5"), &z));
    printf(bad ? "%d failed\n" : "game flags: all passed\n", bad);
    return bad != 0;
}
