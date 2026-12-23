// Inventory camera: camera shots on the bones of the inventory's own Link (the PouchPlayer actor), blended with a
// critically damped spring.
//
// How the game draws the inventory Link: a global UI object G owns a controller P = [G + 0x1ab8]. Every frame the UI
// update calls P's step (1.2.1 main+0xcdb724, inlined in 1.4.3's main+0x89e4c4), which rewrites the ModelViewer
// scene's camera and projection from constants: eye (-0.2, 1.2, 4.75), at (0, 0.95, 0), fovy 30 degrees, screen offset
// (-0.3, -0.005), or (-0.25, -0.005) while the right stick turns Link. Two patch-set sites in that step call here:
//   S1 (page + 0xd00) at the `ldr x8, [x19]` before the camera's matrix update: x19 is the camera. The hook runs the
//      load, then writes our eye and at (the f32 and f64 copies) so the game builds the view matrix from them.
//   S2 (page + 0xd10) at the `stur x8, [x19, #0xb4]` that stores the projection's screen offset: x19 is the
//      projection. The hook runs the store and lowers the near plane (see inv_proj_hook).
// Nothing needs restoring: the step writes the constants again next frame, so with the setting off the camera is
// the game's at once.
#include "inv_cam.h"

#include <math.h>
#include <stdatomic.h>
#include "input_map.h"
#include "armor_preview.h"
#include "armor_sets.h"
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "host.h"
#include "input.h"
#include "inv_look.h"
#include "layout.h"
#include "platform/platform.h"
#include "screenshot.h"
#include "skeleton.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int read_guest(uint64_t a, void *out, size_t n) { return a && plat_mem_read(a, out, n); }
static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return read_guest(a, &p, 8) ? p : 0;
}
static int is_ptr(uint64_t p) { return p >= 0x100000000ull; }

enum {
    G_POUCH_PLAYER = 0x1ab8,    // P, the inventory Link's controller
    G_ROTATE_MODE = 0x1fcbd,    // u8: the right stick turns Link
    P_LINK_HANDLE = 0x10,       // ActorLink at P + 8: handle pointer, id at P + 0x18
    P_LINK_ID = 0x18,
    P_CATEGORY = 0x68,          // s32: the active pouch category (QueryGetPouchPlayerActiveCategory); trails G_TAB
    G_TAB = 0x18c,              // s32: the open tab (TAB_*), set at once on L/R
    G_CURSOR = 0x1d8,           // s32: the cursor's slot in the open tab, row-major, -1 while the tab has none
    CAM_EYE_F = 0x38, CAM_AT_F = 0x44, CAM_EYE_D = 0x60, CAM_AT_D = 0x78,
};

// The game's own shot, as orbit parameters around its look-at point (eye - at = (-0.2, 0.25, 4.75)).
static const double VANILLA_AT[3] = {0.0, 0.95, 0.0};
#define VANILLA_DIST 4.760777
#define VANILLA_YAW (-0.042080)     // atan2(-0.2, 4.75)
#define VANILLA_PITCH 0.052535      // asin(0.25 / 4.760777)

// The inventory's tabs, left to right, as G_TAB numbers them (1.2.1 and 1.4.3; found with a scripted L/R walk).
enum { TAB_ARMOR, TAB_BOWS, TAB_SHIELDS, TAB_WEAPONS, TAB_MATERIALS, TAB_FOOD, TAB_ZONAI, TAB_KEY, TAB_SYSTEM };

// What the doll holds or carries: the equipment actors the inventory puts on the PouchPlayer (equip_find).
enum { EQ_WEAPON, EQ_BOW, EQ_SHIELD, N_EQ };

// The shots. item: the equipment piece whose middle the shot looks at (EQ_*, -1 none), framed by its size, wherever the
// doll holds or carries it in the open tab. The doll shows only what is equipped, so with nothing equipped there (or
// its model not readable yet) an item shot keeps the overview: the empty hand hangs at the hip. bone_a, bone_b: the
// bones of the other shots, up to two (midpoint), none = the game's look-at point. The armour shots frame the piece the
// doll has on in that slot (armor_box) and use their bones and dist while it cannot be read. dist in metres at the game's 30-degree field of view (a shot shows 0.54 * dist metres of
// height), the bone shot's distance and the item shot's longest; yaw/pitch are added to the game's own direction.
// Negative yaw swings the camera to Link's right (screen left): the shield on his left side blocks close shots taken
// from that side.
typedef struct {
    const char *name;
    int item;
    const char *bone_a, *bone_b;
    double dy, dist, yaw_deg, pitch_deg;
} Shot;
static const Shot SHOTS[] = {
    {"overview", -1, NULL, NULL, 0.0, VANILLA_DIST, 0, 0},
    {"head", -1, "Head", NULL, 0.04, 1.7, -14, 4},
    {"upper body", -1, "Spine_2", NULL, 0.0, 2.6, -12, 3},
    {"legs", -1, "Leg_2_L", "Leg_2_R", 0.05, 3.0, -6, 2},
    {"right hand", EQ_WEAPON, NULL, NULL, 0.0, 3.0, -32, 5},
    {"back", -1, "Pod_A", NULL, 0.0, 3.0, -160, 6},
    {"bow", EQ_BOW, NULL, NULL, 0.0, 2.6, 18, 4},          // the Bows tab puts the bow in Link's left hand
    {"shield", EQ_SHIELD, NULL, NULL, 0.0, 3.3, 22, 3},    // the Shields tab shows the shield on his left arm
};
enum { SHOT_OVERVIEW, SHOT_HEAD, SHOT_UPPER, SHOT_LEGS, SHOT_RIGHT_HAND, SHOT_BACK, SHOT_BOW, SHOT_SHIELD };
#define N_SHOTS ((int)(sizeof SHOTS / sizeof SHOTS[0]))

static const char *const BONES[] = {"Head", "Spine_2", "Leg_2_L", "Leg_2_R", "Weapon_R", "Weapon_L", "Pod_A", "Root"};
#define N_BONES ((int)(sizeof BONES / sizeof BONES[0]))

typedef struct { double x, v; } Spring;

static struct {
    uint64_t last_ns;          // last S1 call; a gap means the inventory was closed
    uint64_t open_ns;          // when the inventory opened
    int demo_shots;            // inv_cam_demo: screenshots requested so far
    int shot;
    int category;
    int64_t hover_key;         // tab << 32 | cursor of the item under the cursor
    uint64_t hover_ns;         // when the cursor came to it
    int item_shot;             // the camera shows the hovered item's shot, not the overview
    int held_off;              // Look mode chose the whole of Link for this item
    int logged;
    int aimed;                 // the shot last logged by camera_step
    int32_t armor_cursor;      // the armour tab's slot armor_hover looked up, -1 none
    uint64_t armor_ns;         // when it did
    int armor_part;            // the piece's part (ARMOR_*), -1 unknown
    char armor_name[ARMOR_ACTOR];   // its actor name
    Spring at[3], dist, yaw, pitch;
    double aside;              // how far shots stay clear of the panels, 1 as measured; closer views need less
    Spring middle;             // 0: Link beside the panels, where the game has him; 1: in the middle of the picture
    SkelCache skel;
} S;

static double transition_s(void) {
    static unsigned seen = ~0u;
    static double t = 0.35;
    unsigned v = cfg_version();
    if (v != seen) {
        seen = v;
        int ms = cfg_int("TOTK_INV_CAM_TRANSITION_MS");
        t = ms < 0 ? 0.35 : ms > 2000 ? 2.0 : ms / 1000.0;
    }
    return t;
}

