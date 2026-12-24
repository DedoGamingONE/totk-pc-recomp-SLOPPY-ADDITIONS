// Map travel (MAP_TRAVEL, the QOL row): hold the left stick click (Left Ctrl) and press A (E) on a map stamp or pin to
// fast-travel there, as to a shrine. A alone keeps the game's own stamp menu (edit, delete).
//
// The map screen's A-press handler dispatches on the hovered icon's type, a word at screen +0x308 (2 none, 11 pin,
// 12 stamp, 23 a location marker, ...), with `sub w8, w8, #2` before its jump table (1.2.1 main+0xEC29A0, 1.4.3
// main+0x2154C64; x19 the screen). The patch set `map_travel` turns that instruction into a call here (page +0xa80).
// For a stamp or pin hovered while the left stick click is held (input_buttons_last, Left Ctrl too; the map gives that
// button nothing, while L, R, ZL and ZR turn the Purah Pad's tabs) we read its position from GameData, start the game's
// own warp to it and hand the dispatch type 2 (no action), so the stamp menu stays shut; then we run the displaced sub.
//
// The warp is the one the map's own travel confirm runs for a location marker (1.2.1 main+0x1AFBA64, 1.4.3
// main+0x215BEBC): warpToMarker(warp manager, position *, rotation *) (1.2.1 main+0x198CA5C, 1.4.3 main+0x1FD1470).
// After it the confirm sets the GameData bool 0x0C1CB149 of the map root struct (the map closes for the warp) and clears
// the screen's warp-pending byte (1.2.1 +0xC1E, 1.4.3 +0xCAE). The warp manager is scene component 32: 1.2.1 gets it
// with main+0x1203C3C(scene module, 32); 1.4.3 looks the component up with main+0x89F9B0 and casts it through the type
// record main+0xC1E574 (the component's vtable slot 0). Its int at +0x150 is the warp target's index, -1 for a free
// position. The same calls, in the same order, are how Bivouac (HanSoloBlaster and afiaka87, MIT, totk-mods
// bivouac/src/program/engine/MapStampService.cpp warpToSelectedStamp) sends Link to its camps; the 1.4.3 places were
// found again here by their callers and first instructions.
//
// Positions: the map root struct (hash 0xA642EDDC) holds the icon data struct (0x4895B920); its stamp array
// (0xB5A89823) and pin array (0x306068B1) hold one struct per icon, indexed by the hovered icon's slot at screen +0x30C.
// The position field (0x90DCD485) is a Vector2 (x, z) for stamps, read as the stamp icon widget reads it (1.2.1
// main+0xF914BC, 1.4.3 main+0x2AA72E4), and a Vector3 for pins, read as the map's pin code reads it (1.2.1
// main+0xBDF940, 1.4.3 main+0x5462C0: the call after getByIndex(pins) with the position hash). main+0x9F2534, which
// the travel confirm calls for a location marker, returns true for a pin but leaves the buffer alone: reading pins
// with it sent every pin's travel to 0 0 0 in Hyrule Field. A stamp has no height: see the arrival section.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "dispatch.h"
#include "garments.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "layout.h"
#include "map_travel.h"
#include "platform/platform.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define HOST_MAP_TRAVEL (RT_PATCH_PAGE + 0xa80)

#define HOVER_NONE 2
#define HOVER_PIN 11
#define HOVER_STAMP 12

#define H_MAP_ROOT 0xA642EDDCu
#define H_ICON_DATA 0x4895B920u
#define H_STAMPS 0xB5A89823u
#define H_PINS 0x306068B1u
#define H_POSITION 0x90DCD485u
#define H_MAP_CLOSE_FOR_WARP 0x0C1CB149u
#define H_LAYER 0x192819FAu   // the stamp's map layer (Bivouac writes 0x24950135 for the ground)

#define SCREEN_HOVER_INDEX 0x30C
#define WARP_TARGET_INDEX 0x150

static const struct Game {
    uint64_t gmd_slot, get_struct, get_struct_struct, get_by_index, get_vec2, get_vec3, set_bool;
    uint64_t scene_slot, component, type_record, warp;
    uint32_t pending_byte;
    uint64_t get_enum;   // 0: not mapped (the stamp's layer stays unknown)
} g121 = {0x462E3D8, 0xDDBB04, 0x80E6C4, 0x942FE8, 0xF914BC, 0xBDF940, 0x7AB63C,
          0x462E180, 0x1203C3C, 0, 0x198CA5C, 0xC1E, 0xBAD788},
  g143 = {0x395DFF0, 0x3CFFE8, 0x16FAC0, 0x282ED8, 0x2AA72E4, 0x5462C0, 0x923D20,
          0x395DC70, 0x89F9B0, 0xC1E574, 0x1FD1470, 0xCAE, 0x735698};

