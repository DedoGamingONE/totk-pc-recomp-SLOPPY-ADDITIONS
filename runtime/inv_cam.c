// Inventory camera (notes: BETTER-INVENTORY-PLAN.md, better-inventory-anchors.md): camera shots on the bones of the
// inventory's own Link (the PouchPlayer actor), blended with a critically damped spring.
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
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "host.h"
#include "input.h"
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

// The shots. focus: up to two bones (midpoint),
// none = the game's look-at point. dist in metres at the game's 30-degree field of view (a shot shows 0.54 * dist
// metres of height); yaw/pitch are added to the game's own direction. Negative yaw swings the camera to Link's right
// (screen left): the shield on his left side blocks close shots taken from that side.
typedef struct {
    const char *name;
    const char *bone_a, *bone_b;
    double dy, dist, yaw_deg, pitch_deg;
} Shot;
static const Shot SHOTS[] = {
    {"overview", NULL, NULL, 0.0, VANILLA_DIST, 0, 0},
    {"head", "Head", NULL, 0.04, 1.7, -14, 4},
    {"upper body", "Spine_2", NULL, 0.0, 2.6, -12, 3},
    {"legs", "Leg_2_L", "Leg_2_R", 0.05, 3.0, -6, 2},
    {"right hand", "Weapon_R", NULL, 0.0, 3.0, -32, 5},
    {"back", "Pod_A", NULL, 0.0, 3.0, -160, 6},
    {"bow", "Weapon_L", NULL, 0.0, 2.6, 18, 4},       // the Bows tab puts the bow in Link's left hand
    {"shield", "Weapon_L", NULL, 0.0, 3.3, 22, 3},    // the Shields tab shows the shield on his left arm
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
    int l3_down;
    int category;
    int64_t hover_key;         // tab << 32 | cursor of the item under the cursor
    uint64_t hover_ns;         // when the cursor came to it
    int item_shot;             // the camera shows the hovered item's shot, not the overview
    int held_off;              // L3 turned the item's shot off for this item
    int logged;
    Spring at[3], dist, yaw, pitch;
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
static struct { unsigned seen; int auto_shot, hover_s, demo_ms; } C = {~0u, 0, 10, 0};
static void read_settings(void) {
    unsigned v = cfg_version();
    if (v == C.seen) return;
    C.seen = v;
    C.auto_shot = cfg_bool("TOTK_INV_CAM_AUTO") != 0;
    int h = cfg_int("TOTK_INV_CAM_HOVER_DELAY");
    C.hover_s = h < 0 ? 10 : h > 60 ? 60 : h;
    int d = cfg_int("TOTK_INV_CAM_DEMO");
    C.demo_ms = d < 0 ? 0 : d;
}

// The shot of the item under the cursor, by tab. Armour is the upper body for every piece: the inventory's UI object
// holds no name of the hovered piece (no "Armor_" string within two pointer steps of G), so its slot (head, body,
// legs) would need the armour pouch's element from GameData, as runtime/m1_wear.c reads the weapon pouch.
static int item_shot_for(int tab, int cursor) {
    if (cursor < 0) return SHOT_OVERVIEW;
    switch (tab) {
    case TAB_ARMOR: return SHOT_UPPER;
    case TAB_BOWS: return SHOT_BOW;
    case TAB_SHIELDS: return SHOT_SHIELD;
    case TAB_WEAPONS: return SHOT_RIGHT_HAND;
    default: return SHOT_OVERVIEW;
    }
}

// The hover rule: a new item under the cursor brings the overview back (or its own shot at once with
// inv_cam_auto); the item's shot follows on L3 or once it has been hovered inv_cam_hover_delay seconds (0: only L3).
// L3 on the item's shot goes back to the overview. R3 is taken: the game hides the item panel with it.
static void hover(uint64_t g, uint64_t now) {
    read_settings();
    int32_t tab = -1, cursor = -1;
    read_guest(g + G_TAB, &tab, 4), read_guest(g + G_CURSOR, &cursor, 4);
    int64_t key = (int64_t)tab << 32 | (uint32_t)cursor;
    if (key != S.hover_key) {
        S.hover_key = key, S.hover_ns = now, S.item_shot = C.auto_shot, S.held_off = 0;
    }
    int l3 = (input_buttons_last() >> 4) & 1;
    if (l3 && !S.l3_down) {
        S.item_shot = !S.item_shot;
        S.held_off = !S.item_shot;   // the delay must not bring it back while the cursor stays
        rt_log("inv_cam: L3, %s", S.item_shot ? "item shot" : "overview");
    }
    S.l3_down = l3;
    if (!S.item_shot && !S.held_off && C.hover_s && now - S.hover_ns >= (uint64_t)C.hover_s * 1000000000u) S.item_shot = 1;
    int want = S.item_shot ? item_shot_for(tab, cursor) : SHOT_OVERVIEW;
    if (want != S.shot) {
        S.shot = want;
        rt_log("inv_cam: shot %s (tab %d cursor %d)", SHOTS[want].name, tab, cursor);
    }
}

static void snap_vanilla(void) {
    for (int i = 0; i < 3; i++) S.at[i].x = VANILLA_AT[i], S.at[i].v = 0;
    S.dist.x = VANILLA_DIST, S.yaw.x = VANILLA_YAW, S.pitch.x = VANILLA_PITCH;
    S.dist.v = S.yaw.v = S.pitch.v = 0;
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

static int enabled(void) { return cfg_bool("TOTK_INV_CAM") != 0; }

// The look-at target and orbit of the current shot. 0 when its bones are not readable (the game's shot is used).
static int shot_target(const Shot *s, uint64_t actor, double at[3], double *dist, double *yaw, double *pitch) {
    *dist = s->dist;
    *yaw = VANILLA_YAW + s->yaw_deg * M_PI / 180.0;
    *pitch = VANILLA_PITCH + s->pitch_deg * M_PI / 180.0;
    memcpy(at, VANILLA_AT, sizeof VANILLA_AT);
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
    at[1] += s->dy;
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

    double at[3], dist, yaw, pitch;
    if (!shot_target(&SHOTS[S.shot], actor, at, &dist, &yaw, &pitch))
        shot_target(&SHOTS[0], 0, at, &dist, &yaw, &pitch);
    double t = transition_s();
    if (dt > 0.1) dt = 0.1;   // a hitch must not throw the spring past its target
    for (int k = 0; k < 3; k++) spring(&S.at[k], at[k], dt, t);
    spring(&S.dist, dist, dt, t);
    spring(&S.yaw, yaw, dt, t);
    spring(&S.pitch, pitch, dt, t);

    double a[3] = {S.at[0].x, S.at[1].x, S.at[2].x};
    double cp = cos(S.pitch.x);
    double eye[3] = {a[0] + S.dist.x * sin(S.yaw.x) * cp, a[1] + S.dist.x * sin(S.pitch.x),
                     a[2] + S.dist.x * cos(S.yaw.x) * cp};
    write_camera(cam, a, eye);
}

int inv_cam_available(void) {
    return (rt_game_version == 121 || rt_game_version == 143) && rt_patch_set("inv_cam") >= 0;
}

void inv_cam_live(void) {
    static int set = -2;
    if (set == -2) set = rt_patch_set("inv_cam");
    if (set < 0) return;
    int want = enabled();
    if (rt_patch_enabled(set) != want) rt_patch_switch(set, want);
}

#ifdef RT_PATCH_PAGE
#define HOST_INV_CAM (RT_PATCH_PAGE + 0xd00)
#define HOST_INV_PROJ (RT_PATCH_PAGE + 0xd10)

// S1: ldr x8, [x19]
static void inv_cam_hook(Cpu *c) {
    uint64_t cam = c->x[19];
    c->x[8] = read_ptr(cam);
    if (enabled()) camera_step(cam);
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
        float near = INV_CAM_NEAR;
        memcpy((void *)(uintptr_t)(proj + PROJ_NEAR), &near, 4);
    }
}

__attribute__((constructor)) static void inv_cam_register(void) {
    rt_register_host(HOST_INV_CAM, inv_cam_hook);
    rt_register_host(HOST_INV_PROJ, inv_proj_hook);
}
#endif