// Critically damped spring, implicit Euler (stable at any step): settles to within 1% in about `t` seconds.
static void spring(Spring *s, double target, double dt, double t) {
    if (t <= 0.0) {
        s->x = target, s->v = 0.0;
        return;
    }
    double w = 6.6 / t, f = 1.0 + 2.0 * dt * w, oo = w * w, hoo = dt * oo, hhoo = dt * hoo;
    double inv = 1.0 / (f + hhoo);
    double x = (f * s->x + dt * s->v + hhoo * target) * inv;
    s->v = (s->v + hoo * (target - s->x)) * inv;
    s->x = x;
}

// Settings read again only when the ini changes (cfg_version).
static struct {
    unsigned seen;
    int auto_shot, hover_s, demo_ms;
    double zoom[ARMOR_PARTS], height[ARMOR_PARTS];   // armour shots: 1 = as framed; metres the camera looks higher
} C = {~0u, 0, 10, 0, {1, 1, 1}, {0, 0, 0}};
static void read_settings(void) {
    unsigned v = cfg_version();
    if (v == C.seen) return;
    C.seen = v;
    C.auto_shot = cfg_bool("TOTK_INV_CAM_AUTO") != 0;
    int h = cfg_int("TOTK_INV_CAM_HOVER_DELAY");
    C.hover_s = h < 0 ? 10 : h > 60 ? 60 : h;
    int d = cfg_int("TOTK_INV_CAM_DEMO");
    C.demo_ms = d < 0 ? 0 : d;
    static const char *const zoom[ARMOR_PARTS] = {"TOTK_INV_CAM_HEAD_ZOOM", "TOTK_INV_CAM_BODY_ZOOM", "TOTK_INV_CAM_LEGS_ZOOM"};
    static const char *const height[ARMOR_PARTS] = {"TOTK_INV_CAM_HEAD_HEIGHT", "TOTK_INV_CAM_BODY_HEIGHT", "TOTK_INV_CAM_LEGS_HEIGHT"};
    for (int p = 0; p < ARMOR_PARTS; p++) {
        C.zoom[p] = fmin(fmax(cfg_int(zoom[p]), 50), 200) / 100.0;
        C.height[p] = fmin(fmax(cfg_int(height[p]), -40), 40) / 100.0;
    }
}

static const int part_shot[ARMOR_PARTS] = {SHOT_HEAD, SHOT_UPPER, SHOT_LEGS};

// The shot of the item under the cursor, by tab. Armour goes to the hovered piece's slot (head, upper body, legs) that
// armor_hover read from GameData, or to the upper body while that is unknown.
static int item_shot_for(int tab, int cursor) {
    if (cursor < 0) return SHOT_OVERVIEW;
    switch (tab) {
    case TAB_ARMOR: return S.armor_cursor == cursor && S.armor_part >= 0 ? part_shot[S.armor_part] : SHOT_UPPER;
    case TAB_BOWS: return SHOT_BOW;
    case TAB_SHIELDS: return SHOT_SHIELD;
    case TAB_WEAPONS: return SHOT_RIGHT_HAND;
    default: return SHOT_OVERVIEW;
    }
}

// The hover rule: a new item under the cursor brings the overview back (or its own shot at once with
// inv_cam_auto); the item's shot follows once it has been hovered inv_cam_hover_delay seconds (0: never by itself).
// Look mode (inv_look.c) says which of the two it wants for every item, and the last item keeps it when it closes.
static void hover(uint64_t g, uint64_t now) {
    read_settings();
    int32_t tab = -1, cursor = -1;
    read_guest(g + G_TAB, &tab, 4), read_guest(g + G_CURSOR, &cursor, 4);
    int64_t key = (int64_t)tab << 32 | (uint32_t)cursor;
    if (key != S.hover_key) {
        S.hover_key = key, S.hover_ns = now, S.item_shot = C.auto_shot, S.held_off = 0;
    }
    int base = inv_look_base();
    if (base != LOOK_BASE_SHOT) {
        S.item_shot = base == LOOK_BASE_ITEM;
        S.held_off = !S.item_shot;   // the delay must not bring it back while the cursor stays
    }
    if (!S.item_shot && !S.held_off && C.hover_s && now - S.hover_ns >= (uint64_t)C.hover_s * 1000000000u) S.item_shot = 1;
    int want = S.item_shot ? item_shot_for(tab, cursor) : SHOT_OVERVIEW;
    // The armour browser's rows cover the grid and take L3: a slot view shows its part at once, a set the whole of Link.
    int row = tab == TAB_ARMOR ? armor_preview_row_part() : -1;
    if (row >= 0) want = row < ARMOR_PARTS ? part_shot[row] : SHOT_OVERVIEW;
    if (want != S.shot) {
        S.shot = want;
        rt_log("inv_cam: shot %s (tab %d cursor %d)", SHOTS[want].name, tab, cursor);
    }
}

static void snap_vanilla(void) {
    for (int i = 0; i < 3; i++) S.at[i].x = VANILLA_AT[i], S.at[i].v = 0;
    S.dist.x = VANILLA_DIST, S.yaw.x = VANILLA_YAW, S.pitch.x = VANILLA_PITCH;
    S.dist.v = S.yaw.v = S.pitch.v = 0;
    S.middle.x = S.middle.v = 0;
}

static uint64_t g_object(void) {
    uint64_t slot = MOD_MAIN_BASE + (RT_V143 ? 0x3a81678ull : 0x46cbc98ull);
    return read_ptr(slot);
}

// The PouchPlayer actor behind P's ActorLink (1.2.1 main+0x74ad6c): handle->actor when the ids match.
static uint64_t pouch_actor(uint64_t p) {
    int32_t id = -1;
    if (!read_guest(p + P_LINK_ID, &id, 4) || id == -1) return 0;
    uint64_t h = read_ptr(p + P_LINK_HANDLE);
    int32_t hid = 0;
    if (!is_ptr(h) || !read_guest(h + 0x48, &hid, 4) || hid != id) return 0;
    return read_ptr(h + 0x40);
}

// The inventory's Link now, 0 without one (armor_preview.c).
uint64_t inv_doll(void) {
    uint64_t g = g_object(), p = is_ptr(g) ? read_ptr(g + G_POUCH_PLAYER) : 0;
    return is_ptr(p) ? pouch_actor(p) : 0;
}

// ---- The doll's equipment and where its middle is
//
// The inventory dresses the PouchPlayer with actors of its own: the weapon, bow and shield, the armour pieces, the
// sheath and quiver. The doll's components keep them in slot arrays (on 1.2.1 the component with vtable main+0x4324790
// holds the weapon, shield and bow): a pointer in the component leads to slots 0x60 bytes apart with the actor at
// +0x40. Each tab change makes new actors in the same slots, so the camera keeps the path (component, pointer, slot)
// and reads the actor through it each frame. equip_find looks for the paths once per doll, two components per frame,
// by the names of the actors' models, so neither the component's index nor its offsets are written into the code.
#define EQ_COMPONENTS 48        // components of the doll searched
#define EQ_COMP_SPAN 0x400      // bytes of each component searched for the slot pointer
#define EQ_SLOT0 0x40           // the actor in slot 0 of a slot array
#define EQ_SLOT_STRIDE 0x60
#define EQ_SLOTS 3
#define EQ_MAX_SHAPES 48
#define EQ_OFF_FRAMES 60        // about a second

typedef struct { int comp; uint32_t off; int slot; } EquipPath;

static struct {
    uint64_t doll;              // the doll these paths are for
    EquipPath path[N_EQ];       // comp -1: not found
    int off_frames[N_EQ];       // shots in a row that found the path's piece off the doll (shot_target)
    int next_comp;              // the search's next component, EQ_COMPONENTS when done
    uint64_t done_ns;           // when the last search ended: a piece equipped later is looked for again
    uint32_t fmdl_o1, fmdl_o2;  // the model unit's path to its FMDL resource, learnt once (equip_fmdl)
    int fmdl_known;
} E;

