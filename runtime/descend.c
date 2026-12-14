// The port's own Descend (notes: DESCEND-OWN-PLAN.md), milestones 1 and 2: see when Ascend aims, switch Ascend to aim
// down with a left-stick click, show "Descend" on the A prompt, and probe straight down from Link's feet for a way
// through the floor, shown by the game's own Ascend marker (green: usable, red: not). No travel yet: while Ascend aims
// down, A is held back from the game.
//
// The setting DESCEND_OWN (TOTK_DESCEND_OWN, off by default) switches the patch set `descend_own`
// (recomp/patches-v121.txt). It replaces the built-in Descend (the set `descend`, recomp/descend): both hook the same
// game code, so descend_init turns that set off while this one is on. 1.2.1 only for now.
//
// Ascend's search: the game's CeilingClipper::update (1.2.1 main+0x175C194, x0 the clipper, x1 a context whose +8 is
// the player actor) runs each frame while the player has Ascend out and searches the ceiling for a target; its byte +8
// is 1 while the player aims. Nothing calls it directly: it is entry 0x434E120 of a vtable in main's data. descend_init
// puts an observer's address there, so every call runs clipper_update, which runs the game's function, notes the time
// it last saw aiming and, while Ascend aims down, replaces the search's answer with the probe's (plan_at).
//
// The probe casts with the game's own raycast (main+0x858590) on Ascend's terrain layer: the floor under the feet, then
// down through the faces to where the ray is out of every solid again (the underside), then checks the space under it:
// headroom, a landing on the solid layer, not inside rock (most of 9 lines from there leave a face first), room for
// Link. Each refusal has a name in the log.
//
// The marker: the clipper's postCalc (main+0xE501DC) places it with a cast from Link up to the ceiling (the call at
// main+0xE50480). While the probe is fresh that cast is turned to run from just above Link's feet to under them, so the
// marker sits on the floor he stands on (marker_cast).
//
// The A prompt: the action prompt screen looks its text up by label, and "Ascend" is label "0028" of
// LayoutMsg/DoCommand_00. Two sites of that screen call here after the lookup (set descend_own): setupCommandArg
// (main+0x1AEEE28) with the found message at sp+8 (text pointer +0, UTF-16 length +8, message id +16) and the label
// pointer at [x29+0x18], and updateImpl_ (main+0x1AEF1C8), which checks each frame whether the message id changed, with
// the message at sp+0x10 and the label at [x29-0x20]. The screen redraws the text only when the id differs from the
// one it drew last (kept at screen +0x1F8), so while Descend aims the message gets our own text and an id of its own,
// DESCEND_ID, which no game message has. Each callback then runs the load the patch displaced.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "descend.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "utf16.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

uint64_t hostfn_register_observer(const char *name, GuestFn fn, uint64_t original);   // runtime/hostfn.c

#define AIM_FRESH_NS 100000000ull   // aiming counts as on while the clipper saw it this recently (100 ms)
#define AIM_RESET_NS 500000000ull   // after this long without aiming, the next Ascend aims up again (500 ms)
#define BUTTON_A (1ull << 0)        // libnx HidNpadButton_A
#define STICK_L (1ull << 4)         // libnx HidNpadButton_StickL
#define DESCEND_ID ((uint64_t)-3)   // the prompt message id while Descend aims (the built-in Descend's choice too)

// The 1.2.1 addresses (main offsets)
#define CLIPPER_UPDATE 0x175C194ull       // CeilingClipper::update(clipper, context): context + 8 is the player actor
#define CLIPPER_VTABLE_SLOT 0x434E120ull  // the vtable entry that holds it
#define RAYCAST 0x858590ull               // bool cast(from *, to *, query *, group *, layer, 0)
#define GROUP_OF 0x161E990ull             // the actor's 8-byte collision group, returned through x8
#define RAY_QUERY_VTABLE 0x462E150ull     // slots holding the query's and its filter's vtables (methods from +0x10)
#define RAY_FILTER_VTABLE 0x462DF20ull
#define MARKER_CAST_CALLEE 0xA76CD8ull    // what the marker's postCalc calls at main+0xE50480, query in x0