static const struct Game *game(void) {
    return rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : 0;
}

static int valid(uint64_t p) { return p >= 0x1000000 && p < 0x8000000000ull && !(p & 3) && mem_guest_readable(p, 8); }

// The stamp's layer: murmur3 hashes of the layer names, as GameData keeps enum values
#define LAYER_GROUND 0x24950135u
#define LAYER_SKY 0xB1085C38u
#define LAYER_UNDERGROUND 0xF0235D8Du   // "Underground" (the stamp array's layer values; MapData.CurrentLayer spells it UnderGround)

// The height a stamp's warp goes to, by its layer. The warp loads the collision around that point, and the game decides
// from it what kind of place Link travels to (at 900 m over the desert it took the trip as one to the sky: Riju stayed
// behind with her farewell line). The landing then finds the ground (the arrival section). In 1.2.1's placement data
// (Banc) the surface's actors sit between y 44 and 775 (1st and 99th percentiles), the sky islands' between 534 and
// 2423 and the Depths' between -1898 and -296: each value lies inside its layer's band.
// TOTK_MAP_TRAVEL_HEIGHT (metres) replaces it, for tests.
static float stamp_height(uint32_t layer) {
    const char *e = cfg_get("TOTK_MAP_TRAVEL_HEIGHT");
    if (e && *e) return strtof(e, 0);
    return layer == LAYER_SKY ? 1500.f : layer == LAYER_UNDERGROUND ? -500.f : 350.f;
}

// ---- arrival: put Link on the ground under the stamp
//
// The warp loads the area around the position it was given and drops Link there; a stamp has no height, so he may
// arrive in the air (a fall from a few hundred metres kills him) or inside rock. Once he stands at the stamp's x and z
// and the area has had ARRIVAL_SETTLE_NS to load its collision, the game's raycast walks the vertical line through the
// stamp from COLUMN_TOP to COLUMN_BOTTOM and Link is moved onto the face the stamp's layer calls for (pick_landing).
// The raycast is Descend's caster (the cleanroom-descend branch, runtime/descend.c cast): bool raycast(from *, to *,
// query *, group *, layer, 0) at 1.2.1 main+0x858590 on the solid layer with the player's collision group
// (main+0x161E990, through x8); Link is moved with the actor's forceSetMatrix (1.2.1 main+0x6BA86C, actor, 3x4 rows,
// 0), as Bivouac's arrival lift does (ActorRuntime.cpp forceSetMatrix, MapStampService.cpp movePlayer). 1.4.3: the
// raycast main+0x2B6900, forceSetMatrix main+0x45CE70 (freecam.c force_set_matrix), the rest in land143's note. The
// stamp's layer is read with the GameData enum getter (1.2.1 main+0xBAD788, 1.4.3 main+0x735698: the call after the
// stamp and pin type hash 0x746585E5 and the layer hash in both versions).
#define ARRIVAL_SETTLE_NS 400000000ull    // collision of the arrival area: wait this long after Link appears
#define ARRIVAL_TIMEOUT_NS 60000000000ull // give up when Link has not reached the stamp in this time
#define ARRIVAL_FLOOR_NS 1000000000ull    // a place with a height: wait this long for a floor near it; a fall of 5 m
#define ARRIVAL_FLOOR_NEAR 30.f           // metres from its height that count as near
#define ARRIVAL_NEAR 4.f                  // metres from the stamp's x and z that count as arrived
#define COLUMN_TOP 3000.f
#define COLUMN_BOTTOM -3000.f
#define COLUMN_MAX 48                     // faces logged and considered at most
#define LAND_ABOVE 0.3f                   // Link's feet go this far above the face he lands on
#define LAYER_SOLID 0x20
#define Q_SIZE 0x200
#define Q_HIT 0x24
#define Q_NORMAL 0x30
#define Q_FACES 0x84
#define Q_ENTRY 1
#define Q_EXIT 2
#define Q_FILTER 0x128

