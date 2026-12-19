// Runs runtime/scenery.c on a decoded environment pack (a SARC archive from the player's game, the zstd frame removed,
// under build/) with the settings given, writes the patched pack and prints how many values each table changed.
// Built and run by tests/scenery_check.py; exits 1 when the settings change nothing or bytes outside the changed values
// differ (scenery.c writes floats and bools in place, so the patched pack has the same size and layout).
//
// Usage: scenery_check IN.sarc OUT.sarc setting=percent[,setting=percent...]
//   setting: sky_fog cave_fog indoor_fog bloom day_light night_light cave_light glow cloud_density
//            cloud_opacity cloud_size cloud_speed cloud_high glow_reach
//        scenery_check --sky-biomes BOOTUP.sarc SKY.beco GROUND.beco OUT.sarc
//   runs sky biomes on a decoded Bootup pack and the two decoded area maps, writes the rebuilt pack and checks it: the
//   pack keeps every other member byte for byte, and the new Sky.ecocat reads back with the same areas, every string
//   value the same text except the Climate of the changed areas. Prints one line per changed area.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scenery.h"

static uint8_t *read_all(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *p = len > 0 ? malloc((size_t)len) : NULL;
    if (p && fread(p, 1, (size_t)len, f) != (size_t)len) {
        free(p);
        p = NULL;
    }
    fclose(f);
    *n = (size_t)len;
    return p;
}

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static const char *const names[SCENERY_COUNT] = {
    "sky_fog", "cave_fog", "indoor_fog", "bloom", "day_light", "night_light", "cave_light", "glow",
    "cloud_density", "cloud_opacity", "cloud_size", "cloud_speed", "cloud_high", "glow_reach", "sky_biomes",
};

// ---- --sky-biomes

typedef struct { const uint8_t *at; size_t n; } Span;

// Member `name` of SARC p[0..n), or {NULL, 0}.
static Span member(const uint8_t *p, size_t n, const char *name) {
    uint32_t data = rd32(p + 0x0c);
    size_t sfat = rd16(p + 4);
    uint16_t count = rd16(p + sfat + 6);
    size_t entries = sfat + 0x0c, names_at = entries + (size_t)count * 16 + 8;
    for (uint16_t i = 0; i < count; i++) {
        const uint8_t *e = p + entries + (size_t)i * 16;
        uint32_t attr = rd32(e + 4), beg = rd32(e + 8), end = rd32(e + 12);
        if ((attr & 0x01000000) && !strcmp((const char *)p + names_at + (attr & 0xffff) * 4, name) && data + end <= n)
            return (Span){p + data + beg, end - beg};
    }
    return (Span){NULL, 0};
}

static const char *str_at(const uint8_t *p, uint32_t table, uint32_t i) {
    return (const char *)p + table + rd32(p + table + 4 + i * 4);
}

// Every string value of the containers under off in a and b (same layout), compared by text; the number that differ,
// -1 when the layouts differ. Climate values that differ are printed.
static int compare(const uint8_t *a, const uint8_t *b, uint32_t off, int *area) {
    uint32_t sa = rd32(a + 8), sb = rd32(b + 8);
    size_t count = (size_t)(a[off + 1] | a[off + 2] << 8 | a[off + 3] << 16);
    int diff = 0;
    if (a[off] != b[off]) return -1;
    for (size_t i = 0; i < count; i++) {
        uint8_t t;
        uint32_t va, vb;
        const char *key = NULL;
        if (a[off] == 0xc0) {
            size_t vals = off + 4 + ((count + 3) & ~(size_t)3);
            t = a[off + 4 + i], va = rd32(a + vals + i * 4), vb = rd32(b + vals + i * 4);
        } else {
            const uint8_t *e = a + off + 4 + i * 8;
            t = e[3], va = rd32(e + 4), vb = rd32(b + off + 4 + i * 8 + 4);
            key = str_at(a, rd32(a + 4), (uint32_t)(e[0] | e[1] << 8 | e[2] << 16));
            if (key && !strcmp(key, "AreaNumber")) *area = (int)va;
        }
        if (t == 0xa0) {
            const char *x = str_at(a, sa, va), *y = str_at(b, sb, vb);
            if (strcmp(x, y)) {
                if (!key || strcmp(key, "Climate")) return -1;
                printf("area %d: %s -> %s\n", *area, x, y);
                diff++;
            }
        } else if (t == 0xc0 || t == 0xc1) {
            if (va != vb) return -1;
            int d = compare(a, b, va, area);
            if (d < 0) return -1;
            diff += d;
        } else if (va != vb) return -1;
    }
    return diff;
}