// The model of an actor (components -> [+8] model component -> [+0x28] model), as runtime/skeleton.c walks it.
static uint64_t actor_model(uint64_t actor) {
    uint64_t components = is_ptr(actor) ? read_ptr(actor + 0x228) : 0;
    uint64_t component = is_ptr(components) ? read_ptr(components + 8) : 0;
    return is_ptr(component) ? read_ptr(component + 0x28) : 0;
}

// The first model unit of an actor, its runtime skeleton and the skeleton's resource.
static int actor_unit(uint64_t actor, uint64_t *unit, uint64_t *skel, uint64_t *res_skel) {
    uint64_t model = actor_model(actor);
    uint32_t count = 0;
    if (!is_ptr(model) || !read_guest(model + 0x20, &count, 4) || !count || count > 64) return 0;
    uint64_t list = read_ptr(model + 0x28), entry = is_ptr(list) ? read_ptr(list) : 0;
    *unit = is_ptr(entry) ? read_ptr(entry) : 0;
    *skel = is_ptr(*unit) ? read_ptr(*unit + (RT_V143 ? 0x110u : 0x170u)) : 0;
    *res_skel = is_ptr(*skel) ? read_ptr(*skel) : 0;
    return is_ptr(*res_skel);
}

// The unit's FMDL (the bfres model: "FMDL", name at +8, skeleton at +0x18, shapes at +0x28). Its path from the unit is
// found once by searching two pointer steps for the FMDL whose skeleton is the unit's, then reused for every unit.
static int fmdl_at(uint64_t q, uint64_t res_skel) {
    uint32_t magic = 0;
    return is_ptr(q) && read_guest(q, &magic, 4) && magic == 0x4c444d46u && read_ptr(q + 0x18) == res_skel;
}
static uint64_t equip_fmdl(uint64_t unit, uint64_t res_skel) {
    if (E.fmdl_known) {
        uint64_t q = read_ptr(read_ptr(unit + E.fmdl_o1) + E.fmdl_o2);
        return fmdl_at(q, res_skel) ? q : 0;
    }
    uint64_t a[0x400 / 8], b[0x100 / 8];
    if (!read_guest(unit, a, sizeof a)) return 0;
    for (uint32_t i = 0; i < 0x400 / 8; i++) {
        if (!is_ptr(a[i]) || !read_guest(a[i], b, sizeof b)) continue;
        for (uint32_t k = 0; k < 0x100 / 8; k++)
            if (fmdl_at(b[k], res_skel)) {
                E.fmdl_o1 = i * 8, E.fmdl_o2 = k * 8, E.fmdl_known = 1;
                rt_log("inv_cam: model resource at unit +%#x +%#x", E.fmdl_o1, E.fmdl_o2);
                return b[k];
            }
    }
    return 0;
}

// A bfres string: a u16 length, then the text.
static int res_name(uint64_t str, char *name, size_t cap) {
    uint16_t len = 0;
    if (!is_ptr(str) || !read_guest(str, &len, 2) || !len || len >= cap || !read_guest(str + 2, name, len)) return 0;
    name[len] = 0;
    return 1;
}
static int model_name(uint64_t actor, char *name, size_t cap) {
    uint64_t unit, skel, res_skel;
    if (!actor_unit(actor, &unit, &skel, &res_skel)) return 0;
    uint64_t fmdl = equip_fmdl(unit, res_skel);
    return is_ptr(fmdl) && res_name(read_ptr(fmdl + 8), name, cap);
}

// The role of an equipment actor by its model's name, -1 for anything else (armour, sheath, quiver, arrows, the hand).
static int equip_role(uint64_t actor) {
    char name[64];
    if (!model_name(actor, name, sizeof name)) return -1;
    if (!strncmp(name, "Weapon_Bow_", 11)) return EQ_BOW;
    if (!strncmp(name, "Weapon_Shield_", 14)) return EQ_SHIELD;
    if (!strncmp(name, "Weapon_Sword_", 13) || !strncmp(name, "Weapon_Lsword_", 14) || !strncmp(name, "Weapon_Spear_", 13))
        return EQ_WEAPON;
    return -1;
}

static uint64_t equip_slot_actor(uint64_t doll, const EquipPath *p) {
    uint64_t comps = read_ptr(doll + 0x228), comp = is_ptr(comps) ? read_ptr(comps + 8ull * (uint32_t)p->comp) : 0;
    uint64_t arr = is_ptr(comp) ? read_ptr(comp + p->off) : 0;
    return is_ptr(arr) ? read_ptr(arr + EQ_SLOT0 + (uint64_t)EQ_SLOT_STRIDE * (uint32_t)p->slot) : 0;
}

static int equip_on_doll(uint64_t actor, double centre[3], double half[3]);

// One step of the search: the next two components of the doll. A new doll starts it again; a finished search with a
// piece missing starts again after 2 s (the player may equip one while the inventory is open).
static void equip_find(uint64_t doll, uint64_t now) {
    if (doll != E.doll) {
        E.doll = doll;
        for (int r = 0; r < N_EQ; r++) E.path[r].comp = -1;
        E.next_comp = 0;
    }
    if (E.next_comp >= EQ_COMPONENTS) {
        int missing = 0;
        for (int r = 0; r < N_EQ; r++) missing |= E.path[r].comp < 0;
        if (!missing || now - E.done_ns < 2000000000ull) return;
        E.next_comp = 0;
    }
    uint64_t comps = read_ptr(doll + 0x228);
    for (int step = 0; step < 2 && E.next_comp < EQ_COMPONENTS; step++, E.next_comp++) {
        uint64_t comp = is_ptr(comps) ? read_ptr(comps + 8ull * (uint32_t)E.next_comp) : 0;
        uint64_t words[EQ_COMP_SPAN / 8];
        if (!is_ptr(comp) || !read_guest(comp, words, sizeof words)) continue;
        for (uint32_t i = 1; i < EQ_COMP_SPAN / 8; i++) {   // word 0 is the vtable
            uint64_t slots[(EQ_SLOT0 + EQ_SLOT_STRIDE * EQ_SLOTS) / 8];
            if (!is_ptr(words[i]) || !read_guest(words[i], slots, sizeof slots)) continue;
            for (int k = 0; k < EQ_SLOTS; k++) {
                uint64_t a = slots[(EQ_SLOT0 + EQ_SLOT_STRIDE * k) / 8];
                if (!is_ptr(a) || a == doll) continue;
                int r = equip_role(a);
                double c[3], h[3];
                if (r < 0 || E.path[r].comp >= 0 || !equip_on_doll(a, c, h)) continue;
                E.path[r] = (EquipPath){E.next_comp, i * 8, k};
                rt_log("inv_cam: equipment %d at component %d +%#x slot %d", r, E.next_comp, i * 8, k);
            }
        }
    }
    if (E.next_comp >= EQ_COMPONENTS) E.done_ns = now;
}

