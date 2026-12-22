// Checks runtime/quick_travel.c on event flow files given on the command line: the values it changes, that nothing else
// moves, and that damaged copies (cut short, or with one pointer or count spoiled) are refused or patched without a
// read or write outside the buffer (quick_travel_check.py --sanitize sees one).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quick_travel.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static void file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("FAIL cannot open %s\n", path); fails++; return; }
    fseek(f, 0, SEEK_END);
    size_t n = (size_t)ftell(f);
    rewind(f);
    uint8_t *a = malloc(n), *b = malloc(n);
    CHECK(fread(a, 1, n, f) == n, "%s: short read", path);
    fclose(f);
    memcpy(b, a, n);
    unsigned was, now;
    int k = quick_travel_patch(b, n, &was, &now);
    int words = 0;
    for (size_t i = 0; i + 4 <= n; i += 4) words += memcmp(a + i, b + i, 4) != 0;
    printf("%s: %d values, %d words differ, waits %u -> %u\n", path, k, words, was, now);
    CHECK(k > 0 && words == k, "%s: %d values reported, %d words differ", path, k, words);
    CHECK(now < was && now * 5 >= was, "%s: waits %u -> %u", path, was, now);
    // Damage: the copy ends at the end of its own allocation, so the sanitizer sees any access past it
    unsigned seed = 1, refused = 0, tried = 0;
    for (int r = 0; r < 20000; r++) {
        seed = seed * 1103515245u + 12345u;
        size_t m = r % 4 ? n : (seed >> 8) % n;
        uint8_t *c = malloc(m ? m : 1);
        memcpy(c, a, m);
        for (int j = 0; j < 1 + r % 3 && m > 8; j++) {
            seed = seed * 1103515245u + 12345u;
            size_t at = 8 + (seed >> 4) % ((r % 2 && m > 0x2000 ? 0x2000 : m) - 8);
            seed = seed * 1103515245u + 12345u;
            c[at] = (uint8_t)(seed >> 16);
        }
        refused += quick_travel_patch(c, m, &was, &now) < 0;
        tried++;
        free(c);
    }
    printf("  %u damaged copies, %u refused\n", tried, refused);
    free(a);
    free(b);
}

int main(int argc, char **argv) {
    unsigned was, now;
    uint8_t junk[0x60] = "BFEVFL";
    CHECK(quick_travel_patch(junk, 4, &was, &now) == -1, "a 4 byte file is not refused");
    CHECK(quick_travel_patch((uint8_t *)memcpy(junk, "SARC", 4), sizeof junk, &was, &now) == -1, "a SARC is not refused");
    for (int i = 1; i < argc; i++) file(argv[i]);
    printf(fails ? "%d failed\n" : "all passed\n", fails);
    return fails != 0;
}
