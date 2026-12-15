// Scenery: fog, bloom, light and cloud settings (TOTK_SCENERY_*, read at start) that scale the numbers in the game's
// environment tables, the way palette mods do, but computed from the files the player has. Each setting is a percent;
// 100 leaves the game's own value. romfs.c serves a copy of four packs with the values changed (scenery_*_build):
//   Pack/EnvPalette.pack.zs           WorldMgr/ResEnvPalette: the open-world palettes, one per weather and time of day
//                                     (Prequel_MainField_Bluesky_3_Noon, ..._7_Night): distance fog, bloom, sun light
//   Pack/CavePalette.pack.zs          WorldMgr/CavePalette: one per cave region: fog, light colour, bloom
//   Pack/Bootup.Nin_NX_NVN.pack.zs    WorldMgr/PrequelCwCloud, PrequelPrCloud, PrequelSkyPalette (the cloud layers),
//                                     ResClimate_StaticPalette (the fog seen from the sky islands), PrequelIndoorPalette
//                                     (indoor fog and bloom)
//   Pack/Actor/Player.pack.zs         PointLight/LightObjectParam: the lights Link's own gear gives off
// A mod's or the merged mods' copy of a pack is the base when one is served (romfs.c read_served), so a palette mod
// keeps its look and the settings apply on top.
//
// Every member of a pack is a BYML v7 table. A float or bool in a table lives in the table's own entry, so the new
// value takes the old one's four bytes and nothing moves: no node is added, a key a palette leaves to its $parent
// stays inherited (the parent palette, in the same pack, is changed instead). BYML may share one container between
// two keys of a file when their contents are equal; a container reached through keys that the rules treat
// differently is left alone (logged), so one setting never changes another's value.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scenery.h"

#ifndef SCENERY_NO_RUNTIME
#include <zstd.h>

#include "cfg.h"
#include "host.h"
#include "restbl.h"
#endif

// ---- the settings

static const char *const setting_names[SCENERY_COUNT] = {
    [SCENERY_FOG] = "TOTK_SCENERY_FOG",
    [SCENERY_SKY_FOG] = "TOTK_SCENERY_SKY_FOG",
    [SCENERY_CAVE_FOG] = "TOTK_SCENERY_CAVE_FOG",
    [SCENERY_INDOOR_FOG] = "TOTK_SCENERY_INDOOR_FOG",
    [SCENERY_BLOOM] = "TOTK_SCENERY_BLOOM",
    [SCENERY_DAY_LIGHT] = "TOTK_SCENERY_DAY_LIGHT",
    [SCENERY_NIGHT_LIGHT] = "TOTK_SCENERY_NIGHT_LIGHT",
    [SCENERY_CAVE_LIGHT] = "TOTK_SCENERY_CAVE_LIGHT",
    [SCENERY_GLOW] = "TOTK_SCENERY_GLOW",
    [SCENERY_CLOUD_DENSITY] = "TOTK_SCENERY_CLOUD_DENSITY",
    [SCENERY_CLOUD_OPACITY] = "TOTK_SCENERY_CLOUD_OPACITY",
    [SCENERY_CLOUD_SIZE] = "TOTK_SCENERY_CLOUD_SIZE",
    [SCENERY_CLOUD_SPEED] = "TOTK_SCENERY_CLOUD_SPEED",
    [SCENERY_CLOUD_HIGH] = "TOTK_SCENERY_CLOUD_HIGH",
};

const char *scenery_setting_name(int s) { return s >= 0 && s < SCENERY_COUNT ? setting_names[s] : NULL; }