// The middle and size of an equipment piece: the union of its shapes' boxes, each placed by its bone's world matrix
// (runtime/skeleton.c reads the same matrices). A bfres shape is an FSHP of 0x60 bytes: name +8, skin bone list +0x20,
// boxes +0x38 (centre and half extent), u16 bone +0x54, u16 length of the skin bone list +0x58, u8 bones per vertex
// +0x5a. What the box is measured in depends on the skinning:
// - no skinning (weapons, bows, shields): the space of the shape's bone;
// - one skin bone (a helmet, a brooch): the space of that bone;
// - more: every vertex in the space of each bone that moves it, all in one box around zero. That says how far the shape
//   reaches from its bones, not where it is, so the bones themselves are measured, with SKIN_PAD for the cloth on them.
// garment: an armour piece. Its models also carry the skin, face and hair it leaves bare, which are left out when
// anything else is there: a hat is framed as the hat, not as the hair down the back.
#define FSHP_SIZE 0x60
#define SKIN_PAD 0.07
#define MAX_BONES 2048
static int bare_shape(uint64_t str) {
    char name[96];
    if (!res_name(str, name, sizeof name)) return 0;
    return strstr(name, "Skin") || strstr(name, "Body_") || strstr(name, "Face") || strstr(name, "Hair");
}
static void grow(double lo[3], double hi[3], const float m[16], const float at[3], const float half[3], double pad) {
    for (int a = 0; a < 3; a++) {   // world = m[12..14] + col0 * x + col1 * y + col2 * z (columns of 4 floats)
        double c = m[12 + a] + m[a] * at[0] + m[4 + a] * at[1] + m[8 + a] * at[2];
        double e = fabs(m[a]) * half[0] + fabs(m[4 + a]) * half[1] + fabs(m[8 + a]) * half[2] + pad;
        lo[a] = fmin(lo[a], c - e), hi[a] = fmax(hi[a], c + e);
    }
}
static int equip_box(uint64_t actor, int garment, double centre[3], double half[3]) {
    static float mats[MAX_BONES][16];   // the camera hook's thread only
    uint64_t unit, skel, res_skel;
    if (!actor_unit(actor, &unit, &skel, &res_skel)) return 0;
    uint64_t fmdl = equip_fmdl(unit, res_skel), shapes = is_ptr(fmdl) ? read_ptr(fmdl + 0x28) : 0;
    uint64_t world = read_ptr(skel + 0x20), dict = read_ptr(res_skel + 8);
    uint32_t bones = 0;
    if (!is_ptr(shapes) || !is_ptr(world) || !is_ptr(dict) || !read_guest(dict + 4, &bones, 4) || !bones ||
        bones > MAX_BONES || !read_guest(world, mats, bones * sizeof mats[0]))
        return 0;
    double lo[3] = {1e9, 1e9, 1e9}, hi[3] = {-1e9, -1e9, -1e9};
    int n = 0;
    for (int bare = !garment; bare < 2 && !n; bare++)   // a garment that is bare skin or hair only: all of it
        for (int k = 0; k < EQ_MAX_SHAPES; k++) {
            uint8_t sh[FSHP_SIZE];
            if (!read_guest(shapes + FSHP_SIZE * (uint64_t)k, sh, sizeof sh) || memcmp(sh, "FSHP", 4)) break;
            uint64_t name, list, bb;
            uint16_t bone, count, skin[MAX_BONES];
            memcpy(&name, sh + 8, 8), memcpy(&list, sh + 0x20, 8), memcpy(&bb, sh + 0x38, 8);
            memcpy(&bone, sh + 0x54, 2), memcpy(&count, sh + 0x58, 2);
            if (!bare && bare_shape(name)) continue;
            if (sh[0x5a]) {
                if (!count || count > MAX_BONES || !read_guest(list, skin, count * sizeof skin[0])) continue;
            } else {
                skin[0] = bone, count = 1;
            }
            float box[6] = {0};
            if (count == 1 && !read_guest(bb, box, sizeof box)) continue;
            int ok = 1;
            for (int j = 0; j < 6; j++) ok &= isfinite(box[j]) && fabsf(box[j]) < 20.0f && (j < 3 || box[j] >= 0);
            for (int i = 0; ok && i < count; i++) {
                if (skin[i] >= bones) continue;
                const float *m = mats[skin[i]];
                int fine = 1;
                for (int j = 0; j < 16; j++) fine &= isfinite(m[j]) && fabsf(m[j]) < 1e4f;
                if (fine) grow(lo, hi, m, box, box + 3, count > 1 ? SKIN_PAD : 0), n++;
            }
        }
    if (!n) return 0;
    for (int a = 0; a < 3; a++) centre[a] = 0.5 * (lo[a] + hi[a]), half[a] = 0.5 * (hi[a] - lo[a]);
    return half[0] < 3 && half[1] < 3 && half[2] < 3;
}

// The box of a piece the doll holds or carries. The doll stands at the scene's origin, about 1.7 m tall: a piece whose
// middle is below his ankles, above his head or more than an arm's length to the side is not on him. The inventory
// keeps copies of the same equipment elsewhere (on 1.2.1 one was found in component 14 with its middle under the
// floor, while the doll's own shield was in component 26), so the search and every shot check this.
static int equip_on_doll(uint64_t actor, double centre[3], double half[3]) {
    return equip_box(actor, 0, centre, half) && centre[1] > 0.15 && centre[1] < 2.0 && hypot(centre[0], centre[2]) < 1.0;
}

// ---- The armour piece the doll has on in a slot
//
// The doll's EquipmentUser component (doll -> [+0x228] -> [+0x230]) links the actors it put on: ActorLinks 0x18 bytes
// apart from +0x20 (handle at +8, id at +0x10). A piece is told by its model's name (Armor_005_Head), so the link's
// place is looked up, not written down here; the search starts where it was found last.
#define EU_LINKS 0x20
#define EU_LINK_STRIDE 0x18
#define EU_LINK_COUNT 20

static struct {
    uint64_t actor;            // the piece measured, 0 none
    int part, link[ARMOR_PARTS];
    uint64_t ns;               // when
    double centre[3], half[3];
} P;

static uint64_t armor_actor(uint64_t doll, int part) {
    static const char *const suffix[ARMOR_PARTS] = {"_Head", "_Upper", "_Lower"};
    uint64_t eu = read_ptr(read_ptr(doll + 0x228) + 0x230);
    if (!is_ptr(eu)) return 0;
    for (int k = 0; k < EU_LINK_COUNT; k++) {
        int i = (P.link[part] + k) % EU_LINK_COUNT;
        uint64_t a = pouch_actor(eu + EU_LINKS + (uint64_t)EU_LINK_STRIDE * (uint32_t)i - 8);
        char name[64];
        if (!is_ptr(a) || a == doll || !model_name(a, name, sizeof name)) continue;
        size_t n = strlen(name), m = strlen(suffix[part]);
        if (n <= m || strcmp(name + n - m, suffix[part])) continue;
        if (a != P.actor || part != P.part) rt_log("inv_cam: framing %s (link %d)", name, i);
        P.link[part] = i;
        return a;
    }
    return 0;
}

// Its middle and size, measured four times a second and kept while they stay within BOX_STILL, so that Link's breathing
// does not move the camera. near: the shot's bones, which a piece on the doll is close to.
#define BOX_NS 250000000ull
#define BOX_STILL 0.04
#define BOX_NEAR 0.6
static int armor_box(uint64_t doll, int part, const double near[3], double centre[3], double half[3]) {
    uint64_t now = plat_now_ns();
    if (part != P.part || now - P.ns >= BOX_NS) {
        double c[3], h[3];
        uint64_t a = armor_actor(doll, part);
        if (!a || !equip_box(a, 1, c, h) || hypot(hypot(c[0] - near[0], c[1] - near[1]), c[2] - near[2]) > BOX_NEAR) {
            P.actor = 0, P.part = part, P.ns = now;
            return 0;
        }
        int moved = a != P.actor || part != P.part;
        for (int k = 0; k < 3; k++) moved |= fabs(c[k] - P.centre[k]) > BOX_STILL || fabs(h[k] - P.half[k]) > BOX_STILL;
        if (moved) memcpy(P.centre, c, sizeof c), memcpy(P.half, h, sizeof h);
        P.actor = a, P.part = part, P.ns = now;
    }
    if (!P.actor) return 0;
    memcpy(centre, P.centre, sizeof P.centre), memcpy(half, P.half, sizeof P.half);
    return 1;
}

