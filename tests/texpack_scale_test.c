// Checks runtime/texpack_scale.c (see texpack_scale_test.py). Built-in cases need no game files; with a pack's
// TexToGo folder as the argument it also runs over every .txtg there, checks each copy against its source frame by
// frame and prints what a 1440p copy would hold. Nothing is written.
#include "texpack_scale.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c)                                                                \
    do {                                                                        \
        if (!(c)) {                                                             \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); \
            failures++;                                                         \
        }                                                                       \
    } while (0)

static unsigned rd16(const uint8_t *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static unsigned half(unsigned v, unsigned k) { return v >> k ? v >> k : 1; }

// A made-up .txtg: w x h, layers x mips surfaces; frame k of surface (layer, mip) holds (mip * 16 + layer) bytes of
// value mip * 16 + layer + 1, so a copied frame tells where it came from.
static uint8_t *make(unsigned w, unsigned h, unsigned layers, unsigned mips, size_t *n) {
    size_t count = (size_t)layers * mips, size = 0x50 + count * 12;
    for (unsigned m = 0; m < mips; m++)
        for (unsigned l = 0; l < layers; l++) size += m * 16 + l + 1;
    uint8_t *f = calloc(1, size);
    wr16(f, 0x50);
    wr16(f + 2, 0x11);
    memcpy(f + 4, "6PK0", 4);
    wr16(f + 8, w);
    wr16(f + 10, h);
    wr16(f + 12, layers);
    f[14] = (uint8_t)mips;
    f[15] = 2;
    memset(f + 0x1C, 0xAB, 32);   // stands in for the per-texture hash, which must survive
    uint8_t *e = f + 0x50, *s = f + 0x50 + count * 4, *d = f + 0x50 + count * 12;
    size_t i = 0;
    for (unsigned m = 0; m < mips; m++)
        for (unsigned l = 0; l < layers; l++, i++) {
            unsigned len = m * 16 + l + 1;
            wr32(e + i * 4, l | m << 16 | 1u << 24);
            wr32(s + i * 8, len);
            wr32(s + i * 8 + 4, 6);
            memset(d, (int)len, len);
            d += len;
        }
    *n = size;
    return f;
}

// out is in with its first drop mips gone, nothing else changed.
static void expect_dropped(const uint8_t *in, const uint8_t *out, size_t out_n, unsigned drop) {
    unsigned w = rd16(in + 8), h = rd16(in + 10), layers = rd16(in + 12), mips = in[14];
    CHECK(rd16(out + 8) == half(w, drop) && rd16(out + 10) == half(h, drop));
    CHECK(rd16(out + 12) == layers && out[14] == mips - drop);
    CHECK(!memcmp(out, in, 8) && !memcmp(out + 15, in + 15, 0x50 - 15));
    size_t count = (size_t)layers * (mips - drop), at = 0x50 + count * 12, i = 0;
    for (unsigned m = 0; m < mips - drop; m++)
        for (unsigned l = 0; l < layers; l++, i++) {
            uint32_t e = rd32(out + 0x50 + i * 4);
            unsigned len = (m + drop) * 16 + l + 1;
            CHECK(e == (l | m << 16 | 1u << 24));
            CHECK(rd32(out + 0x50 + count * 4 + i * 8) == len && rd32(out + 0x50 + count * 4 + i * 8 + 4) == 6);
            CHECK(at + len <= out_n && out[at] == (uint8_t)len && out[at + len - 1] == (uint8_t)len);
            at += len;
        }
    CHECK(at == out_n);
}

static void builtin(void) {
    uint8_t *o;
    size_t n, on;
    // 2048 x 1024, 12 mips: one level goes, 1024 x 512 is left
    uint8_t *f = make(2048, 1024, 1, 12, &n);
    CHECK(txtg_scale(f, n, TEXPACK_LIMIT_1440P, &o, &on) == TXTG_SCALED);
    expect_dropped(f, o, on, 1);
    free(o);
    // within the limit: kept as it is
    CHECK(txtg_scale(f, n, 2048, &o, &on) == TXTG_KEEP && !o);
    // 4096 x 4096: two levels
    free(f);
    f = make(4096, 4096, 1, 13, &n);
    CHECK(txtg_scale(f, n, TEXPACK_LIMIT_1440P, &o, &on) == TXTG_SCALED);
    expect_dropped(f, o, on, 2);
    free(o);
    free(f);
    // a tall, thin one (the pack has 179 x 2867): the long side decides
    f = make(179, 2867, 1, 12, &n);
    CHECK(txtg_scale(f, n, TEXPACK_LIMIT_1440P, &o, &on) == TXTG_SCALED);
    expect_dropped(f, o, on, 1);
    free(o);
    free(f);
    // an array texture: every layer of the dropped mips goes
    f = make(2048, 2048, 6, 12, &n);
    CHECK(txtg_scale(f, n, TEXPACK_LIMIT_1440P, &o, &on) == TXTG_SCALED);
    expect_dropped(f, o, on, 1);
    free(o);
    free(f);
    // one mip only: nothing to drop
    f = make(4096, 4096, 1, 1, &n);
    CHECK(txtg_scale(f, n, TEXPACK_LIMIT_1440P, &o, &on) == TXTG_KEEP);
    free(f);
    // 2600 x 672 with 8-pixel-high blocks: the pack's top mip has 84 block rows (8 GOBs), mip 1 has 42 and needs
    // 8 GOBs too. As the copy's top mip those 42 rows get only 4 GOBs, so the layout would change: it is kept.
    f = make(2600, 672, 1, 10, &n);
    CHECK(txtg_scale(f, n, TEXPACK_LIMIT_1440P, &o, &on) == TXTG_UNSAFE && !o);
    free(f);
    // broken files are left alone
    f = make(2048, 2048, 1, 12, &n);
    CHECK(txtg_scale(f, n - 1, TEXPACK_LIMIT_1440P, &o, &on) == TXTG_MALFORMED);
    f[4] = 'X';
    CHECK(txtg_scale(f, n, TEXPACK_LIMIT_1440P, &o, &on) == TXTG_MALFORMED);
    CHECK(txtg_longest_side(f, n) == 0);
    f[4] = '6';
    CHECK(txtg_longest_side(f, n) == 2048);
    CHECK(txtg_longest_side(f, 16) == 2048 && txtg_longest_side(f, 15) == 0);   // texpacks.c reads 16 bytes
    wr32(f + 0x50 + 4, 0);   // second entry claims layer 0 mip 0
    CHECK(txtg_scale(f, n, TEXPACK_LIMIT_1440P, &o, &on) == TXTG_MALFORMED);
    free(f);
}

static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long s = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(s > 0 ? (size_t)s : 1);
    *n = b && s > 0 && fread(b, 1, (size_t)s, f) == (size_t)s ? (size_t)s : 0;
    fclose(f);
    return b;
}