// Each percent's range; the menu and cfg.c use the same bounds. INDOOR_FOG and CLOUD_HIGH are switches (0 or 1).
static const float lo[SCENERY_COUNT] = {
    [SCENERY_FOG] = 25, [SCENERY_SKY_FOG] = 25, [SCENERY_CAVE_FOG] = 0, [SCENERY_INDOOR_FOG] = 0,
    [SCENERY_BLOOM] = 0, [SCENERY_DAY_LIGHT] = 50, [SCENERY_NIGHT_LIGHT] = 10, [SCENERY_CAVE_LIGHT] = 10,
    [SCENERY_GLOW] = 25, [SCENERY_CLOUD_DENSITY] = 25, [SCENERY_CLOUD_OPACITY] = 0, [SCENERY_CLOUD_SIZE] = 25,
    [SCENERY_CLOUD_SPEED] = 0, [SCENERY_CLOUD_HIGH] = 0,
};
static const float hi[SCENERY_COUNT] = {
    [SCENERY_FOG] = 400, [SCENERY_SKY_FOG] = 400, [SCENERY_CAVE_FOG] = 300, [SCENERY_INDOOR_FOG] = 1,
    [SCENERY_BLOOM] = 300, [SCENERY_DAY_LIGHT] = 200, [SCENERY_NIGHT_LIGHT] = 200, [SCENERY_CAVE_LIGHT] = 200,
    [SCENERY_GLOW] = 300, [SCENERY_CLOUD_DENSITY] = 400, [SCENERY_CLOUD_OPACITY] = 350, [SCENERY_CLOUD_SIZE] = 400,
    [SCENERY_CLOUD_SPEED] = 400, [SCENERY_CLOUD_HIGH] = 1,
};

float scenery_clamp(int s, float v) {
    if (v != v) return s == SCENERY_INDOOR_FOG ? 1.0f : s == SCENERY_CLOUD_HIGH ? 0.0f : 100.0f;
    return v < lo[s] ? lo[s] : v > hi[s] ? hi[s] : v;
}

// The factors that change nothing: 1 for each percent, the indoor fog on and the clouds at the game's height.
void scenery_factors_default(float f[SCENERY_COUNT]) {
    for (int i = 0; i < SCENERY_COUNT; i++) f[i] = 1.0f;
    f[SCENERY_CLOUD_HIGH] = 0.0f;
}

// ---- BYML v7

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static size_t rd24(const uint8_t *p) { return (size_t)p[0] | (size_t)p[1] << 8 | (size_t)p[2] << 16; }

enum { T_STR = 0xa0, T_ARRAY = 0xc0, T_DICT = 0xc1, T_KEYS = 0xc2, T_BOOL = 0xd0, T_FLOAT = 0xd2 };

typedef struct {
    uint8_t *p;
    size_t n;
    uint32_t keys;   // the key table's offset
} Byml;

static const char *key_at(const Byml *b, size_t index) {
    uint32_t t = b->keys;
    if (t < 16 || t > b->n - 4 || b->p[t] != T_KEYS) return NULL;
    size_t count = rd24(b->p + t + 1);
    if (index >= count || count > (b->n - t - 4) / 4) return NULL;
    uint32_t off = rd32(b->p + t + 4 + index * 4);
    if (off < 4 + count * 4 || off >= b->n - t) return NULL;
    const char *s = (const char *)b->p + t + off;
    return memchr(s, 0, b->n - t - off) ? s : NULL;
}

static int container_ok(const Byml *b, uint32_t off) {
    return off >= 16 && off <= b->n - 4 && !(off & 3) && (b->p[off] == T_ARRAY || b->p[off] == T_DICT);
}

// ---- rules

enum { OP_MUL, OP_DIV, OP_ZERO_IF_OFF, OP_FALSE_IF_CHANGED };

// One change: in members whose path contains `member` (and, when `when` is set, whose palette name passes it), a float
// under `key` (or, with `channel`, the channel R, G, B or A, or "RGB" for the three colours, of the colour dict under
// `key`) is multiplied by (or divided by) the setting's factor raised to `power`, then clamped to [min, max].
typedef struct {
    int setting;
    const char *member;
    int (*when)(const char *member);
    const char *key, *channel;
    int op;
    float power, min, max;
} Rule;

#define NOLIM -1e30f, 1e30f

// The palette's time of day, from the name the game gives the open-world palettes (Prequel_MainField_Bluesky_7_Night,
// ZonaiSky_Bluesky_3_Noon, MainField_SandStormSmall_Night, KorokForest_Hole_Noon). A name without a time (a cutscene's
// or a dungeon's own palette) is neither: the light settings leave it as the game made it.
static int is_night(const char *m) { return strstr(m, "_Night") != NULL; }
static int is_day(const char *m) {
    static const char *const t[] = {"_Sunrise", "_Morning", "_Noon", "_Evening", "_Sunset"};
    for (size_t i = 0; i < sizeof t / sizeof *t; i++)
        if (strstr(m, t[i])) return 1;
    return 0;
}