static int enabled(void) { return cfg_bool("TOTK_INV_CAM") != 0; }

#define ITEM_FRAME 9.5       // distance per metre of the piece's half size: r = 20% of the shot's height (0.54 * dist)
// The inventory draws its look-at point at about 80% of the screen's width and 45% of its height, with the item's
// panel from 66% of the height down on the right and the screen's edge 20% of the width away: a piece centred there
// is cut by both. Item shots move the look-at point right of and below the piece's middle by these fractions of the
// distance, which puts the piece at about 70% of the width and 38% of the height (16:9).
#define ITEM_SHIFT_X 0.096   // 10% of the width: 0.54 * dist * 16/9 * 0.10
#define ITEM_SHIFT_Y 0.038   // 7% of the height: 0.54 * dist * 0.07
#define LOOK_MIN_DIST 0.45     // Look mode: the nearest
#define LOOK_MAX_DIST 7.5      // and the furthest; the game draws nothing past 10 m
#define ITEM_MIN_DIST 1.2    // no closer, for small pieces (a hat, a dagger)
#define ARMOR_FRAME 6.5      // an armour piece takes more of the shot: r = 28% of its height
#define ARMOR_MIN_DIST 1.5
#define ARMOR_MAX_DIST 4.2

// The look-at target and orbit of the current shot. 0 when its bones are not readable (the game's shot is used).
static int shot_target(const Shot *s, uint64_t actor, double at[3], double *dist, double *yaw, double *pitch) {
    *dist = s->dist;
    *yaw = VANILLA_YAW + s->yaw_deg * M_PI / 180.0;
    *pitch = VANILLA_PITCH + s->pitch_deg * M_PI / 180.0;
    memcpy(at, VANILLA_AT, sizeof VANILLA_AT);
    if (s->item >= 0) {
        double half[3];
        EquipPath *p = &E.path[s->item];
        if (!actor || E.doll != actor || p->comp < 0 || !equip_on_doll(equip_slot_actor(actor, p), at, half)) {
            // A path that stays off the doll for EQ_OFF_FRAMES is dropped and looked for again (equip_find); a short
            // miss is a tab change making new actors.
            if (actor && E.doll == actor && p->comp >= 0 && ++E.off_frames[s->item] > EQ_OFF_FRAMES) {
                rt_log("inv_cam: equipment %d at component %d is not on the doll, searching again", s->item, p->comp);
                p->comp = -1;
                E.off_frames[s->item] = 0;
            }
            return shot_target(&SHOTS[SHOT_OVERVIEW], 0, at, dist, yaw, pitch);   // not on the doll
        }
        E.off_frames[s->item] = 0;
        // Frame the piece by its height, or most of its width.
        double r = fmax(half[1], 0.7 * fmax(half[0], half[2]));
        *dist = fmin(s->dist, fmax(ITEM_MIN_DIST, ITEM_FRAME * r));
        // The camera's right is (cos yaw, 0, -sin yaw): it looks along -(sin yaw, 0, cos yaw) (camera_step).
        double aside = S.aside * *dist;
        at[0] += ITEM_SHIFT_X * aside * cos(*yaw);
        at[2] -= ITEM_SHIFT_X * aside * sin(*yaw);
        at[1] -= ITEM_SHIFT_Y * aside;
        return 1;
    }
    if (!s->bone_a) return 1;
    float pos[N_BONES][3];
    int found[N_BONES];
    if (!actor || !skel_bones(actor, BONES, N_BONES, &S.skel, pos, found)) return 0;
    int a = -1, b = -1;
    for (int i = 0; i < N_BONES; i++) {
        if (!strcmp(BONES[i], s->bone_a)) a = i;
        if (s->bone_b && !strcmp(BONES[i], s->bone_b)) b = i;
    }
    if (a < 0 || !found[a]) return 0;
    for (int k = 0; k < 3; k++) at[k] = pos[a][k];
    if (b >= 0 && found[b])
        for (int k = 0; k < 3; k++) at[k] = 0.5 * (at[k] + pos[b][k]);
    int part = s == &SHOTS[SHOT_HEAD] ? ARMOR_HEAD : s == &SHOTS[SHOT_UPPER] ? ARMOR_UPPER : s == &SHOTS[SHOT_LEGS] ? ARMOR_LOWER : -1;
    double centre[3], half[3];
    if (part >= 0 && armor_box(actor, part, at, centre, half)) {
        // The height and distance follow the piece; sideways the camera stays on Link's axis, so a long sleeve or a cape
        // to one side does not push him out of the picture.
        *dist = fmin(ARMOR_MAX_DIST, fmax(ARMOR_MIN_DIST, ARMOR_FRAME * fmax(half[1], 0.6 * half[0])));
        at[1] = centre[1] - ITEM_SHIFT_Y * S.aside * *dist;
    } else {
        at[1] += s->dy;
    }
    if (part >= 0) *dist /= C.zoom[part], at[1] += C.height[part];
    return 1;
}



static void log_once(uint64_t g, uint64_t p, uint64_t actor, uint64_t cam) {
    if (S.logged) return;
    S.logged = 1;
    float pos[N_BONES][3];
    int found[N_BONES];
    int n = actor ? skel_bones(actor, BONES, N_BONES, &S.skel, pos, found) : 0;
    float apos[3] = {0};
    if (actor) read_guest(actor + 0x2b4, apos, sizeof apos);
    rt_log("inv_cam: G=%#llx P=%#llx actor=%#llx cam=%#llx actor pos (%.3f %.3f %.3f), %d of %d bones",
           (unsigned long long)g, (unsigned long long)p, (unsigned long long)actor, (unsigned long long)cam, apos[0],
           apos[1], apos[2], n, N_BONES);
    for (int i = 0; i < N_BONES; i++)
        if (n && found[i]) rt_log("inv_cam:   %-8s (%.3f %.3f %.3f)", BONES[i], pos[i][0], pos[i][1], pos[i][2]);
}

static void write_camera(uint64_t cam, const double at[3], const double eye[3]) {
    if (!mem_guest_readable(cam + CAM_EYE_F, CAM_AT_D + 24 - CAM_EYE_F)) return;
    float ef[3] = {(float)eye[0], (float)eye[1], (float)eye[2]};
    float af[3] = {(float)at[0], (float)at[1], (float)at[2]};
    memcpy((void *)(uintptr_t)(cam + CAM_EYE_F), ef, sizeof ef);
    memcpy((void *)(uintptr_t)(cam + CAM_AT_F), af, sizeof af);
    memcpy((void *)(uintptr_t)(cam + CAM_EYE_D), eye, 3 * sizeof(double));
    memcpy((void *)(uintptr_t)(cam + CAM_AT_D), at, 3 * sizeof(double));
}

// Test setting inv_cam_demo = <ms> (docs/settings.md, "Automated tests and test hooks"): once per opening of the
// inventory, start each shot <ms> apart, one round, with a screenshot (runtime/screenshot.c, screenshots/ beside
// totk.exe) 15% into each transition and one at 90%, when it has settled. Lets a scripted run prove the shots and the
// glide without timed presses, which stop while the paused inventory holds the world clock. Returns 1 while the round
// runs.
static int demo(uint64_t now) {
    read_settings();
    int ms = C.demo_ms;
    if (!ms) return 0;
    uint64_t t = (now - S.open_ns) / 1000000u;
    uint64_t round = (uint64_t)ms * (N_SHOTS + 1);
    if (t < (uint64_t)ms || t >= round) return 0;
    int k = (int)(t / (uint64_t)ms);   // 1..N_SHOTS: shot k % N_SHOTS
    int want = k % N_SHOTS;
    if (S.shot != want) {
        S.shot = want;
        rt_log("inv_cam: demo shot %s", SHOTS[S.shot].name);
    }
    double frac = (double)(t % (uint64_t)ms) / ms;
    int due = 2 * (k - 1) + (frac >= 0.15) + (frac >= 0.9);
    if (S.demo_shots < due) {
        S.demo_shots = due;
        screenshot_request();
        rt_log("inv_cam: demo screenshot %d (%s, %s)", due, SHOTS[S.shot].name, frac >= 0.9 ? "settled" : "moving");
    }
    return 1;
}