// 1.2.1 loads the query's two vtables from pointer slots and takes the group from the actor (main+0x161E990). 1.4.3
// builds the same query with its vtables' addresses in the code (adrp+add), and inlines the walk from the actor to the
// body the group comes from: actor +0x228, +0x50, +0x20, +0x10, +8, +0x18 (the walk 1.2.1's main+0x161E990 does
// before its own call), then calls main+0xB694D0(body) with the group returned through x8. Both are what the player's
// own ground cast does before the raycast (1.2.1 main+0x161E030, 1.4.3 main+0x1D00420): the same query fields at the
// same offsets, the same layer and the same call shape.
static const struct Land {
    uint64_t raycast, group_of, query_vt, filter_vt, set_matrix;
    int direct;   // 1: query_vt / filter_vt are the vtables themselves and group_of takes the body, not the actor
} land121 = {0x858590, 0x161E990, 0x462E150, 0x462DF20, 0x6BA86C, 0},
  land143 = {0x2B6900, 0xB694D0, 0x361DA10, 0x3929490, 0x45CE70, 1};

static const struct Land *land(void) {
    return rt_game_version == 121 ? &land121 : rt_game_version == 143 ? &land143 : 0;
}

static uint64_t vtable(const struct Land *l, uint64_t at) {
    return (l->direct ? MOD_MAIN_BASE + at : LD64(MOD_MAIN_BASE + at)) + 0x10;
}

typedef struct { float x, y, z; } V3;
typedef struct { float y; int exit; } Face;

static PlatMutex arrive_lock = PLAT_MUTEX_INIT;
static int arrive_armed;              // a stamp warp is under way
static float arrive_x, arrive_z;      // the stamp's position
static uint32_t arrive_layer;         // the stamp's layer enum (0 for a pin)
static float arrive_hint;             // a pin's own height
static uint64_t arrive_t0, arrive_seen;   // when the warp started, when Link was first seen at the stamp

static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, sizeof u); return u; }

// One cast on a scratch frame q (0x230 bytes: the query, the two points, the group).
static int cast_at(Cpu *c, const struct Land *l, uint64_t q, uint64_t group, V3 from, V3 to, uint32_t faces, V3 *hit) {
    uint64_t a = q + 0x200, b = q + 0x210, g = q + 0x220;
    memset((void *)(uintptr_t)q, 0, Q_SIZE);
    ST64(q, vtable(l, l->query_vt));
    ST32(q + 0x3c, fbits(-1.f));
    ST64(q + 0x60, q + Q_FILTER);
    ST32(q + Q_FACES, faces);
    ST32(q + 0x90, 1);
    ST32(q + 0x114, 1);
    ST64(q + Q_FILTER, vtable(l, l->filter_vt));
    ST64(q + 0x130, 0x11);
    ST64(q + 0x138, 0xffffffffull);
    ST64(q + 0x140, ~0ull);
    ST64(q + 0x150, 1);
    memcpy((void *)(uintptr_t)a, &from, 12);
    memcpy((void *)(uintptr_t)b, &to, 12);
    ST64(g, group);
    c->sp = q;
    if (!(rt_call(c, MOD_MAIN_BASE + l->raycast, 6, a, b, q, g, (uint64_t)LAYER_SOLID, (uint64_t)0) & 1)) return 0;
    memcpy(hit, (const void *)(uintptr_t)(q + Q_HIT), 12);
    return isfinite(hit->x) && isfinite(hit->y) && isfinite(hit->z);
}

static int cast(Cpu *c, const struct Land *l, uint64_t q, uint64_t group, V3 from, V3 to, uint32_t faces, float *y) {
    V3 hit;
    if (!cast_at(c, l, q, group, from, to, faces, &hit)) return 0;
    *y = hit.y;
    return 1;
}

// Every face on the vertical line through x, z, top to bottom: entry faces (a solid's top) and exit faces (its
// underside), each found by casting on from just past the face before.
static int column(Cpu *c, const struct Land *l, uint64_t q, uint64_t group, float x, float z, Face *out) {
    int n = 0;
    for (int kind = 0; kind < 2; kind++) {
        float from = COLUMN_TOP, y;
        while (n < COLUMN_MAX &&
               cast(c, l, q, group, (V3){x, from, z}, (V3){x, COLUMN_BOTTOM, z}, kind ? Q_EXIT : Q_ENTRY, &y)) {
            if (y > from - 0.01f || y < COLUMN_BOTTOM + 100.f) break;   // started inside a solid, or the world's floor
            out[n++] = (Face){y, kind};
            from = y - 0.05f;
        }
    }
    for (int i = 1; i < n; i++)   // top to bottom
        for (int j = i; j > 0 && out[j].y > out[j - 1].y; j--) {
            Face t = out[j];
            out[j] = out[j - 1], out[j - 1] = t;
        }
    return n;
}