// The clipper (CeilingClipper): Ascend's search state
#define CLIPPER_AIMING 8      // byte: 1 while the player aims Ascend
#define CLIPPER_PENDING 24    // vec3: the target the search found; A commits it
#define CLIPPER_REASONS 124   // u16: why there is no target (0x40: none above)
#define CLIPPER_FLAGS 127     // byte: bit 0 the target is usable, 0xC the target is underground
#define ACTOR_POSITION 0x2B4  // vec3: the actor's feet

// The query the raycast fills (0x200 bytes): hit position +0x24, hit normal +0x30. The player's own ground probes
// (main+0x84FE80, main+0x850020) set it up the same way, with filter category 0x11.
#define Q_SIZE 0x200
#define Q_HIT 0x24
#define Q_NORMAL 0x30
#define Q_FACES 0x84          // 0 every face, 1 faces the ray enters through, 2 faces it leaves through
#define Q_FILTER 0x128
#define LAYER_TERRAIN 0x25    // what Ascend's own search casts against
#define LAYER_SOLID 0x20      // the solid world: terrain and objects

// The probe's distances (metres)
#define FLOOR_ABOVE 0.3f      // the floor cast starts this far above the feet ...
#define FLOOR_BELOW 1.5f      // ... and ends this far below them
#define SLAB_MIN 0.1f         // thinner than this is no floor to pass
#define SLAB_MAX 40.f         // deeper than this is too far to travel
#define TARGET_ABOVE 0.5f     // the travel target sits this far above the underside
#define HEADROOM 2.9f         // free height under the underside
#define LANDING_MIN 2.2f      // a landing closer than this under the underside is no room to stand
#define LANDING_MAX 200.f     // farther than this counts as no landing
#define ROCK_LINE 60.f        // the rock votes' line length
#define ROCK_VOTES 5          // this many of the 9 lines starting inside rock: the space below is rock
#define FIT_REACH 0.4f        // the body-fit lines' length
#define MAX_CROSSINGS 32

typedef struct { float x, y, z; } V3;
typedef struct { int hit; V3 pos, normal; } Hit;

// What the probe found, and why it refused when it did. Logged on change.
enum {
    V_OK, V_NO_FLOOR, V_INSIDE, V_NO_UNDERSIDE, V_THIN, V_DEEP, V_HEADROOM, V_NO_LANDING, V_LANDING_CLOSE,
    V_LANDING_FACE, V_ROCK, V_TIGHT, V_NO_CAST
};
static const char *const verdict_names[] = {
    "usable", "no floor under Link", "Link stands inside a shell", "no underside within reach", "floor too thin",
    "floor too deep", "no headroom under the floor", "no landing below", "landing too close under the floor",
    "landing seen from inside", "the space below is rock", "no room for Link below", "the raycast is unavailable"};
typedef struct { int verdict; float floor, underside; V3 target; } Plan;

static int g_on;                        // set up by descend_init
static uint64_t g_base;                 // main's base
static uint64_t g_aim_ns;               // last time the clipper reported aiming, 0 never
static int g_down;                      // Ascend aims down
static uint64_t g_up_since;             // input thread: when aiming stopped, for the reset
static uint16_t g_text[32];             // the prompt text, UTF-16
static uint32_t g_text_len;             // its length in UTF-16 units
static uint64_t g_marker_ns;            // when the probe last published the marker's cast
static uint32_t g_marker[9];            // the marker cast's start, end and miss point (float bits)
static int g_logged = -1;               // the verdict logged last

int descend_own_on(void) { return g_on; }
int descend_aiming_down(void) { return __atomic_load_n(&g_down, __ATOMIC_ACQUIRE); }

static int aiming(uint64_t now) {
    uint64_t t = __atomic_load_n(&g_aim_ns, __ATOMIC_ACQUIRE);
    return t && now - t < AIM_FRESH_NS;
}