static void camera_step(uint64_t cam) {
    uint64_t now = plat_now_ns();
    double dt = S.last_ns ? (double)(now - S.last_ns) * 1e-9 : 0.0;
    int reopened = !S.last_ns || dt > 0.5;
    S.last_ns = now;
    if (reopened) {
        snap_vanilla();
        S.shot = 0;
        S.logged = 0;
        S.aimed = -1;
        inv_look_close();
        S.category = -2;
        S.hover_key = -1;
        S.item_shot = 0;
        S.held_off = 0;
        S.open_ns = now;
        S.demo_shots = 0;
        dt = 0.0;
    }
    uint64_t g = g_object();
    uint64_t p = is_ptr(g) ? read_ptr(g + G_POUCH_PLAYER) : 0;
    uint64_t actor = is_ptr(p) ? pouch_actor(p) : 0;
    log_once(g, p, actor, cam);
    if (is_ptr(p)) {
        int32_t cat = -1;
        read_guest(p + P_CATEGORY, &cat, 4);
        if (cat != S.category) {
            S.category = cat;
            rt_log("inv_cam: category %d", cat);
        }
    }

    if (!demo(now) && is_ptr(g)) hover(g, now);   // the demo owns the shot while it runs

    if (is_ptr(actor)) equip_find(actor, now);
    InvLookView look;
    inv_look_view(&look);
    const int looking = inv_look_open();
    S.aside = looking ? 0 : exp2(-look.zoom);
    double at[3], dist, yaw, pitch;
    if (!shot_target(&SHOTS[S.shot], actor, at, &dist, &yaw, &pitch))
        shot_target(&SHOTS[0], 0, at, &dist, &yaw, &pitch);
    if (S.shot != S.aimed) {
        S.aimed = S.shot;
        rt_log("inv_cam: aim %s at (%.3f %.3f %.3f), distance %.2f", SHOTS[S.shot].name, at[0], at[1], at[2], dist);
    }
    double t = transition_s(), glide = t;
    if (dt > 0.1) dt = 0.1;   // a hitch must not throw the spring past its target
    // The player's own view goes on top of the shot, and follows the stick or the mouse without a long glide.
    if (looking) t = fmin(t, 0.18);
    dist = fmin(fmax(dist * exp2(-look.zoom), LOOK_MIN_DIST), LOOK_MAX_DIST);
    yaw += look.yaw;
    pitch = fmin(pitch + look.pitch, 85 * M_PI / 180);
    for (int k = 0; k < 3; k++) at[k] += look.pan[k];
    spring(&S.middle, looking, dt, glide);
    for (int k = 0; k < 3; k++) spring(&S.at[k], at[k], dt, t);
    spring(&S.dist, dist, dt, t);
    spring(&S.yaw, yaw, dt, t);
    spring(&S.pitch, pitch, dt, t);

    double a[3] = {S.at[0].x, S.at[1].x, S.at[2].x};
    double cp = cos(S.pitch.x);
    double eye[3] = {a[0] + S.dist.x * sin(S.yaw.x) * cp, a[1] + S.dist.x * sin(S.pitch.x),
                     a[2] + S.dist.x * cos(S.yaw.x) * cp};
    write_camera(cam, a, eye);
    inv_look_camera(S.yaw.x, S.dist.x, S.item_shot);
}

int inv_cam_available(void) {
    return (rt_game_version == 121 || rt_game_version == 143) && rt_patch_set("inv_cam") >= 0;
}

void inv_cam_live(void) {
    static int set = -2;
    if (set == -2) set = rt_patch_set("inv_cam");
    if (set < 0) return;
    int want = enabled() || cfg_bool("TOTK_ARMOR_BROWSER") || cfg_bool("TOTK_ARMOR_PREVIEW");
    if (rt_patch_enabled(set) != want) rt_patch_switch(set, want);
}


// ---- The hovered armour piece's slot
//
// The armour tab shows the armour pouch of GameData in its own order (the game's pouch sort writes the array in the
// order the inventory shows it, as runtime/m1_wear.c relies on for the quick-select strip), so the cursor's slot is
// the element's index. The pouch handles sit in a table of 16-byte handles in the GameData singleton (12 kinds: 0
// weapon, 1 bow, 2 arrow, 3 shield, 4 armour, ...; byte +0xc of a handle is set when it is valid; two copies 0xc0
// bytes apart, [+0x188] picks one), the same table site A of m1_wear.c takes the weapon, bow and shield handles from.
// The element getter turns (pouch, array 0x4290322e, index) into an element handle and the string getter reads the
// element's actor name (field 0x25efa387), such as "Armor_003_Head". The calls run on the camera hook's thread, the
// game thread in the middle of the UI update, on a scratch frame below its sp, and every register is put back.
static const struct ArmorGame {
    uint64_t gmd_slot, table_slot, element, get_string;
} ARMOR_V121 = {0x462e3d8, 0x4630020, 0x942fe8, 0x935be0},
  ARMOR_V143 = {0x395dff0, 0x39601e8, 0x282ed8, 0x6e76d0};
#define POUCH_ARMOR 4
#define POUCH_ITEMS 0x4290322eu
#define ITEM_NAME 0x25efa387u

// The actor name of the armour piece in the pouch slot `index`; 0 when the slot has no readable piece.
static int armor_name(Cpu *c, int32_t index, char name[ARMOR_ACTOR]) {
    const struct ArmorGame *g = RT_V143 ? &ARMOR_V143 : &ARMOR_V121;
    uint64_t gmd = read_ptr(read_ptr(MOD_MAIN_BASE + g->gmd_slot)), gd = read_ptr(read_ptr(MOD_MAIN_BASE + g->table_slot));
    uint32_t copy = 0;
    uint8_t valid = 0;
    if (!is_ptr(gmd) || !is_ptr(gd) || !read_guest(gd + 0x188, &copy, 4)) return 0;
    uint64_t pouch = gd + 8 + (copy < 2 ? copy * 0xc0ull : 0) + 16ull * POUCH_ARMOR;
    if (!read_guest(pouch + 0xc, &valid, 1) || !valid) return 0;
    Cpu keep = *c;
    uint64_t sp = (c->sp - 0x400) & ~15ull, handle = sp + 0x100, out = sp + 0x140;
    c->sp = sp;
    memset((void *)(uintptr_t)handle, 0, 0x10);
    *(volatile uint64_t *)(uintptr_t)out = 0;
    uint64_t str = 0;
    if ((rt_call(c, MOD_MAIN_BASE + g->element, 5, gmd, handle, pouch, (uint64_t)POUCH_ITEMS, (uint64_t)(uint32_t)index) & 1) &&
        (rt_call(c, MOD_MAIN_BASE + g->get_string, 4, gmd, out, handle, (uint64_t)ITEM_NAME) & 1))
        str = *(volatile uint64_t *)(uintptr_t)out;
    *c = keep;
    memset(name, 0, ARMOR_ACTOR);
    return is_ptr(str) && read_guest(str, name, ARMOR_ACTOR - 1) && name[0];
}

