// Runs runtime/scenery.c on a decoded environment pack (a SARC archive from the player's game, the zstd frame removed,
// under build/) with the settings given, writes the patched pack and prints how many values each table changed.
// Built and run by tests/scenery_check.py; exits 1 when the settings change nothing or bytes outside the changed values
// differ (scenery.c writes floats and bools in place, so the patched pack has the same size and layout).
//
// Usage: scenery_check IN.sarc OUT.sarc setting=percent[,setting=percent...]
//   setting: sky_fog cave_fog indoor_fog bloom day_light night_light cave_light glow cloud_density
//            cloud_opacity cloud_size cloud_speed cloud_high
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
    "cloud_density", "cloud_opacity", "cloud_size", "cloud_speed", "cloud_high", "glow_reach",
};

int main(int argc, char **argv) {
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
        f[s] = (s == SCENERY_INDOOR_FOG || s == SCENERY_CLOUD_HIGH) ? v : v / 100.0f;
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