static V3 v3(float x, float y, float z) { return (V3){x, y, z}; }
static V3 load_v3(uint64_t a) { V3 v; memcpy(&v, (const void *)(uintptr_t)a, sizeof v); return v; }
static void store_v3(uint64_t a, V3 v) { memcpy((void *)(uintptr_t)a, &v, sizeof v); }
static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, sizeof u); return u; }

// ---- the game's raycast, from host code on the game thread that runs the clipper
//
// The calls run on a scratch frame below the guest's sp: the query at +0, the two points at +0x200 / +0x210 and the
// group at +0x220. The caller keeps and restores the Cpu around a whole probe.
typedef struct { Cpu *c; uint64_t frame, group; } Caster;

static Hit cast(Caster *k, V3 from, V3 to, uint32_t faces, uint32_t layer) {
    uint64_t q = k->frame, a = q + 0x200, b = q + 0x210, g = q + 0x220;
    memset((void *)(uintptr_t)q, 0, Q_SIZE);
    ST64(q, LD64(g_base + RAY_QUERY_VTABLE) + 0x10);
    ST32(q + 0x3c, bits(-1.f));
    ST64(q + 0x60, q + Q_FILTER);
    ST32(q + Q_FACES, faces);
    ST32(q + 0x90, 1);
    ST32(q + 0x114, 1);
    ST64(q + Q_FILTER, LD64(g_base + RAY_FILTER_VTABLE) + 0x10);
    ST64(q + 0x130, 0x11);
    ST64(q + 0x138, 0xffffffffull);
    ST64(q + 0x140, ~0ull);
    ST64(q + 0x150, 1);
    store_v3(a, from);
    store_v3(b, to);
    ST64(g, k->group);
    k->c->sp = q;
    Hit h = {0};
    h.hit = (rt_call(k->c, g_base + RAYCAST, 6, a, b, q, g, (uint64_t)layer, (uint64_t)0) & 1) != 0;
    if (h.hit) {
        h.pos = load_v3(q + Q_HIT);
        h.normal = load_v3(q + Q_NORMAL);
    }
    return h;
}

// A hit face is one the ray leaves through when its normal points along the ray.
static int leaves(Hit h, V3 from, V3 to) {
    return (to.x - from.x) * h.normal.x + (to.y - from.y) * h.normal.y + (to.z - from.z) * h.normal.z > 0;
}

// Most of 9 lines from p (8 level directions and one down) meeting a face they leave through first: p is inside rock.
static int in_rock(Caster *k, V3 p) {
    int votes = 0;
    for (int i = 0; i < 9; i++) {
        float a = (float)i * 0.785398f;
        V3 to = i == 8 ? v3(p.x, p.y - ROCK_LINE, p.z) : v3(p.x + ROCK_LINE * cosf(a), p.y, p.z + ROCK_LINE * sinf(a));
        Hit h = cast(k, p, to, 0, LAYER_TERRAIN);
        votes += h.hit && leaves(h, p, to);
    }
    return votes >= ROCK_VOTES;
}

// Room for Link at p: 8 short level lines at three heights under p, on both layers.
static int room_at(Caster *k, V3 p) {
    static const float depth[3] = {0.6f, 1.3f, 2.0f};
    for (int d = 0; d < 3; d++)
        for (int i = 0; i < 8; i++) {
            float a = (float)i * 0.785398f;
            V3 from = v3(p.x, p.y - depth[d], p.z), to = v3(from.x + FIT_REACH * cosf(a), from.y, from.z + FIT_REACH * sinf(a));
            if (cast(k, from, to, 0, LAYER_TERRAIN).hit || cast(k, from, to, 0, LAYER_SOLID).hit) return 0;
        }
    return 1;
}