static int name_part(const char *name) {
    size_t n = strlen(name);
    return n > 5 && !strcmp(name + n - 5, "_Head")    ? ARMOR_HEAD
           : n > 6 && !strcmp(name + n - 6, "_Upper") ? ARMOR_UPPER
           : n > 6 && !strcmp(name + n - 6, "_Lower") ? ARMOR_LOWER
                                                      : -1;
}

// Before the camera step: the armour piece under the cursor, looked up when the cursor comes to a slot and twice a
// second while it stays (sorting the pouch puts another piece under it). The preview hears about it every frame: that is
// how it knows the inventory is still open.
static void armor_hover(Cpu *c) {
    uint64_t g = g_object(), now = plat_now_ns();
    int32_t tab = -1, cursor = -1;
    if (!is_ptr(g) || !read_guest(g + G_TAB, &tab, 4) || !read_guest(g + G_CURSOR, &cursor, 4)) return;
    if (tab != TAB_ARMOR || cursor < 0) {
        S.armor_cursor = -1;
        S.armor_part = -1;
    } else if (cursor != S.armor_cursor || now - S.armor_ns >= 500000000ull) {
        char name[ARMOR_ACTOR];
        S.armor_part = armor_name(c, cursor, name) ? name_part(name) : -1;
        if (S.armor_part < 0) name[0] = 0;
        if (cursor != S.armor_cursor || strcmp(name, S.armor_name))
            rt_log("inv_cam: armour slot %d is %s", cursor, name[0] ? name : "not readable");
        S.armor_cursor = cursor, S.armor_ns = now;
        memcpy(S.armor_name, name, sizeof name);
    }
    if (cfg_bool("TOTK_ARMOR_PREVIEW")) armor_preview_hover(inv_doll(), S.armor_part, S.armor_name, S.armor_cursor);
}

// The inventory camera stops ticking when the pouch closes. Expire the tab even
// when the game leaves its last tab and cursor in memory.
static _Atomic uint64_t armor_at, cam_at;   // cam_at: the same for the camera, on every tab
static _Atomic int rows_open, row_action;

static int armor_tab_up(void) {
    uint64_t at = atomic_load(&armor_at);
    return at && plat_now_ns() - at < 250000000ull;
}
int inv_armor_tab(void) { return armor_tab_up() && cfg_bool("TOTK_ARMOR_BROWSER"); }

int inv_armor_rows(void) { return atomic_load(&rows_open) && inv_armor_tab(); }
int inv_armor_pins(void) { return armor_tab_up() && cfg_bool("TOTK_ARMOR_PREVIEW") && !inv_armor_rows(); }
int inv_armor_action(void) { return atomic_exchange(&row_action, 0); }

// The input poll owns edits. The renderer takes one snapshot per frame.
static PlatMutex search_lock = PLAT_MUTEX_INIT;
static char search[64];
static int editing;

int inv_armor_query(char out[64]) {
    plat_mutex_lock(&search_lock);
    memcpy(out, search, sizeof search);
    int active = editing;
    plat_mutex_unlock(&search_lock);
    return active;
}

void inv_armor_keys(uint8_t *down) {
    static uint8_t last[KEY_COUNT], consumed[KEY_COUNT];
    int open = inv_armor_rows();
    if (open) plat_mutex_lock(&search_lock);
    int begin = open && (down[KEY_LCTRL] || down[KEY_RCTRL]) && down[KEY_F] && !last[KEY_F];
    if (begin) editing = 1;
    for (int k = 1; k < KEY_COUNT; k++) {
        int fresh = down[k] && !last[k];
        last[k] = down[k];
        if (!down[k]) consumed[k] = 0;
        if (open && editing && down[k]) {
            consumed[k] = 1;
            if (fresh && !begin) {
                size_t n = strlen(search);
                if (k == KEY_ENTER) editing = 0;
                else if (k == KEY_BACKSPACE && n) search[n-1] = 0;
                else if (k == KEY_DELETE) search[0] = 0;
                else if (n+1 < sizeof search) {
                    char c = k >= KEY_A && k <= KEY_Z ? 'a'+k-KEY_A :
                             k >= KEY_0 && k <= KEY_9 ? '0'+k-KEY_0 : k == KEY_SPACE ? ' ' : 0;
                    if (c) search[n] = c, search[n+1] = 0;
                }
            }
        }
        if (consumed[k]) down[k] = 0;
    }
    if (open) plat_mutex_unlock(&search_lock);
}

static void reset_search(void) {
    plat_mutex_lock(&search_lock);
    search[0] = 0;
    editing = 0;
    plat_mutex_unlock(&search_lock);
}

// ZL in the armour grid pins the piece under the cursor or lets it go; held for PIN_HOLD_NS it lets all go. ZR
// equips the pinned pieces when it is let go; held as long, with the armour sets on, it saves them as a set instead. A
// press that starts here stays away from the game until it ends.
#define PIN_HOLD_NS 600000000ull
static void pin_input(uint64_t *buttons, uint64_t press) {
    static uint64_t since, zr_since;   // when the press began; 1: its hold was used
    const uint64_t zl = 1ull << B_ZL, zr = 1ull << B_ZR;
    int here;
    if (!(*buttons & zr)) {
        if (zr_since > 1 && inv_armor_pins()) armor_preview_equip();
        zr_since = 0;
    } else if ((press & zr) && inv_armor_pins() && armor_preview_pins(&here)) {
        zr_since = plat_now_ns();
    } else if (zr_since > 1 && plat_now_ns() - zr_since > PIN_HOLD_NS && cfg_bool("TOTK_ARMOR_SETS")) {
        zr_since = 1;
        armor_sets_pins_save();
    }
    if (zr_since) *buttons &= ~zr;
    if (!(*buttons & zl)) {
        since = 0;
        return;
    }
    if ((press & zl) && inv_armor_pins()) {
        since = plat_now_ns();
        armor_preview_pin();
    } else if (since && since != 1 && plat_now_ns() - since > PIN_HOLD_NS) {
        since = 1;   // once per hold
        armor_preview_unpin();
    }
    if (since) *buttons &= ~zl;
}

// ---- Look mode's empty picture
//
// Everything beside the item list, the strip with the key guide and the yellow frame lose their "shown" bit, which hides
// all that hangs below them. The list itself cannot go that way, nor by its alpha: the game moves its cursor only through
// a list that is shown. So the list moves far out of the picture. The panes stay with the game after the inventory
// closes, so all of it has to be undone: from the camera hook while the inventory is up, or from the input poll once the
// hook has stopped.
enum { SCR_LAYOUT = 0x28, LYT_ROOT = 0x18, PANE_CHILDREN = 0x20, PANE_LINK = 8, PANE_X = 0x30, PANE_FLAGS = 0x58, PANE_NAME = 0xb0,
       PANE_SHOWN = 1, PANE_CHANGED = 0x10 };   // PANE_CHANGED: the matrix is computed anew
#define PANE_AWAY (-9000.0f)
static const struct { const char *layout, *pane; int away; } LOOK_PANES[] = {
    {"Pouch_00", "Pa_SlideList_00", 1}, {"Pouch_00", "N_InOutSystem_00", 0}, {"PauseMenuOverlay_00", NULL, 0}, {"BoxCursor_00", NULL, 0}};
#define N_LOOK ((int)(sizeof LOOK_PANES / sizeof LOOK_PANES[0]))
static PlatMutex panes_lock = PLAT_MUTEX_INIT;
static struct { uint64_t screen, root, pane; float x; } panes[N_LOOK];   // x: the list's own place
static atomic_int panes_hidden;

