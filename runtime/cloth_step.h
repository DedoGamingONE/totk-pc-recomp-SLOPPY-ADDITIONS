#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { GARMENT_PANEL = 1, GARMENT_CAPE };

static inline int cloth_panel(const char *s) {
    if (!strncmp(s, "SimulationMesh_", 15)) s += 15;
    // Cloth panels only. The same operator also animates hair, straps, stones and jewelry.
    if (!strcmp(s, "Leg")) return GARMENT_PANEL;
    if (!strcmp(s, "Hat_179_Havok")) return 0;   // belt
    static const char parts[][16] = {
        "Mant", "Cape", "Tunic", "Tunick", "Outer", "Hood", "Muffler", "Skirt",
        "LowerSkirt", "Apron", "Sleeve", "Crotch", "Waist_Cloth", "BackCloth", "ShoulderCloth",
        "Hem", "SleeveCuffs", "Sode", "Dress", "Maedare", "Ribon", "Frill", "Knot", "Arm_Mant",
        "Leg_Mant", "Leg_1071", "Leg_1091", "Collar", "CollarB", "ClothStomach", "Cloth",
        "Aromr_175", "Stall", "Hat", "Liza_055"
    };
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        size_t n = strlen(parts[i]);
        if (!strncmp(s, parts[i], n) && (!s[n] || s[n] == '_')) return i < 2 ? GARMENT_CAPE : GARMENT_PANEL;
    }
    return 0;
}

// The panels the loose cloth setting drives: those above and the ones only ZGW's outfits have. Hair, the body, belts,
// bags and jewelry stay as they are.
static inline int cloth_loose_panel(const char *s) {
    if (cloth_panel(s)) return 1;
    if (!strncmp(s, "SimulationMesh_", 15)) s += 15;
    static const char parts[][14] = {
        "Sleeves", "SleeveL", "SleeveR", "SkirtFront", "SkirtBack", "Scarf", "ScarfA", "ScarfB", "Shawl", "Vest",
        "Jacket", "Ribbon", "RibbonTail", "BraRibbon", "HoodB", "HoodF", "CapeAF", "CapeBF", "Sash", "TopFront",
        "Tassels", "SkirtMerged"
    };
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        size_t n = strlen(parts[i]);
        if (!strncmp(s, parts[i], n) && !strcmp(s + n, "_ZGW")) return 1;
    }
    return 0;
}

// The integrator advances by acceleration * dt^2. The link solver still runs
// once per pass per rendered frame. Never amplify it on slow frames or count
// deliberate slow motion a second time.
static inline float cloth_step_ratio(float ratio, float dt) {
    if (!(dt > 0.f && dt <= .067f && ratio >= .125f && ratio <= 2.01f)) return 0.f;
    return fminf(1.f, fmaxf(ratio, dt * 30.f));
}

// Loose cloth (TOTK_CLOTH_LOOSE, 0 to 100 %; `loose` is that as 0 to 1): what the setting does to a cloth panel's links.
// Types: 1 standard link, 3 bend link, 4 bend stiffness; 13, 14 and 16 are the packed ones. What resists a fold gives a
// lot, the threads along and across half. The stretch links (2) keep the panel's length and stay as they are.
static inline float cloth_loose_link(unsigned type, float loose) {
    if (type == 3 || type == 4 || type == 14 || type == 16) return 1.f - .9f * loose;
    if (type == 1 || type == 13) return 1.f - .5f * loose;
    return 1.f;
}

// Loose cloth answers small movements: when the points it hangs from change speed, the cloth gets a part of that change
// once more, against the movement. A free point follows the pins near it, so a turning shoulder swings its own side.
// The push levels off, which leaves a jump or a dash close to what it was.
#define CLOTH_KICK 3.f         // at 100 %: the part of the change of speed given once more
#define CLOTH_KICK_LIMIT 3.f   // m/s, the most one step can add
enum { CLOTH_KICK_PINS = 256 };
typedef struct { unsigned pins; int moving; float at[CLOTH_KICK_PINS][3], speed[CLOTH_KICK_PINS][3]; } ClothKick;

// now, prev: the particles' places at the end of the last two steps, the pins' already at this step's.
// dt: the step, sub: the part of it between now and prev.
static inline void cloth_kick(ClothKick *k, const float (*now)[4], float (*prev)[4], unsigned n, const uint16_t *pin,
                              unsigned pins, float dt, float sub, float loose) {
    if (!pins || pins > CLOTH_KICK_PINS || pins >= n || !(dt > 0.f)) { k->pins = 0; return; }
    for (unsigned i = 0; i < pins; i++) if (pin[i] >= n) { k->pins = 0; return; }
    int known = k->pins == pins, moving = known && k->moving;
    float change[CLOTH_KICK_PINS][3];
    for (unsigned i = 0; i < pins; i++) {
        float v2 = 0.f;
        for (int a = 0; a < 3; a++) {
            float p = now[pin[i]][a], v = known ? (p - k->at[i][a]) / dt : 0.f;
            change[i][a] = v - k->speed[i][a];
            k->at[i][a] = p;
            k->speed[i][a] = v;
            v2 += v*v;
        }
        if (!(v2 < 60.f*60.f)) known = moving = 0;   // a teleport, or not a number
    }
    k->pins = pins;
    k->moving = known;
    if (!moving) return;
    float gain = CLOTH_KICK * loose;
    for (unsigned i = 0; i < n; i++) {
        int pinned = 0;
        for (unsigned j = 0; j < pins && !pinned; j++) pinned = pin[j] == i;
        if (pinned) continue;
        float sum[3] = {0}, weight = 0.f;
        for (unsigned j = 0; j < pins; j++) {
            float d2 = 1.e-4f;
            for (int a = 0; a < 3; a++) { float d = now[i][a] - now[pin[j]][a]; d2 += d*d; }
            float w = 1.f / d2;
            weight += w;
            for (int a = 0; a < 3; a++) sum[a] += w * change[j][a];
        }
        float size = 0.f;
        for (int a = 0; a < 3; a++) { sum[a] *= gain / weight; size += sum[a]*sum[a]; }
        float scale = sub / (1.f + sqrtf(size) / CLOTH_KICK_LIMIT);
        for (int a = 0; a < 3; a++) prev[i][a] += sum[a] * scale;
    }
}

static inline int cloth_step_link(unsigned type) {
    // StandardLink, BendLink, BendStiffness and their packed (Mx) variants.
    return type == 1 || type == 3 || type == 4 || type == 13 || type == 14 || type == 16;
}