// Straight down from the feet: the floor, the slab under it and the open space under that.
static Plan plan_at(Caster *k, V3 feet) {
    Plan p = {V_OK, NAN, NAN, feet};
    V3 top = v3(feet.x, feet.y + FLOOR_ABOVE, feet.z), low = v3(feet.x, feet.y - FLOOR_BELOW, feet.z);
    Hit floor = cast(k, top, low, 0, LAYER_TERRAIN);
    if (!floor.hit) return p.verdict = V_NO_FLOOR, p;
    p.floor = floor.pos.y;
    // Standing on a face the ray leaves through: Link is inside a shell (a hollow model), not on top of it.
    if (leaves(floor, top, low)) return p.verdict = V_INSIDE, p;
    // Walk down through the faces: entering one goes a level deeper into solid, leaving one comes a level out. The
    // underside is where the walk is out of every solid again.
    float limit = p.floor - SLAB_MAX - HEADROOM;
    V3 at = v3(feet.x, p.floor - 0.02f, feet.z);
    int depth = 1;
    for (int n = 0; n < MAX_CROSSINGS && depth > 0; n++) {
        V3 to = v3(at.x, limit, at.z);
        Hit h = cast(k, at, to, 0, LAYER_TERRAIN);
        if (!h.hit) break;
        depth += leaves(h, at, to) ? -1 : 1;
        if (!depth) p.underside = h.pos.y;
        at.y = h.pos.y - 0.01f;
    }
    if (isnan(p.underside)) return p.verdict = V_NO_UNDERSIDE, p;
    float slab = p.floor - p.underside;
    if (slab < SLAB_MIN) return p.verdict = V_THIN, p;
    if (slab > SLAB_MAX) return p.verdict = V_DEEP, p;
    V3 under = v3(feet.x, p.underside - 0.02f, feet.z);
    if (cast(k, under, v3(under.x, p.underside - HEADROOM, under.z), 0, LAYER_TERRAIN).hit) return p.verdict = V_HEADROOM, p;
    V3 far = v3(under.x, p.underside - LANDING_MAX, under.z);
    Hit land = cast(k, under, far, 0, LAYER_SOLID);
    if (!land.hit) return p.verdict = V_NO_LANDING, p;
    if (p.underside - land.pos.y < LANDING_MIN) return p.verdict = V_LANDING_CLOSE, p;
    if (leaves(land, under, far)) return p.verdict = V_LANDING_FACE, p;
    if (in_rock(k, v3(feet.x, p.underside - 2.f, feet.z))) return p.verdict = V_ROCK, p;
    if (!room_at(k, v3(feet.x, p.underside, feet.z))) return p.verdict = V_TIGHT, p;
    p.target = v3(feet.x, fminf(p.underside + TARGET_ABOVE, p.floor - 0.1f), feet.z);
    return p;
}

// One probe at the actor's feet on a scratch frame, with every register put back after it.
static Plan probe(Cpu *c, uint64_t actor) {
    Plan p = {V_NO_CAST, NAN, NAN, {0}};
    if (!LD64(g_base + RAY_QUERY_VTABLE) || !LD64(g_base + RAY_FILTER_VTABLE)) return p;
    V3 feet = load_v3(actor + ACTOR_POSITION);
    p.target = feet;
    Cpu keep = *c;
    Caster k = {c, (c->sp - 0x800) & ~15ull, 0};
    c->sp = k.frame;
    c->x[8] = k.frame + 0x220;   // the group comes back through x8
    rt_call(c, g_base + GROUP_OF, 1, actor);
    k.group = LD64(k.frame + 0x220);
    p = plan_at(&k, feet);
    *c = keep;
    // The marker cast (marker_cast) runs from just above the feet down to the floor, so the marker sits under Link.
    const float m[9] = {feet.x, feet.y + FLOOR_ABOVE, feet.z, feet.x, feet.y - FLOOR_BELOW, feet.z,
                        feet.x, feet.y - FLOOR_BELOW, feet.z};
    for (int i = 0; i < 9; i++) __atomic_store_n(&g_marker[i], bits(m[i]), __ATOMIC_RELAXED);
    __atomic_store_n(&g_marker_ns, plat_now_ns(), __ATOMIC_RELEASE);
    return p;
}