static int sky_biomes(char **argv) {
    size_t pn, sn, gn;
    uint8_t *pack = read_all(argv[2], &pn), *sky_map = read_all(argv[3], &sn), *ground_map = read_all(argv[4], &gn);
    if (!pack || !sky_map || !ground_map || memcmp(pack, "SARC", 4)) return 2;
    Span sky = member(pack, pn, "Ecosystem/Sky.ecocat.byml"), ground = member(pack, pn, "Ecosystem/Ground.ecocat.byml");
    if (!sky.at || !ground.at) {
        fprintf(stderr, "no Ecosystem/Sky.ecocat.byml or Ground.ecocat.byml in %s\n", argv[2]);
        return 2;
    }
    size_t on = 0, newn = 0;
    int changed = 0;
    uint8_t *eco = scenery_sky_biomes(sky.at, sky.n, ground.at, ground.n, sky_map, sn, ground_map, gn, &on, &changed);
    if (!eco) {
        printf("sky biomes changed nothing\n");
        return 1;
    }
    uint8_t *out = scenery_sarc_replace(pack, pn, "Ecosystem/Sky.ecocat.byml", eco, on, &newn);
    if (!out) return 1;
    Span back = member(out, newn, "Ecosystem/Sky.ecocat.byml");
    int area = -1, diff = compare(sky.at, back.at, rd32(sky.at + 12), &area);
    // The rest of the pack: the bytes before the appended member are the old pack's except the header's size and the
    // member's entry (8 bytes).
    size_t other = 0;
    for (size_t i = 0; i < pn; i++) other += pack[i] != out[i];
    printf("total: %d sky areas changed, %d climates differ, Sky.ecocat %zu -> %zu bytes, pack %zu -> %zu, %zu other "
           "bytes differ\n", changed, diff, sky.n, on, pn, newn, other);
    FILE *o = fopen(argv[5], "wb");
    if (!o || fwrite(out, 1, newn, o) != newn) return 2;
    fclose(o);
    return back.n == on && !memcmp(back.at, eco, on) && diff == changed && changed > 0 && other <= 12 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc >= 6 && !strcmp(argv[1], "--sky-biomes")) return sky_biomes(argv);
    if (argc < 4) return 2;
    float f[SCENERY_COUNT];
    scenery_factors_default(f);
    char *spec = strdup(argv[3]);
    for (char *tok = strtok(spec, ","); tok; tok = strtok(NULL, ",")) {
        char *eq = strchr(tok, '=');
        if (!eq) return 2;
        *eq = 0;
        int s = -1;
        for (int i = 0; i < SCENERY_COUNT; i++)
            if (!strcmp(names[i], tok)) s = i;
        if (s < 0) {
            fprintf(stderr, "unknown setting %s\n", tok);
            return 2;
        }
        float v = scenery_clamp(s, (float)atof(eq + 1));
        f[s] = scenery_is_switch(s) ? v : v / 100.0f;
    }
    size_t n;
    uint8_t *p = read_all(argv[1], &n);
    if (!p || n < 0x20 || memcmp(p, "SARC", 4)) {
        fprintf(stderr, "%s: not a decoded SARC archive\n", argv[1]);
        return 2;
    }
    uint8_t *orig = malloc(n);
    memcpy(orig, p, n);
    // SARC: header 0x14, SFAT (count at +6, entries of 16 bytes at +0xc), SFNT names, then the data at header +0x0c.
    uint32_t data = rd32(p + 0x0c);
    size_t sfat = rd16(p + 4);
    uint16_t count = rd16(p + sfat + 6);
    size_t entries = sfat + 0x0c, sfnt = entries + (size_t)count * 16, names_at = sfnt + 8;
    int total = 0, shared = 0, tables = 0;
    for (uint16_t i = 0; i < count; i++) {
        const uint8_t *e = p + entries + (size_t)i * 16;
        uint32_t attr = rd32(e + 4), beg = rd32(e + 8), end = rd32(e + 12);
        if (!(attr & 0x01000000)) continue;
        const char *name = (const char *)p + names_at + (attr & 0xffff) * 4;
        char path[512];
        snprintf(path, sizeof path, "/%s", name);
        int c = scenery_patch_byml(p + data + beg, end - beg, path, f, &shared);
        if (c > 0) {
            printf("%s: %d\n", name, c);
            total += c;
            tables++;
        }
    }
    // Every changed byte lies in a 4-byte value: at most 4 per changed value.
    size_t diff = 0;
    for (size_t i = 0; i < n; i++) diff += p[i] != orig[i];
    printf("total: %d values in %d tables, %zu bytes differ, %d shared values left\n", total, tables, diff, shared);
    FILE *o = fopen(argv[2], "wb");
    if (!o || fwrite(p, 1, n, o) != n) return 2;
    fclose(o);
    return total > 0 && diff <= (size_t)total * 4 ? 0 : 1;
}