#define ENV "/ResEnvPalette/"
#define CAVE "/CavePalette/"
#define CW "/PrequelCwCloud/"
#define PR "/PrequelPrCloud/"
#define SKY "/PrequelSkyPalette/"
#define INDOOR "/PrequelIndoorPalette/"
#define STATIC "/ResClimate_StaticPalette/"
#define LIGHT "/LightObjectParam/"

static const Rule rules[] = {
    // Distance fog in the open world: more fog brings its start and end closer and thickens the height fog and the
    // volume mask (the haze in the air). FogEnd is kept at least 10 m past FogStart after the change (scenery_patch).
    {SCENERY_FOG, ENV, NULL, "FogStart", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_FOG, ENV, NULL, "FogEnd", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_FOG, ENV, NULL, "YFogColor", "A", OP_MUL, 1, 0, 1},
    {SCENERY_FOG, ENV, NULL, "VolumeMaskIntensity", NULL, OP_MUL, 1, 0, 8},
    // Fog seen from the sky islands: the scattering fog's density and how far it reaches.
    {SCENERY_SKY_FOG, STATIC, NULL, "ScatterFog_Density", NULL, OP_MUL, 1, 0, 8},
    {SCENERY_SKY_FOG, STATIC, NULL, "ScatterFog_Far", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_SKY_FOG, STATIC, NULL, "YFog_End", NULL, OP_DIV, 1, NOLIM},
    // Cave fog: the fog colour's opacity and the volume fog.
    {SCENERY_CAVE_FOG, CAVE, NULL, "FogColor", "A", OP_MUL, 1, 0, 1},
    {SCENERY_CAVE_FOG, CAVE, NULL, "VolumeFogColor", "A", OP_MUL, 1, 0, 1},
    {SCENERY_CAVE_FOG, CAVE, NULL, "CalcVolumeMaskIntencity", NULL, OP_MUL, 1, 0, 8},
    // Indoor fog off: the indoor palettes' volume mask goes to 0.
    {SCENERY_INDOOR_FOG, INDOOR, NULL, "CalcVolumeMaskIntencity", NULL, OP_ZERO_IF_OFF, 1, NOLIM},
    // Bloom: its strength in every palette that has one (the game spells it two ways). 0 turns it off.
    {SCENERY_BLOOM, ENV, NULL, "BloomIntensity", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_BLOOM, CAVE, NULL, "BloomIntencity", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_BLOOM, INDOOR, NULL, "BloomIntencity", NULL, OP_MUL, 1, 0, 16},
    // Day light: the sun's and the sky's light in the day palettes.
    {SCENERY_DAY_LIGHT, ENV, is_day, "BgDifIntensity", NULL, OP_MUL, 1, 0, 64},
    {SCENERY_DAY_LIGHT, ENV, is_day, "AmbientScale", NULL, OP_MUL, 1, 0, 64},
    {SCENERY_DAY_LIGHT, ENV, is_day, "SkySunColorIntensity", NULL, OP_MUL, 1, 0, 256},
    // Night light: the moon's and the sky's light at night. Darker nights also darken the fog, which otherwise glows
    // grey against a black landscape.
    {SCENERY_NIGHT_LIGHT, ENV, is_night, "BgDifIntensity", NULL, OP_MUL, 1, 0, 64},
    {SCENERY_NIGHT_LIGHT, ENV, is_night, "AmbientScale", NULL, OP_MUL, 1, 0, 64},
    {SCENERY_NIGHT_LIGHT, ENV, is_night, "SkySunColorIntensity", NULL, OP_MUL, 1, 0, 256},
    {SCENERY_NIGHT_LIGHT, ENV, is_night, "FogColor", "RGB", OP_MUL, 1, 0, 64},
    {SCENERY_NIGHT_LIGHT, ENV, is_night, "YFogColor", "RGB", OP_MUL, 1, 0, 64},
    // Cave light: the cave's light colour; the fog darkens with it.
    {SCENERY_CAVE_LIGHT, CAVE, NULL, "FeatureColor", "RGB", OP_MUL, 1, 0, 64},
    {SCENERY_CAVE_LIGHT, CAVE, NULL, "FogColor", "RGB", OP_MUL, 1, 0, 64},
    // Glow: the lights Link's gear gives off (the Radiant set's glow).
    {SCENERY_GLOW, LIGHT, NULL, "LightIntensity", NULL, OP_MUL, 1, 0, 1000},
    // Clouds. Density and opacity scale the cloud layer's own numbers and their random ranges. The game draws a
    // cloud texture repeated BaseTexScale times, so bigger clouds divide it.
    {SCENERY_CLOUD_DENSITY, CW, NULL, "Density", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_DENSITY, CW, NULL, "DensityMin", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_DENSITY, CW, NULL, "DensityMax", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_DENSITY, SKY, NULL, "SkyDensity", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_OPACITY, CW, NULL, "AlphaMul", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_OPACITY, CW, NULL, "AlphaMulMin", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_OPACITY, CW, NULL, "AlphaMulMax", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_OPACITY, CW, NULL, "AlphaMul_IsUseBase", NULL, OP_FALSE_IF_CHANGED, 1, NOLIM},
    {SCENERY_CLOUD_OPACITY, SKY, NULL, "SkyAlphaMul", NULL, OP_MUL, 1, 0, 16},
    {SCENERY_CLOUD_SIZE, CW, NULL, "BaseTexScale", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, CW, NULL, "BaseTexScaleMin", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, CW, NULL, "BaseTexScaleMax", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, PR, NULL, "BaseTexScale", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, PR, NULL, "BaseTexScaleMin", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, PR, NULL, "BaseTexScaleMax", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SIZE, SKY, NULL, "SkyBaseTexScale", NULL, OP_DIV, 1, NOLIM},
    {SCENERY_CLOUD_SPEED, PR, NULL, "ScrollSpd", NULL, OP_MUL, 1, NOLIM},
    {SCENERY_CLOUD_SPEED, PR, NULL, "WindVecAdd", NULL, OP_MUL, 1, NOLIM},
};