// Where Link lands, from the column's top faces (highest first). NAN for none.
//   Sky: the highest face.
//   UnderGround: the lowest face below 0 (the Depths' placements end at y -16; the surface's begin around 44).
//   Ground: the faces above 0 fall into bands parted by more than BAND_GAP of open height; the lowest band is the
//     surface and its top face is the ground. A sky island above the surface is a band of its own, while a ruin, a
//     cave or an arch under the ground stays in the surface's band (over the desert: the sand at 221, ruins at 131).
//   A pin carries its own height: the face nearest to it.
#define BAND_GAP 150.f
static float pick_landing(const Face *f, int n, uint32_t layer, float hint) {
    float best = NAN;
    if (layer == LAYER_SKY) {
        for (int i = 0; i < n; i++)
            if (!f[i].exit) return f[i].y;
    } else if (layer == LAYER_UNDERGROUND) {
        for (int i = 0; i < n; i++)
            if (!f[i].exit && f[i].y < 0) best = f[i].y;
    } else if (layer == LAYER_GROUND) {
        float prev = NAN;
        for (int i = 0; i < n; i++) {
            if (f[i].exit || f[i].y < 0) continue;
            if (!isfinite(prev) || prev - f[i].y > BAND_GAP) best = f[i].y;   // a new band starts here
            prev = f[i].y;
        }
    } else {
        for (int i = 0; i < n; i++)
            if (!f[i].exit && (!isfinite(best) || fabsf(f[i].y - hint) < fabsf(best - hint))) best = f[i].y;
    }
    return best;
}

// Link's collision group, with c's stack on the scratch frame q and its registers in use. 0 when it cannot be read.
static int link_group(Cpu *c, const struct Land *l, uint64_t actor, uint64_t q, uint64_t *group) {
    c->sp = q;
    c->x[8] = q + 0x220;   // the group comes back through x8
    uint64_t from = actor;
    if (l->direct) {   // the walk to the body (land143's note)
        static const uint32_t walk[] = {0x228, 0x50, 0x20, 0x10, 0x8, 0x18};
        for (unsigned i = 0; i < sizeof walk / sizeof *walk && from; i++) from = valid(from) ? LD64(from + walk[i]) : 0;
    }
    if (!valid(from)) return 0;
    ST64(q + 0x220, 0);
    rt_call(c, MOD_MAIN_BASE + l->group_of, 1, from);
    *group = LD64(q + 0x220);
    return 1;
}

// The faces at x, z as Link's body meets them. -1 when his collision group cannot be read.
static int floors(Cpu *c, const struct Land *l, uint64_t actor, float x, float z, Face *out) {
    Cpu keep = *c;
    uint64_t q = (c->sp - 0x800) & ~15ull, group;
    int n = link_group(c, l, actor, q, &group) ? column(c, l, q, group, x, z, out) : -1;
    *c = keep;
    return n;
}

int map_travel_ray_face(Cpu *c, const float from[3], const float to[3], float hit[3], float normal[3]) {
    const struct Land *l = land();
    uint64_t actor = frame_player_actor();
    if (!l || !actor) return 0;
    Cpu keep = *c;
    uint64_t q = (c->sp - 0x800) & ~15ull, group;
    V3 at;
    int ok = link_group(c, l, actor, q, &group) &&
             cast_at(c, l, q, group, (V3){from[0], from[1], from[2]}, (V3){to[0], to[1], to[2]}, Q_ENTRY, &at);
    *c = keep;
    if (!ok) return 0;
    hit[0] = at.x, hit[1] = at.y, hit[2] = at.z;
    memcpy(normal, (const void *)(uintptr_t)(q + Q_NORMAL), 3 * sizeof(float));
    return isfinite(normal[0] + normal[1] + normal[2]);
}

int map_travel_ray(Cpu *c, const float from[3], const float to[3], float hit[3]) {
    float normal[3];
    return map_travel_ray_face(c, from, to, hit, normal);
}