// Ascend's search ran (clipper, context in x0, x1 on entry). While Descend aims, the search's answer is replaced with
// the probe's: the target below and the usable bit, so the game's marker turns green, or no target, so it turns red.
// A pending x that the search left at our sentinel means it did not search this frame: it is put back and nothing more.
#define SENTINEL 0x7fc0de5cu   // a quiet NaN no position holds
static void clipper_update(Cpu *c) {
    uint64_t clipper = c->x[0], context = c->x[1];
    int armed = clipper && __atomic_load_n(&g_down, __ATOMIC_ACQUIRE);
    uint32_t saved = armed ? LD32(clipper + CLIPPER_PENDING) : 0;
    if (armed) ST32(clipper + CLIPPER_PENDING, SENTINEL);
    rt_original(c);
    if (!clipper || LD8(clipper + CLIPPER_AIMING) != 1) {
        if (armed && LD32(clipper + CLIPPER_PENDING) == SENTINEL) ST32(clipper + CLIPPER_PENDING, saved);
        return;
    }
    uint64_t now = plat_now_ns(), was = __atomic_exchange_n(&g_aim_ns, now, __ATOMIC_ACQ_REL);
    if (!was || now - was >= AIM_FRESH_NS) rt_log("descend: Ascend aiming");
    if (!armed) return;
    if (LD32(clipper + CLIPPER_PENDING) == SENTINEL) {
        ST32(clipper + CLIPPER_PENDING, saved);
        return;
    }
    uint64_t actor = context && mem_guest_readable(context + 8, 8) ? LD64(context + 8) : 0;
    if (!actor || !mem_guest_readable(actor + ACTOR_POSITION, 12)) return;
    Plan p = probe(c, actor);
    int ok = p.verdict == V_OK;
    store_v3(clipper + CLIPPER_PENDING, p.target);
    ST8(clipper + CLIPPER_FLAGS, (LD8(clipper + CLIPPER_FLAGS) & ~0xd) | (ok ? 1 : 0));
    ST16(clipper + CLIPPER_REASONS, ok ? 0 : 0x40);
    if (p.verdict != g_logged) {
        g_logged = p.verdict;
        rt_log("descend: %s (floor %.2f, underside %.2f, target y %.2f)", verdict_names[p.verdict], p.floor,
               p.underside, p.target.y);
    }
}

void descend_input(uint64_t *buttons) {
    if (!g_on) return;
    uint64_t now = plat_now_ns();
    if (!aiming(now)) {
        if (!g_up_since) g_up_since = now;
        if (now - g_up_since >= AIM_RESET_NS && __atomic_exchange_n(&g_down, 0, __ATOMIC_ACQ_REL)) {
            g_logged = -1;
            rt_log("descend: aiming ended, Ascend aims up again");
        }
        return;
    }
    g_up_since = 0;
    static int held;
    int pressed = (*buttons & STICK_L) != 0;
    if (pressed && !held) {
        int down = !__atomic_load_n(&g_down, __ATOMIC_ACQUIRE);
        __atomic_store_n(&g_down, down, __ATOMIC_RELEASE);
        rt_log("descend: aiming %s", down ? "down" : "up");
    }
    held = pressed;
    *buttons &= ~STICK_L;   // the click belongs to Descend while Ascend aims
    // No downward travel yet (milestone 3): A would start an Ascend to the target below
    if (__atomic_load_n(&g_down, __ATOMIC_ACQUIRE)) *buttons &= ~BUTTON_A;
}

#ifdef RT_PATCH_PAGE

#define HOST_PROMPT_SETUP (RT_PATCH_PAGE + 0xc00)
#define HOST_PROMPT_REFRESH (RT_PATCH_PAGE + 0xc10)
#define HOST_MARKER_CAST (RT_PATCH_PAGE + 0xc20)