// The factor a rule applies; 1 when the setting leaves the value alone.
static float rule_factor(const Rule *r, const float f[SCENERY_COUNT]) {
    float k = f[r->setting];
    return r->power == 1 ? k : powf(k, r->power);
}

static int rule_active(const Rule *r, const float f[SCENERY_COUNT]) {
    switch (r->op) {
    case OP_ZERO_IF_OFF: return f[r->setting] == 0;
    case OP_FALSE_IF_CHANGED: return f[r->setting] != 1;
    case OP_DIV: return f[r->setting] != 1 && f[r->setting] > 0;
    default: return f[r->setting] != 1;
    }
}

// The cloud line: the cloud layers' height is raised so the clouds pass between the sky islands. SkyHeight in the
// cloud layers (8000 in 1.2.1, a height above the surface level the game draws the layer at) becomes HIGH_CLOUDS.
#define HIGH_CLOUDS_K 7.0f

static int channel_hit(const char *want, const char *ch) {
    if (!want) return 0;
    if (!strcmp(want, "RGB")) return !strcmp(ch, "R") || !strcmp(ch, "G") || !strcmp(ch, "B");
    return !strcmp(want, ch);
}

typedef struct {
    Byml b;
    const char *member;
    const float *f;
    int changed, shared;
    // Containers already visited, with the key that led to each: a container reached again through another key is a
    // shared one (see the top of the file).
    uint32_t seen[512];
    const char *seen_key[512];
    int nseen;
} Walk;

// 1 when the container at off was not visited before; a shared container met under another key sets w->shared.
static int first_visit(Walk *w, uint32_t off, const char *key) {
    for (int i = 0; i < w->nseen; i++)
        if (w->seen[i] == off) {
            if ((w->seen_key[i] == NULL) != (key == NULL) || (key && strcmp(w->seen_key[i], key))) w->shared++;
            return 0;
        }
    if (w->nseen < (int)(sizeof w->seen / sizeof *w->seen)) {
        w->seen[w->nseen] = off;
        w->seen_key[w->nseen++] = key;
    }
    return 1;
}

