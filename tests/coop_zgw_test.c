// Which flags hold a piece's own ZGW colours (coop_zgw.c), and what is told of them. No game.
// clang -std=gnu2x -Iruntime tests/coop_zgw_test.c
// With <GameDataList, unpacked> <table>: that every piece is as the table says (hash, five switches, five numbers, in hex).
#include <assert.h>
#include <stdarg.h>
#include "../runtime/coop_zgw.c"

static struct { uint32_t hash; int32_t value; } flag[32];
static int flags;
uint32_t game_flag_hash(const char *s) {
    size_t n = strlen(s), i = 0;
    uint32_t h = 0;
    for (; i < n; i += 4) {
        uint32_t w = 0;
        for (size_t j = i; j < n && j < i + 4; j++) w |= (uint32_t)(uint8_t)s[j] << 8 * (j - i);
        w *= 0xcc9e2d51u, w = w << 15 | w >> 17, h ^= w * 0x1b873593u;
        if (i + 4 <= n) h = (h << 13 | h >> 19) * 5 + 0xe6546b64u;
    }
    h ^= (uint32_t)n, h = (h ^ h >> 16) * 0x85ebca6bu, h = (h ^ h >> 13) * 0xc2b2ae35u;
    return h ^ h >> 16;
}
int game_int_get(uint32_t hash, int32_t *v) {
    for (int i = 0; i < flags; i++) if (flag[i].hash == hash) { *v = flag[i].value; return 1; }
    return 0;
}
int game_flag_get(uint32_t hash) { int32_t v; return game_int_get(hash, &v) ? v != 0 : -1; }
void rt_log(const char *f, ...) { (void)f; }
void *romfs_read_plain(const char *rel, size_t *n) { (void)rel, *n = 0; return NULL; }
int plat_thread_spawn(PlatThreadFn fn, void *arg, const char *name, size_t stack) { (void)fn, (void)arg, (void)name, (void)stack; return 1; }
uint64_t plat_now_ns(void) { return 0; }

static void put(const char *name, int32_t v) { flag[flags].hash = game_flag_hash(name), flag[flags++].value = v; }
static void *load(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END), *n = (size_t)ftell(f), rewind(f);
    char *b = malloc(*n + 1);
    assert(b && fread(b, 1, *n, f) == *n);
    fclose(f), b[*n] = 0;
    return b;
}

int main(int argc, char **argv) {
    static ZgwFamily made[4];
    static const char *const names[4] = {"Armor_1_Head", "Armor_2_Head", "Armor_9_Upper", "Armor_Default_Lower"};
    uint8_t c[10];
    char upgraded[3][48] = {"Armor_2_Head", "Armor_9_Upper", ""}, first[3][48] = {"Armor_1_Head", "Armor_9_Upper", "Armor_7_Lower"};
    assert(!coop_zgw_look(upgraded, c) && !state);   // no ZGW: nothing told, no file read
    put("ZGW.ArmorDye.Customization.Global.Skin", 1), put("ZGW.ArmorDye.Customization.Global.Hair", 2), put("ZGW.ArmorDye.Customization.Global.Eye", 3);
    assert(coop_zgw_look(upgraded, c) && state == 1 && !memcmp(c, (uint8_t[]){1, 2, 3, 1, 2, 0, 1, 2, 0, 0}, 10));   // not read yet
    for (int i = 0; i < 4; i++) {
        made[i].piece = game_flag_hash(names[i]);
        for (int k = 0; k < ZGW_KINDS; k++) made[i].own[k] = 100 * (i < 2 ? 1 : i) + k, made[i].value[k] = made[i].own[k] + 50;   // both heads are one family
    }
    qsort(made, 4, sizeof *made, by_first), families = made, families_n = 4, state = 2;
    assert(coop_zgw_look(upgraded, c) && !memcmp(c, (uint8_t[]){1, 2, 3, 1, 2, 0, 1, 2, 0, 0}, 10));   // no switch is on
#define OWN(at, v) (flag[flags].hash = (at), flag[flags++].value = 1, flag[flags].hash = (at) + 50, flag[flags++].value = (v))
    OWN(100, 7), OWN(203, 8), OWN(304, 9);
    assert(coop_zgw_look(upgraded, c) && !memcmp(c, (uint8_t[]){7, 2, 3, 1, 2, 8, 1, 2, 0, 9}, 10));   // an upgraded head, a chest, bare legs
    assert(coop_zgw_look(first, c) && !memcmp(c, (uint8_t[]){7, 2, 3, 1, 2, 8, 1, 2, 0, 0}, 10));
    flag[flags - 1].value = 22;
    assert(!coop_zgw_look(upgraded, c));   // out of range: nothing told

    ZgwFamily *f;
    uint8_t junk[64] = "YB\7\0\20\0\0\0\20\0\0\0\20\0\0\0\xc1\xff\xff\xff";
    assert(!coop_zgw_families(junk, sizeof junk, &f) && !f);
    if (argc == 3) {
        size_t n, m, count;
        uint8_t *file = load(argv[1], &n);
        char *want = load(argv[2], &m), *w = want;
        count = coop_zgw_families(file, n, &f);
        for (size_t i = 0; i < count; i++) {
            const uint32_t *v = &f[i].piece;
            for (int j = 0; j < 11; j++) assert(strtoul(w, &w, 16) == v[j]);
        }
        assert(count && strspn(w, "\n ") == strlen(w));
        uint32_t seed = 1;
        for (int r = 0; r < 60; r++) {   // a broken file: any answer, no crash
            size_t at = (seed = seed * 1664525u + 1013904223u) % n, short_n = r % 2 ? n : at + 1;
            uint8_t was = file[at];
            ZgwFamily *g;
            file[at] ^= (uint8_t)(1 + r), coop_zgw_families(file, short_n, &g), free(g), file[at] = was;
        }
        printf("%zu pieces as the table says; ", count);
    }
    puts("ZGW colours passed");
}