static void arrive_locked(Cpu *c) {
    const struct Land *l = land();
    uint64_t now = plat_now_ns(), actor = frame_player_actor();
    if (!l || now - arrive_t0 > ARRIVAL_TIMEOUT_NS) {
        if (l) rt_log("map travel: arrival not seen in %.0f s; Link left where the warp put him", ARRIVAL_TIMEOUT_NS / 1e9);
        arrive_armed = 0;
        return;
    }
    float p[3];
    if (!actor || !frame_step_player_pos(p) || fabsf(p[0] - arrive_x) > ARRIVAL_NEAR || fabsf(p[2] - arrive_z) > ARRIVAL_NEAR) {
        arrive_seen = 0;
        return;
    }
    if (!arrive_seen) arrive_seen = now;
    if (now - arrive_seen < ARRIVAL_SETTLE_NS) return;
    static uint64_t next;   // under arrive_lock
    if (now < next) return;
    Face f[COLUMN_MAX];
    int n = floors(c, l, actor, arrive_x, arrive_z, f);
    float y = pick_landing(f, n, arrive_layer, arrive_hint);
    // With a height to go by, no floor near it may mean that an island's collision is still loading. The wait is short,
    // as Link falls meanwhile and lands with that speed on whatever floor he gets.
    if (n >= 0 && !arrive_layer && !(fabsf(y - arrive_hint) <= ARRIVAL_FLOOR_NEAR) && now - arrive_seen < ARRIVAL_FLOOR_NS) {
        next = now + 100000000ull;
        return;
    }
    arrive_armed = 0;
    if (n < 0) {
        rt_log("map travel: no collision group for Link; he stays where the warp put him");
        return;
    }
    Cpu keep = *c;
    char line[1024];
    int k = snprintf(line, sizeof line, "map travel: arrived at %.1f %.1f %.1f (layer %#x); column:", p[0], p[1], p[2],
                     arrive_layer);
    for (int i = 0; i < n && k < (int)sizeof line - 16; i++) k += snprintf(line + k, sizeof line - k, " %c%.1f", f[i].exit ? 'v' : '^', f[i].y);
    rt_log("%s", line);
    if (!isfinite(y)) {
        rt_log("map travel: no ground under the stamp; Link stays where the warp put him");
        return;
    }
    // Link's rotation (actor +0x2C0, 3x3 rows) with the new position, as forceSetMatrix takes it.
    float r[9], m[12];
    memcpy(r, (const void *)(uintptr_t)(actor + 0x2C0), sizeof r);
    for (int i = 0; i < 3; i++) m[i * 4] = r[i * 3], m[i * 4 + 1] = r[i * 3 + 1], m[i * 4 + 2] = r[i * 3 + 2];
    m[3] = arrive_x, m[7] = y + LAND_ABOVE, m[11] = arrive_z;
    uint64_t mm = (c->sp - 0x100) & ~15ull;
    memcpy((void *)(uintptr_t)mm, m, sizeof m);
    c->sp = mm;
    rt_call(c, MOD_MAIN_BASE + l->set_matrix, 3, actor, mm, (uint64_t)0);
    *c = keep;
    rt_log("map travel: Link set on the face at %.1f (was at %.1f)", y, p[1]);
}

static void travel_test(Cpu *c);
static void place_guest(Cpu *c);

// Once per game pad read (ov_input.c npad_states), with the reading thread's Cpu.
void map_travel_guest(Cpu *c) {
    travel_test(c);
    place_guest(c);
    if (!__atomic_load_n(&arrive_armed, __ATOMIC_ACQUIRE) || !plat_mutex_trylock(&arrive_lock)) return;
    if (arrive_armed) arrive_locked(c);
    plat_mutex_unlock(&arrive_lock);
}

// The warp manager (scene component 32), or 0.
static uint64_t warp_manager(Cpu *c, const struct Game *g);

// The game's travel to a free position.
static void warp_to(Cpu *c, const struct Game *g, uint64_t mgr, const float t[3]) {
    Cpu keep = *c;
    uint64_t sp = (c->sp - 0x400) & ~15ull, pos = sp + 0x140, rot = sp + 0x150;
    c->sp = sp;
    memcpy((void *)(uintptr_t)pos, t, 12);
    memset((void *)(uintptr_t)rot, 0, 12);
    ST32(mgr + WARP_TARGET_INDEX, 0xffffffffu);
    rt_call(c, MOD_MAIN_BASE + g->warp, 3, mgr, pos, rot);
    *c = keep;
}

// The landing after it (arrive_locked). layer 0: the face nearest to t's height, as for a pin.
static void arrive_arm(const float t[3], uint32_t layer) {
    plat_mutex_lock(&arrive_lock);
    arrive_x = t[0], arrive_z = t[2], arrive_layer = layer, arrive_hint = t[1], arrive_t0 = plat_now_ns(), arrive_seen = 0;
    __atomic_store_n(&arrive_armed, 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&arrive_lock);
}