static void apply_float(Walk *w, uint8_t *slot, const char *key, const char *parent) {
    float v;
    memcpy(&v, slot, 4);
    float was = v;
    for (size_t i = 0; i < sizeof rules / sizeof *rules; i++) {
        const Rule *r = &rules[i];
        if (r->op == OP_FALSE_IF_CHANGED || !rule_active(r, w->f) || !strstr(w->member, r->member)) continue;
        if (r->when && !r->when(w->member)) continue;
        int hit = r->channel ? parent && !strcmp(r->key, parent) && channel_hit(r->channel, key)
                             : !parent && !strcmp(r->key, key);
        if (!hit) continue;
        float k = rule_factor(r, w->f);
        if (r->op == OP_ZERO_IF_OFF) v = 0;
        else if (r->op == OP_DIV) v /= k;
        else v *= k;
        if (v < r->min) v = r->min;
        if (v > r->max) v = r->max;
    }
    // Raised clouds: the cloud layers' heights, top-level keys of the cloud tables.
    if (w->f[SCENERY_CLOUD_HIGH] != 0 && !parent && (strstr(w->member, CW) || strstr(w->member, SKY)) &&
        (!strcmp(key, "SkyHeight") || !strcmp(key, "SkyHeightMin") || !strcmp(key, "SkyHeightMax")))
        v *= HIGH_CLOUDS_K;
    if (v != was) {
        memcpy(slot, &v, 4);
        w->changed++;
    }
}

static void apply_bool(Walk *w, uint8_t *slot, const char *key, const char *parent) {
    if (parent) return;
    for (size_t i = 0; i < sizeof rules / sizeof *rules; i++) {
        const Rule *r = &rules[i];
        if (r->op != OP_FALSE_IF_CHANGED || !rule_active(r, w->f) || strcmp(r->key, key) ||
            !strstr(w->member, r->member))
            continue;
        uint32_t v = rd32(slot);
        if (v) {
            v = 0;
            memcpy(slot, &v, 4);
            w->changed++;
        }
    }
}

// The dict at off; parent is the key it sits under in its own parent dict (NULL at the top), so a colour dict's R,
// G, B and A know which colour they are. Only the top level and colour dicts one level down are changed; deeper
// tables (a climate's lists, an array of cloud patterns) are walked for nothing else.
static void walk_dict(Walk *w, uint32_t off, const char *parent, int depth) {
    Byml *b = &w->b;
    size_t count = rd24(b->p + off + 1), at = off + 4;
    if (count > (b->n - at) / 8 || depth > 3) return;
    for (size_t i = 0; i < count; i++) {
        uint8_t *e = b->p + at + i * 8;
        const char *key = key_at(b, rd24(e));
        if (!key) return;
        uint8_t type = e[3];
        if (type == T_FLOAT) apply_float(w, e + 4, key, parent);
        else if (type == T_BOOL) apply_bool(w, e + 4, key, parent);
        else if (type == T_DICT && depth == 0) {
            uint32_t child = rd32(e + 4);
            if (container_ok(b, child) && b->p[child] == T_DICT && first_visit(w, child, key))
                walk_dict(w, child, key, depth + 1);
        }
    }
}

// One BYML member: the settings applied in place. The number of values changed; -1 when it is not a BYML v7 table
// with a dict at the root (left as it is).
int scenery_patch_byml(uint8_t *p, size_t n, const char *member, const float f[SCENERY_COUNT], int *shared) {
    if (n < 16 || memcmp(p, "YB", 2) || (p[2] | p[3] << 8) < 2 || (p[2] | p[3] << 8) > 7) return -1;
    Walk *w = calloc(1, sizeof *w);
    if (!w) return -1;
    w->b = (Byml){p, n, rd32(p + 4)};
    w->member = member;
    w->f = f;
    uint32_t root = rd32(p + 12);
    int r = -1;
    if (container_ok(&w->b, root) && p[root] == T_DICT) {
        walk_dict(w, root, NULL, 0);
        // FogEnd after FogStart: the fog setting divides both, and a negative FogStart (some palettes start the fog
        // behind the camera) moves the other way. Keep at least 10 m between them.
        if (f[SCENERY_FOG] != 1 && strstr(member, ENV)) {
            size_t count = rd24(p + root + 1), at = root + 4;
            uint8_t *start = NULL, *end = NULL;
            for (size_t i = 0; i < count && count <= (n - at) / 8; i++) {
                uint8_t *e = p + at + i * 8;
                const char *key = key_at(&w->b, rd24(e));
                if (key && e[3] == T_FLOAT && !strcmp(key, "FogStart")) start = e + 4;
                if (key && e[3] == T_FLOAT && !strcmp(key, "FogEnd")) end = e + 4;
            }
            if (start && end) {
                float s, en;
                memcpy(&s, start, 4);
                memcpy(&en, end, 4);
                if (en < s + 10) {
                    en = s + 10;
                    memcpy(end, &en, 4);
                }
            }
        }
        r = w->changed;
        if (shared) *shared += w->shared;
    }
    free(w);
    return r;
}