// A real pack: every copy must be its source minus whole mip levels, with the frames that stay unchanged.
static void pack(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) {
        fprintf(stderr, "cannot open %s\n", dir);
        failures++;
        return;
    }
    unsigned long long counts[4] = {0}, in_bytes = 0, out_bytes = 0, scaled_in = 0;
    struct dirent *e;
    char path[4096];
    while ((e = readdir(d))) {
        size_t len = strlen(e->d_name);
        if (len < 5 || strcmp(e->d_name + len - 5, ".txtg")) continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        size_t n;
        uint8_t *f = slurp(path, &n), *o;
        size_t on;
        TxtgScaleResult r = txtg_scale(f, n, TEXPACK_LIMIT_1440P, &o, &on);
        counts[r + 2]++;
        in_bytes += n;
        out_bytes += r == TXTG_SCALED ? on : n;
        if (r == TXTG_SCALED) {
            scaled_in += n;
            unsigned drop = f[14] - o[14], layers = rd16(f + 12);
            size_t count = (size_t)layers * f[14], kept = (size_t)layers * o[14];
            CHECK(rd16(o + 8) <= TEXPACK_LIMIT_1440P && rd16(o + 10) <= TEXPACK_LIMIT_1440P);
            CHECK(rd16(o + 8) == half(rd16(f + 8), drop) && rd16(o + 10) == half(rd16(f + 10), drop));
            CHECK(!memcmp(o + 0x50 + kept * 4, f + 0x50 + count * 4 + (count - kept) * 8, kept * 8));
            CHECK(!memcmp(o + on - (on - 0x50 - kept * 12), f + n - (on - 0x50 - kept * 12), on - 0x50 - kept * 12));
            uint8_t *again;
            size_t again_n;
            CHECK(txtg_scale(o, on, TEXPACK_LIMIT_1440P, &again, &again_n) == TXTG_KEEP);
            free(o);
        }
        if (r == TXTG_UNSAFE || r == TXTG_MALFORMED) printf("kept %s: %s\n", r == TXTG_UNSAFE ? "unsafe" : "malformed", e->d_name);
        free(f);
    }
    closedir(d);
    printf("scaled %llu, kept within limit %llu, kept unsafe %llu, kept malformed %llu\n", counts[3], counts[2],
           counts[1], counts[0]);
    printf("pack %llu MiB -> copy %llu MiB (scaled files %llu MiB -> %llu MiB new)\n", in_bytes >> 20, out_bytes >> 20,
           scaled_in >> 20, (out_bytes - (in_bytes - scaled_in)) >> 20);
}

int main(int argc, char **argv) {
    builtin();
    if (argc > 1) pack(argv[1]);
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    puts("texpack_scale: ok");
    return 0;
}