// Test hook: TOTK_MAP_TRAVEL_TEST=<x>,<z>[,<y>][;<x>,<z>[,<y>]...] travels to each place in turn as a ground stamp does
// (y 350 when not given; the landing puts Link on the ground): the first ten seconds after Link first stands in the
// world, each next one TRAVEL_TEST_GAP_NS after the one before, so a scripted run can reach any place of the surface
// and come back (temperature, weather or lighting tests). Coordinates as the game's placement data gives them (Banc
// LocationArea Trans). Link is put on the ground there; on a game version without the landing a stop runs only when
// its y is given, and Link arrives at that height.
#define TRAVEL_TEST_WAIT_NS 10000000000ull
#define TRAVEL_TEST_GAP_NS 120000000000ull
#define TRAVEL_TEST_STOPS 8
static void travel_test(Cpu *c) {
    // this thread only (the pad read): the stops, the next one, when it is due
    static int stage, n_stops, next;   // stage 0 setting not read, 1 running, 2 done or off
    static float to[TRAVEL_TEST_STOPS][3];
    static int given_y[TRAVEL_TEST_STOPS];
    static uint64_t due;
    if (stage == 2) return;
    if (!stage) {
        const char *e = cfg_get("TOTK_MAP_TRAVEL_TEST");
        for (const char *q = e && *e ? e : 0; q && n_stops < TRAVEL_TEST_STOPS; q = strchr(q, ';') ? strchr(q, ';') + 1 : 0) {
            float *t = to[n_stops];
            int n = sscanf(q, "%f,%f,%f", &t[0], &t[2], &t[1]);
            if (n < 2) break;
            if (n == 2) t[1] = stamp_height(LAYER_GROUND);
            given_y[n_stops++] = n == 3;
        }
        stage = n_stops ? 1 : 2;
        if (!n_stops) return;
    }
    float p[3];
    // the title screen reports Link at 0 0 0 before a save is loaded
    if (!frame_player_actor() || !frame_step_player_pos(p) || fabsf(p[0]) + fabsf(p[1]) + fabsf(p[2]) < 1.f) {
        if (!next) due = 0;
        return;
    }
    uint64_t now = plat_now_ns();
    if (!due) due = now + TRAVEL_TEST_WAIT_NS;
    if (now < due) return;
    const float *t = to[next];
    int y_given = given_y[next];
    due = now + TRAVEL_TEST_GAP_NS;
    if (++next >= n_stops) stage = 2;
    const struct Game *g = game();
    uint64_t mgr = g && (land() || y_given) ? warp_manager(c, g) : 0;
    if (!mgr) {
        rt_log("map travel test: no warp on this game version or no warp manager");
        return;
    }
    warp_to(c, g, mgr, t);
    rt_log("map travel test: warp to %.1f %.1f %.1f (Link at %.1f %.1f %.1f)%s", t[0], t[1], t[2], p[0], p[1], p[2],
           land() ? "" : " (no landing on this version)");
    if (land()) arrive_arm(t, LAYER_GROUND);
}

// ---- the teleport page's move (teleport.c)

// Within PLACE_NEAR metres the floor under the target is loaded already: Link is set on it at once, as the free
// camera's teleport sets him (freecam.c, which also keeps the place for its undo). Farther away, or where the raycast
// finds nothing, the game travels there as for a map pin, and the landing above puts him on the floor.
#define PLACE_NEAR 150.f
// A target this far above its floor is meant: a lake's surface over its bed (the raycast sees no water), a ledge
#define PLACE_ABOVE_MIN 2.f
#define PLACE_ABOVE_MAX 12.f
static PlatMutex place_lock = PLAT_MUTEX_INIT;
static int place_armed;
static float place_at[3];

int map_travel_can_place(void) { return game() && land(); }

void map_travel_place(const float to[3]) {
    plat_mutex_lock(&place_lock);
    memcpy(place_at, to, sizeof place_at);
    __atomic_store_n(&place_armed, 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&place_lock);
}

// The game drops a travel asked for in its first seconds after a load, with nothing to show for it: the request waits
// until Link has been in the world, the same one and without a jump, for this long.
#define PLACE_SETTLE_NS 5000000000ull
static int link_settled(void) {   // on the pad-reading thread, once per read
    static uint64_t who, since;
    static float was[3];
    uint64_t actor = frame_player_actor();
    float p[3] = {0, 0, 0};
    if (!actor || !frame_step_player_pos(p) || fabsf(p[0]) + fabsf(p[2]) < 1.f) actor = 0;   // the title has him at 0 0 0
    if (actor != who || fabsf(p[0] - was[0]) + fabsf(p[2] - was[2]) > PLACE_NEAR * 2) who = actor, since = plat_now_ns();
    memcpy(was, p, sizeof was);
    return who && plat_now_ns() - since >= PLACE_SETTLE_NS;
}