#ifndef SCENERY_NO_RUNTIME
// ---- the packs

float scenery_factor(int s) {
    const char *v = cfg_value(setting_names[s]);
    float pct = v && *v ? (float)atof(v) : (s == SCENERY_INDOOR_FOG ? 1.0f : s == SCENERY_CLOUD_HIGH ? 0.0f : 100.0f);
    pct = scenery_clamp(s, pct);
    if (s == SCENERY_INDOOR_FOG || s == SCENERY_CLOUD_HIGH) return pct;
    return pct / 100.0f;
}

static void factors(float f[SCENERY_COUNT]) {
    for (int i = 0; i < SCENERY_COUNT; i++) f[i] = scenery_factor(i);
}

// The settings that touch members of a pack whose paths contain any of `dirs`.
static int pack_active(const float f[SCENERY_COUNT], const char *const *dirs, size_t ndirs) {
    for (size_t i = 0; i < sizeof rules / sizeof *rules; i++)
        for (size_t d = 0; d < ndirs; d++)
            if (!strcmp(rules[i].member, dirs[d]) && rule_active(&rules[i], f)) return 1;
    if (f[SCENERY_CLOUD_HIGH] != 0)
        for (size_t d = 0; d < ndirs; d++)
            if (!strcmp(dirs[d], CW) || !strcmp(dirs[d], SKY)) return 1;
    return 0;
}

typedef struct {
    const float *f;
    const char *const *dirs;
    size_t ndirs;
    int members, changed, shared, odd;
} PackCtx;

static void member_patch(const char *name, const uint8_t *data, size_t size, void *ctx) {
    PackCtx *c = ctx;
    char path[512];
    snprintf(path, sizeof path, "/%s", name);   // rules match "/Dir/" anywhere in the path
    int ours = 0;
    for (size_t d = 0; d < c->ndirs && !ours; d++) ours = strstr(path, c->dirs[d]) != NULL;
    if (!ours) return;
    int n = scenery_patch_byml((uint8_t *)data, size, path, c->f, &c->shared);   // the caller's own buffer
    if (n < 0) c->odd++;
    else {
        c->members++;
        c->changed += n;
    }
}

static int pack_patch(uint8_t *raw, size_t size, void *ctx) {
    PackCtx *c = ctx;
    if (!restbl_sarc_each(raw, size, member_patch, c)) {
        rt_log("scenery: the pack is not a SARC archive; the game keeps its own");
        return 0;
    }
    rt_log("scenery: %d values changed in %d tables%s", c->changed, c->members, c->odd ? " (some not BYML v7, left)" : "");
    if (c->shared) rt_log("scenery: %d shared values left as they were (one table uses them under two names)", c->shared);
    return c->changed > 0;
}

// The dictionaries of Pack/ZsDic.pack.zs. The game's packs name theirs by ID (most use pack.zsdic, Bootup another
// one); a mod may compress its copy without a dictionary, or with one but without writing the ID in the frame.
typedef struct {
    const uint8_t *at[8];
    size_t n[8];
    int count;
} Dicts;

static void dict_add(const char *name, const uint8_t *data, size_t size, void *ctx) {
    Dicts *d = ctx;
    if (strstr(name, ".zsdic") && d->count < 8) {
        d->at[d->count] = data;
        d->n[d->count++] = size;
    }
}