// The label is Ascend's ("0028") and Descend aims: the message at msg takes our text (set_text) and id.
static void prompt_message(uint64_t msg, uint64_t label_slot, int set_text) {
    if (!__atomic_load_n(&g_down, __ATOMIC_ACQUIRE) || !mem_guest_readable(label_slot, 8)) return;
    uint64_t label = LD64(label_slot);
    if (!label || !mem_guest_readable(label, 5) || memcmp((const void *)(uintptr_t)label, "0028", 5)) return;
    if (set_text) {
        ST64(msg, (uint64_t)(uintptr_t)g_text);
        ST32(msg + 8, __atomic_load_n(&g_text_len, __ATOMIC_ACQUIRE));
    }
    ST64(msg + 16, DESCEND_ID);
}

static void prompt_setup(Cpu *c) {   // main+0x1AEEE28, displaced: ldr x9, [x19, #0x1f8]
    prompt_message(c->sp + 8, c->x[29] + 0x18, 1);
    c->x[9] = LD64(c->x[19] + 0x1f8);
}

static void prompt_refresh(Cpu *c) {   // main+0x1AEF1C8, displaced: ldr x8, [sp, #0x20]
    prompt_message(c->sp + 0x10, c->x[29] - 0x20, 0);
    c->x[8] = LD64(c->sp + 0x20);
}

// main+0xE50480, the marker's postCalc calling its cast (x0 the query: start +0x10, end +0x1C, miss point -0x10). The
// game casts up from Link to find the ceiling to mark; while the probe is fresh the cast runs from just above Link's
// feet to under them instead, so the marker sits on the floor Link stands on. Then the displaced call.
static void marker_cast(Cpu *c) {
    uint64_t q = c->x[0], t = __atomic_load_n(&g_marker_ns, __ATOMIC_ACQUIRE);
    if (t && plat_now_ns() - t < AIM_FRESH_NS && __atomic_load_n(&g_down, __ATOMIC_ACQUIRE)) {
        for (int i = 0; i < 3; i++) {
            ST32(q + 0x10 + 4 * i, __atomic_load_n(&g_marker[i], __ATOMIC_RELAXED));
            ST32(q + 0x1c + 4 * i, __atomic_load_n(&g_marker[3 + i], __ATOMIC_RELAXED));
            ST32(q - 0x10 + 4 * i, __atomic_load_n(&g_marker[6 + i], __ATOMIC_RELAXED));
        }
    }
    rt_call(c, g_base + MARKER_CAST_CALLEE, 8, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4], c->x[5], c->x[6],
            c->x[7]);
}

__attribute__((constructor)) static void descend_register(void) {
    rt_register_host(HOST_PROMPT_SETUP, prompt_setup);
    rt_register_host(HOST_PROMPT_REFRESH, prompt_refresh);
    rt_register_host(HOST_MARKER_CAST, marker_cast);
}

#endif

void descend_init(void) {
    int set = rt_patch_set("descend_own");
    if (set < 0 || !rt_patch_enabled(set)) return;
    if (rt_game_version != 121) {
        rt_patch_disable(set);
        rt_log("descend: DESCEND_OWN is built for game version 1.2.1 only; it stays off");
        return;
    }
    uint64_t base = ldr_module(0)->base, slot = base + CLIPPER_VTABLE_SLOT;
    g_base = base;
    if (LD64(slot) != base + CLIPPER_UPDATE) {
        rt_patch_disable(set);
        rt_log("descend: the Ascend search's vtable entry holds %#llx, not main+%#llx; DESCEND_OWN stays off",
               (unsigned long long)LD64(slot), (unsigned long long)CLIPPER_UPDATE);
        return;
    }
    int ua = rt_patch_set("descend");
    if (rt_patch_enabled(ua)) {
        rt_patch_disable(ua);
        rt_log("descend: DESCEND_OWN replaces the built-in Descend, which stays off");
    }
    ST64(slot, hostfn_register_observer("descend: CeilingClipper::update", clipper_update, base + CLIPPER_UPDATE));
    __atomic_store_n(&g_text_len, (uint32_t)utf8_to_utf16(menu_text(UI_DESCEND_PROMPT), g_text, 32), __ATOMIC_RELEASE);
    g_on = 1;
    rt_log("descend: on (left-stick click while aiming Ascend switches to aiming down)");
}