static void place_guest(Cpu *c) {
    int settled = link_settled();
    if (!__atomic_load_n(&place_armed, __ATOMIC_ACQUIRE) || !plat_mutex_trylock(&place_lock)) return;
    int armed = place_armed;
    float t[3], p[3];
    memcpy(t, place_at, sizeof t);
    place_armed = 0;
    plat_mutex_unlock(&place_lock);
    const struct Game *g = game();
    const struct Land *l = land();
    uint64_t actor = frame_player_actor();
    if (!armed || !g || !l || !actor || !frame_step_player_pos(p)) return;
    float dx = t[0] - p[0], dy = t[1] - p[1], dz = t[2] - p[2];
    if (dx * dx + dy * dy + dz * dz <= PLACE_NEAR * PLACE_NEAR) {
        Face f[COLUMN_MAX];
        float y = pick_landing(f, floors(c, l, actor, t[0], t[2], f), 0, t[1]);
        if (isfinite(y) && fabsf(y - t[1]) <= PLACE_NEAR) {
            float above = t[1] - y;
            double to[3] = {t[0], above > PLACE_ABOVE_MIN && above < PLACE_ABOVE_MAX ? t[1] : y + LAND_ABOVE, t[2]};
            rt_log("teleport: floor at %.1f for the height %.1f", y, t[1]);
            freecam_teleport(to);
            return;
        }
    }
    if (!settled) {   // a request made meanwhile takes this one's place
        plat_mutex_lock(&place_lock);
        if (!place_armed) memcpy(place_at, t, sizeof place_at), place_armed = 1;
        plat_mutex_unlock(&place_lock);
        return;
    }
    uint64_t mgr = warp_manager(c, g);
    if (!mgr) {
        rt_log("teleport: no warp manager");
        return;
    }
    warp_to(c, g, mgr, t);
    arrive_arm(t, 0);
    rt_log("teleport: travel to %.1f %.1f %.1f (Link at %.1f %.1f %.1f)", t[0], t[1], t[2], p[0], p[1], p[2]);
}

static uint64_t warp_manager(Cpu *c, const struct Game *g) {
    uint64_t holder = LD64(MOD_MAIN_BASE + g->scene_slot);
    uint64_t scene = valid(holder) ? LD64(holder) : 0;
    if (!valid(scene)) return 0;
    uint64_t comp = rt_call(c, MOD_MAIN_BASE + g->component, 2, scene, (uint64_t)32);
    if (!g->type_record || !valid(comp)) return valid(comp) ? comp : 0;
    uint64_t record = rt_call(c, MOD_MAIN_BASE + g->type_record, 0);
    uint64_t vt = LD64(comp);
    if (!valid(vt) || !valid(LD64(vt))) return 0;
    uint64_t mgr = rt_call(c, LD64(vt), 2, comp, record);
    return valid(mgr) ? mgr : 0;
}