// Unpacks a pack, patches it and packs it again the way it came: with the same dictionary, or none.
#define MAX_RAW (64u << 20)
static int repack(const char *what, const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out,
                  size_t *out_n, PackCtx *ctx) {
    int ok = 0, used = -1;   // the dictionary the frame decompressed with; -1 none
    uint8_t *dics = NULL, *raw = NULL;
    void *z = NULL;
    Dicts d = {0};
    unsigned long long dn = ZSTD_getFrameContentSize(zsdic, zsdic_n), rn = ZSTD_getFrameContentSize(in, n);
    if (dn == ZSTD_CONTENTSIZE_UNKNOWN || dn == ZSTD_CONTENTSIZE_ERROR || dn > MAX_RAW || !(dics = malloc((size_t)dn)) ||
        ZSTD_decompress(dics, (size_t)dn, zsdic, zsdic_n) != dn || !restbl_sarc_each(dics, (size_t)dn, dict_add, &d)) {
        rt_log("scenery: %s: cannot read Pack/ZsDic.pack.zs", what);
        goto done;
    }
    if (rn == ZSTD_CONTENTSIZE_UNKNOWN || rn == ZSTD_CONTENTSIZE_ERROR || rn > MAX_RAW || !(raw = malloc((size_t)rn))) {
        rt_log("scenery: %s: expected a zstd frame with a size", what);
        goto done;
    }
    unsigned id = ZSTD_getDictID_fromFrame(in, n);
    size_t got = 0;
    ZSTD_DCtx *dctx = ZSTD_createDCtx();
    for (int i = -1; dctx && i < d.count; i++) {   // -1: no dictionary
        if (i >= 0 && id && ZSTD_getDictID_fromDict(d.at[i], d.n[i]) != id) continue;
        if (i < 0 && id) continue;
        got = i < 0 ? ZSTD_decompressDCtx(dctx, raw, (size_t)rn, in, n)
                    : ZSTD_decompress_usingDict(dctx, raw, (size_t)rn, in, n, d.at[i], d.n[i]);
        if (!ZSTD_isError(got) && got == rn) {
            used = i;
            break;
        }
    }
    ZSTD_freeDCtx(dctx);
    if (ZSTD_isError(got) || got != rn) {
        rt_log("scenery: %s: cannot unpack it (dictionary %u)", what, id);
        goto done;
    }
    rt_log("scenery: %s", what);
    if (!pack_patch(raw, (size_t)rn, ctx)) goto done;
    size_t cap = ZSTD_compressBound((size_t)rn), zn = 0;
    ZSTD_CCtx *cctx = ZSTD_createCCtx();
    if (cctx && (z = malloc(cap)))
        zn = used < 0 ? ZSTD_compressCCtx(cctx, z, cap, raw, (size_t)rn, 9)
                      : ZSTD_compress_usingDict(cctx, z, cap, raw, (size_t)rn, d.at[used], d.n[used], 9);
    ZSTD_freeCCtx(cctx);
    if (!z || !zn || ZSTD_isError(zn)) goto done;
    *out = z;
    *out_n = zn;
    z = NULL;
    ok = 1;
done:
    free(z);
    free(raw);
    free(dics);
    return ok;
}

static int build(const char *what, const char *const *dirs, size_t ndirs, const void *in, size_t n, const void *zsdic,
                 size_t zsdic_n, void **out, size_t *out_n) {
    float f[SCENERY_COUNT];
    factors(f);
    *out = NULL;
    if (!pack_active(f, dirs, ndirs)) return 0;
    if (!in) return 1;   // romfs.c asks whether the pack is needed before reading it
    PackCtx c = {f, dirs, ndirs, 0, 0, 0, 0};
    return repack(what, in, n, zsdic, zsdic_n, out, out_n, &c);
}

int scenery_env_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    static const char *const dirs[] = {ENV};
    return build("open-world palettes", dirs, 1, in, n, zsdic, zsdic_n, out, out_n);
}

int scenery_cave_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    static const char *const dirs[] = {CAVE};
    return build("cave palettes", dirs, 1, in, n, zsdic, zsdic_n, out, out_n);
}

int scenery_bootup_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    static const char *const dirs[] = {CW, PR, SKY, INDOOR, STATIC};
    return build("clouds, sky fog and indoor palettes", dirs, 5, in, n, zsdic, zsdic_n, out, out_n);
}

int scenery_player_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    static const char *const dirs[] = {LIGHT};
    return build("Link's gear lights", dirs, 1, in, n, zsdic, zsdic_n, out, out_n);
}
#endif