static uint64_t root_of(uint64_t screen) { return screen ? read_ptr(read_ptr(screen + SCR_LAYOUT) + LYT_ROOT) : 0; }

static int pane_is(uint64_t pane, const char *want) {
    char name[24] = "";
    return is_ptr(pane) && read_guest(pane + PANE_NAME, name, sizeof name - 1) && !strcmp(name, want);
}

// The pane right below the root with that name, the root itself for NULL.
static uint64_t pane_under(uint64_t root, const char *name) {
    if (!name || !is_ptr(root)) return root;
    uint64_t head = root + PANE_CHILDREN, link = read_ptr(head + 8);
    for (int i = 0; i < 64 && is_ptr(link) && link != head; i++, link = read_ptr(link + 8))
        if (pane_is(link - PANE_LINK, name)) return link - PANE_LINK;
    return 0;
}

static void show_pane(int i, int on) {
    const uint64_t pane = panes[i].pane;
    if (!pane_is(pane, LOOK_PANES[i].pane ? LOOK_PANES[i].pane : "RootPane")) return;
    _Atomic uint8_t *flags = (_Atomic uint8_t *)(uintptr_t)(pane + PANE_FLAGS);
    if (LOOK_PANES[i].away) {
        float *x = (float *)(uintptr_t)(pane + PANE_X);
        if ((*x == PANE_AWAY) != on) return;   // there already
        if (!on) panes[i].x = *x;
        *x = on ? panes[i].x : PANE_AWAY;
        atomic_fetch_or(flags, PANE_CHANGED);
    } else if (on) atomic_fetch_or(flags, PANE_SHOWN);
    else atomic_fetch_and(flags, (uint8_t)~PANE_SHOWN);
}

static void look_panes(int hide) {
    if (!hide && !atomic_load(&panes_hidden)) return;
    plat_mutex_lock(&panes_lock);
    for (int i = 0; i < N_LOOK; i++) {
        if (hide && !atomic_load(&panes_hidden)) {
            panes[i].screen = menu_ui_screen(LOOK_PANES[i].layout);
            panes[i].root = root_of(panes[i].screen);
            panes[i].pane = pane_under(panes[i].root, LOOK_PANES[i].pane);
            if (!panes[i].pane) rt_log("inv_look: %s is not there to hide", LOOK_PANES[i].pane ? LOOK_PANES[i].pane : LOOK_PANES[i].layout);
        }
        if (panes[i].pane && root_of(panes[i].screen) == panes[i].root) show_pane(i, !hide);
    }
    atomic_store(&panes_hidden, hide);
    plat_mutex_unlock(&panes_lock);
}

// Called under the input lock. Eat the closing button until release so it cannot
// also close the inventory or confirm the item under the original cursor.
void inv_armor_input(uint64_t *buttons, int32_t stick[2], int32_t right[2]) {
    static uint64_t previous, held;
    uint64_t cam = atomic_load(&cam_at);
    int up = cam && plat_now_ns() - cam < 500000000ull;   // a piece that loads slowly holds the camera up, too
    if (!up) look_panes(0);
    if (inv_look_input(buttons, stick, right, up && !inv_armor_rows())) {
        previous = ~0ull;   // what is held when Look mode ends is no new press here
        return;
    }
    uint64_t raw = *buttons;
    if (stick[1] > 16000) raw |= 1ull << B_UP;
    if (stick[1] < -16000) raw |= 1ull << B_DOWN;
    uint64_t press = raw & ~previous;
    previous = raw;
    held &= raw;
    *buttons &= ~held;
    pin_input(buttons, press);
    int tab = inv_armor_tab(), open = atomic_load(&rows_open);
    if (!tab || (press & ((1ull << B_L) | (1ull << B_R) | (1ull << B_PLUS) | (1ull << B_MINUS)))) {
        if (open) reset_search();
        atomic_store(&rows_open, 0);
        atomic_store(&row_action, 0);
        return;
    }
    if ((press & (1ull << B_STICK_R)) || (open && (press & (1ull << B_B)))) {
        held |= raw & ((1ull << B_STICK_R) | (1ull << B_B) | (1ull << B_A));
        *buttons &= ~held;
        atomic_store(&row_action, 0);
        reset_search();
        atomic_store(&rows_open, !open);
        if (!open) armor_sets_refresh();
        rt_log("armor rows: %s", open ? "closed" : "opened");
        return;
    }
    if (!open) return;
    if (press & (1ull << B_ZL)) atomic_store(&row_action, -3);
    else if (press & (1ull << B_ZR)) atomic_store(&row_action, 3);
    else if (press & (1ull << B_Y)) reset_search();
    else if (press & (1ull << B_UP)) atomic_store(&row_action, -1);
    else if (press & (1ull << B_DOWN)) atomic_store(&row_action, 1);
    else if (press & (1ull << B_LEFT)) atomic_store(&row_action, -7);
    else if (press & (1ull << B_RIGHT)) atomic_store(&row_action, 7);
    else if (press & (1ull << B_A)) atomic_store(&row_action, 2);
    stick[0] = stick[1] = 0;
    *buttons = 0;
}

#ifdef RT_PATCH_PAGE
#define HOST_INV_CAM (RT_PATCH_PAGE + 0xd00)
#define HOST_INV_PROJ (RT_PATCH_PAGE + 0xd10)

// S1: ldr x8, [x19]
static void inv_cam_hook(Cpu *c) {
    uint64_t cam = c->x[19];
    c->x[8] = read_ptr(cam);
    if (cfg_bool("TOTK_ARMOR_BROWSER") || cfg_bool("TOTK_ARMOR_PREVIEW")) {
        uint64_t g = g_object();
        int32_t tab, cursor;
        int active = is_ptr(g) && read_guest(g + G_TAB, &tab, 4) && tab == TAB_ARMOR &&
                     read_guest(g + G_CURSOR, &cursor, 4) && cursor >= 0;
        if (active && !armor_tab_up() && cfg_bool("TOTK_ARMOR_BROWSER")) armor_sets_refresh();
        atomic_store(&armor_at, active ? plat_now_ns() : 0);
    }
    if (enabled() || cfg_bool("TOTK_ARMOR_PREVIEW")) armor_hover(c);
    if (enabled()) {
        camera_step(cam);
        look_panes(inv_look_open());
        atomic_store(&cam_at, plat_now_ns());
    }
}

// S2: stur x8, [x19, #0xb4]. Just before it the game stores near 1.0 / far 10.0 at +0x98 and marks the projection
// dirty (+8), every frame. A near plane of 1 m cuts away every part of Link closer than 1 m to the lens, so the close
// shots showed only what lies behind (the hat brim, the back shield); the feature lowers it to 5 cm.
#define PROJ_NEAR 0x98
#define INV_CAM_NEAR 0.05f
static void inv_proj_hook(Cpu *c) {
    uint64_t proj = c->x[19];
    if (!mem_guest_readable(proj + 0xb4, 8)) return;
    memcpy((void *)(uintptr_t)(proj + 0xb4), &c->x[8], 8);
    if (enabled()) {
        float aside[2];   // the screen offset that puts Link beside the panels
        memcpy(aside, &c->x[8], sizeof aside);
        aside[0] *= (float)(1 - S.middle.x), aside[1] *= (float)(1 - S.middle.x);
        memcpy((void *)(uintptr_t)(proj + 0xb4), aside, sizeof aside);
        float near = INV_CAM_NEAR;
        memcpy((void *)(uintptr_t)(proj + PROJ_NEAR), &near, 4);
    }
}

__attribute__((constructor)) static void inv_cam_register(void) {
    rt_register_host(HOST_INV_CAM, inv_cam_hook);
    rt_register_host(HOST_INV_PROJ, inv_proj_hook);
}
#endif