// Reads the hovered stamp's or pin's position and starts the warp. 1 when the warp started.
static int travel(Cpu *c, const struct Game *g, uint32_t type, uint64_t screen) {
    uint32_t slot = *(volatile uint32_t *)(uintptr_t)(screen + SCREEN_HOVER_INDEX);
    if (slot >= 1000) {
        rt_log("map travel: hovered slot %u out of range", slot);
        return 0;
    }
    if (!land()) {   // without the landing a warp may leave Link high in the air: no travel on this version yet
        static int told;
        if (!told++) rt_log("map travel: not on this game version yet (no landing); the map acts as usual");
        return 0;
    }
    uint64_t gmd_holder = LD64(MOD_MAIN_BASE + g->gmd_slot), gmd = valid(gmd_holder) ? LD64(gmd_holder) : 0;
    if (!valid(gmd)) {
        rt_log("map travel: GameData not found");
        return 0;
    }
    // Scratch on a frame below the guest's stack: three 16-byte GameData handles, the position and the rotation.
    uint64_t sp = (c->sp - 0x400) & ~15ull, root = sp + 0x100, icons = sp + 0x110, item = sp + 0x120, pos = sp + 0x140,
             rot = sp + 0x150;
    memset((void *)(uintptr_t)root, 0, 0x60);
    c->sp = sp;
    if (!(rt_call(c, MOD_MAIN_BASE + g->get_struct, 3, gmd, root, (uint64_t)H_MAP_ROOT) & 1) ||
        !(rt_call(c, MOD_MAIN_BASE + g->get_struct_struct, 4, gmd, icons, root, (uint64_t)H_ICON_DATA) & 1) ||
        !(rt_call(c, MOD_MAIN_BASE + g->get_by_index, 5, gmd, item, icons,
                  (uint64_t)(type == HOVER_STAMP ? H_STAMPS : H_PINS), (uint64_t)slot) & 1)) {
        rt_log("map travel: %s %u has no GameData entry", type == HOVER_STAMP ? "stamp" : "pin", slot);
        return 0;
    }
    float p[3] = {0};
    uint32_t layer = 0;
    if (type == HOVER_STAMP) {
        float xz[2];
        if (!(rt_call(c, MOD_MAIN_BASE + g->get_vec2, 4, gmd, pos, item, (uint64_t)H_POSITION) & 1)) {
            rt_log("map travel: stamp %u has no position", slot);
            return 0;
        }
        memcpy(xz, (const void *)(uintptr_t)pos, sizeof xz);
        if (g->get_enum && (rt_call(c, MOD_MAIN_BASE + g->get_enum, 4, gmd, pos, item, (uint64_t)H_LAYER) & 1))
            layer = *(volatile uint32_t *)(uintptr_t)pos;
        p[0] = xz[0], p[1] = stamp_height(layer), p[2] = xz[1];
    } else {
        if (!(rt_call(c, MOD_MAIN_BASE + g->get_vec3, 4, gmd, pos, item, (uint64_t)H_POSITION) & 1)) {
            rt_log("map travel: pin %u has no position", slot);
            return 0;
        }
        memcpy(p, (const void *)(uintptr_t)pos, sizeof p);
    }
    // 0 0 0 is what an unread or empty slot gives: never a place to travel to (the middle of Hyrule Field)
    if (!isfinite(p[0]) || !isfinite(p[1]) || !isfinite(p[2]) || fabsf(p[0]) + fabsf(p[2]) < 1.f) {
        rt_log("map travel: %s %u at an unusable position", type == HOVER_STAMP ? "stamp" : "pin", slot);
        return 0;
    }
    uint64_t mgr = warp_manager(c, g);
    if (!mgr) {
        rt_log("map travel: no warp manager");
        return 0;
    }
    memcpy((void *)(uintptr_t)pos, p, sizeof p);
    memset((void *)(uintptr_t)rot, 0, 12);
    ST32(mgr + WARP_TARGET_INDEX, 0xffffffffu);
    rt_call(c, MOD_MAIN_BASE + g->warp, 3, mgr, pos, rot);
    rt_call(c, MOD_MAIN_BASE + g->set_bool, 4, gmd, (uint64_t)1, root, (uint64_t)H_MAP_CLOSE_FOR_WARP);
    *(volatile uint8_t *)(uintptr_t)(screen + g->pending_byte) = 0;
    arrive_arm(p, layer);
    float now[3] = {0};
    int have = frame_step_player_pos(now);
    rt_log("map travel: %s %u -> %.1f %.1f %.1f (Link at %s%.1f %.1f %.1f)", type == HOVER_STAMP ? "stamp" : "pin", slot,
           p[0], p[1], p[2], have ? "" : "? ", now[0], now[1], now[2]);
    return 1;
}

// The patched `sub w8, w8, #2` of the map's A-press dispatch: x8 the hovered type, x19 the screen.
static void map_travel_pick(Cpu *c) {
    uint32_t type = (uint32_t)c->x[8];
    const struct Game *g = game();
    if (cfg_bool("TOTK_MAP_TRAVEL_DEBUG")) rt_log("map travel: A on hovered type %u (stick click %s)", type, (input_buttons_last() >> B_STICK_L) & 1 ? "held" : "up");
    int held = (input_buttons_last() >> B_STICK_L) & 1;
    if (g && held && (type == HOVER_STAMP || type == HOVER_PIN) && valid(c->x[19])) {
        Cpu keep = *c;
        int ok = travel(c, g, type, keep.x[19]);
        *c = keep;
        if (ok) type = HOVER_NONE;
    }
    c->x[8] = (uint32_t)(type - 2);   // the displaced sub; a 32-bit write clears the upper half
}

__attribute__((constructor)) static void map_travel_register(void) { rt_register_host(HOST_MAP_TRAVEL, map_travel_pick); }

#else

void map_travel_guest(Cpu *c) { (void)c; }
int map_travel_can_place(void) { return 0; }
int map_travel_ray_face(Cpu *c, const float from[3], const float to[3], float hit[3], float normal[3]) { (void)c, (void)from, (void)to, (void)hit, (void)normal; return 0; }
int map_travel_ray(Cpu *c, const float from[3], const float to[3], float hit[3]) { (void)c, (void)from, (void)to, (void)hit; return 0; }
void map_travel_place(const float to[3]) { (void)to; }

#endif
