// The port's own Descend (notes: DESCEND-OWN-PLAN.md), milestones 1 to 4: see when Ascend aims, switch Ascend to aim
// down with a left-stick click, show "Descend" on the A prompt, probe straight down from Link's feet for a way through
// the floor, shown by the game's own Ascend marker (green: usable, red: not), and on A carry the game's own Ascend
// event downward (the descent section below) with a preview camera under the slab (the preview camera section) and
// the game's swirl screen cover kept off for a drop (the screen cover section).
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
// down through the faces to the first one the ray leaves a solid through with open space under it (the underside;
// entry and exit faces come from the query's face filter, first), then checks the space under it:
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
#define Q_ENTRY 1
#define Q_EXIT 2
#define Q_FILTER 0x128
#define LAYER_TERRAIN 0x25    // what Ascend's own search casts against
#define LAYER_SOLID 0x20      // the solid world: terrain and objects

// The probe's distances (metres)
#define FLOOR_ABOVE 0.3f      // the floor cast starts this far above the feet ...
#define FLOOR_BELOW 1.5f      // ... and ends this far below them
#define SLAB_MIN 0.1f         // thinner than this is no floor to pass
#define SLAB_MAX 40.f         // deeper than this is too far to travel
#define TARGET_ABOVE 0.5f     // the travel target sits this far above the underside ...
#define TARGET_MIN_DROP 1.85f // ... and at least this far under the feet (the game wants 1.8 m: CeilingClipper::update)
#define HEADROOM 2.9f         // free height under the underside
#define LANDING_MIN 2.2f      // a landing closer than this under the underside is no room to stand
#define LANDING_MAX 200.f     // farther than this counts as no landing
#define ROCK_LINE 60.f        // the rock votes' line length
#define ROCK_VOTES 5          // this many of the 9 lines starting inside rock: the space below is rock
#define FIT_REACH 0.4f        // the body-fit lines' length
#define MAX_CROSSINGS 32
#define UP_REACH 9984.f       // going up through a no-Ascend ceiling: as far as Ascend reaches (FAR_REACH) ...
#define UP_HEADROOM 1.8f      // ... to a top face with this much free height over it (Link's height)
#define DROP_BELOW 2.8f      // a drop goes to this far under the underside before the fall takes over
#define VIEW_OUT 4.f          // the preview camera stands this far out from under Link ...
#define VIEW_NEAR 2.5f        // ... or this far when nothing is clear at VIEW_OUT ...
#define VIEW_DOWN 1.f         // ... this far under the underside ...
#define VIEW_LOOK 1.2f        // ... and looks at the point this far under the underside below Link

typedef struct { float x, y, z; } V3;
typedef struct { int hit, exit; V3 pos, normal; } Hit;

// What the probe found, and why it refused when it did. Logged on change.
enum {
    V_OK, V_NO_FLOOR, V_INSIDE, V_NO_UNDERSIDE, V_THIN, V_DEEP, V_HEADROOM, V_NO_LANDING, V_LANDING_CLOSE,
    V_LANDING_FACE, V_ROCK, V_TIGHT, V_NO_CAST
};
static const char *const verdict_names[] = {
    "usable", "no floor under Link", "Link stands inside a shell", "no underside within reach", "floor too thin",
    "floor too deep", "no headroom under the floor", "no landing below", "landing too close under the floor",
    "landing seen from inside", "the space below is rock", "no room for Link below", "the raycast is unavailable"};
typedef struct { int verdict; float floor, underside; V3 target, drop; int view; V3 eye, look; } Plan;

static int g_on;                        // set up by descend_init
static uint64_t g_base;                 // main's base
static uint64_t g_aim_ns;               // last time the clipper reported aiming, 0 never
static int g_down;                      // Ascend aims down
static uint64_t g_up_since;             // input thread: when aiming stopped, for the reset
static uint16_t g_text[32];             // the prompt text, UTF-16
static uint32_t g_text_len;             // its length in UTF-16 units
static double g_cam[3];                // input thread..render: the player camera's last native position
static uint64_t g_cam_ns;               // when the render camera wrapper last saw it
static uint64_t g_marker_ns;            // when the probe last published the marker's cast
static uint64_t g_a_ns;                 // input thread: the last press of A
static uint64_t g_aim_start_ns;         // when the current aim began (Link cannot walk while Ascend aims)
static uint32_t g_marker[9];            // the marker cast's start, end and miss point (float bits)
static int g_logged = -1;
static int g_up_logged = -1;
static int g_debug;                     // TOTK_DESCEND_DEBUG=1: log the faces under and over each new aim            // the game's own answer up logged last               // the verdict logged last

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

// The first face on the line and whether the line leaves a solid through it. The normal the raycast returns always
// faces the ray, so it cannot tell: the face filter can. One cast for the faces the line enters through, one for those
// it leaves through, and the nearer hit wins.
static Hit first(Caster *k, V3 from, V3 to, uint32_t layer) {
    Hit in = cast(k, from, to, Q_ENTRY, layer), out = cast(k, from, to, Q_EXIT, layer);
    out.exit = 1;
    if (!out.hit) return in;
    if (!in.hit) return out;
    float din = fabsf(in.pos.x - from.x) + fabsf(in.pos.y - from.y) + fabsf(in.pos.z - from.z);
    float dout = fabsf(out.pos.x - from.x) + fabsf(out.pos.y - from.y) + fabsf(out.pos.z - from.z);
    return dout < din ? out : in;
}

// Most of 9 lines from p (8 level directions and one down) meeting a face they leave through first: p is inside rock.
static int in_rock(Caster *k, V3 p) {
    int votes = 0;
    for (int i = 0; i < 9; i++) {
        float a = (float)i * 0.785398f;
        V3 to = i == 8 ? v3(p.x, p.y - ROCK_LINE, p.z) : v3(p.x + ROCK_LINE * cosf(a), p.y, p.z + ROCK_LINE * sinf(a));
        Hit h = first(k, p, to, LAYER_TERRAIN);
        votes += h.hit && h.exit;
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

// The preview camera's spot under the slab: VIEW_OUT out from under Link (VIEW_NEAR when nothing is clear there), VIEW_DOWN
// under the underside, looking at the point VIEW_LOOK under the underside below Link; the sight line clear both ways
// on both layers. The directions are tried from the player camera's side outward, so the preview looks the same way
// the player did. None clear: no spot, the game's own camera stays.
static int pick_view(Caster *k, V3 feet, float underside, float landing, V3 *eye, V3 *look) {
    *look = v3(feet.x, underside - VIEW_LOOK, feet.z);
    float base = 0;
    uint64_t seen = __atomic_load_n(&g_cam_ns, __ATOMIC_ACQUIRE);
    if (seen && plat_now_ns() - seen < AIM_RESET_NS)
        base = atan2f((float)g_cam[2] - feet.z, (float)g_cam[0] - feet.x);
    float y = fmaxf(underside - VIEW_DOWN, landing + 0.6f);
    static const float reach[2] = {VIEW_OUT, VIEW_NEAR};
    static const int order[8] = {0, 1, -1, 2, -2, 3, -3, 4};
    for (int r = 0; r < 2; r++)
        for (int i = 0; i < 8; i++) {
            float a = base + (float)order[i] * 0.785398f;
            V3 e = v3(feet.x + reach[r] * cosf(a), y, feet.z + reach[r] * sinf(a));
            if (cast(k, *look, e, 0, LAYER_TERRAIN).hit || cast(k, e, *look, 0, LAYER_TERRAIN).hit ||
                cast(k, *look, e, 0, LAYER_SOLID).hit || cast(k, e, *look, 0, LAYER_SOLID).hit)
                continue;
            *eye = e;
            return 1;
        }
    return 0;
}

// Straight down from the feet: the floor, the slab under it and the open space under that.
static Plan plan_at(Caster *k, V3 feet) {
    Plan p = {V_OK, NAN, NAN, feet, feet, 0, {0}, {0}};
    V3 top = v3(feet.x, feet.y + FLOOR_ABOVE, feet.z), low = v3(feet.x, feet.y - FLOOR_BELOW, feet.z);
    Hit floor = first(k, top, low, LAYER_TERRAIN);
    if (!floor.hit) return p.verdict = V_NO_FLOOR, p;
    p.floor = floor.pos.y;
    // Standing on a face the line leaves through: Link is inside a shell (a hollow model), not on top of it.
    if (floor.exit) return p.verdict = V_INSIDE, p;
    // Walk down through the faces. The world is built of overlapping shells, so entry and exit faces do not pair up
    // into depths: the underside is the first face the line leaves through with HEADROOM of open space under it, no
    // face of either kind there.
    float limit = p.floor - SLAB_MAX - HEADROOM;
    V3 at = v3(feet.x, p.floor - 0.02f, feet.z);
    int exits = 0;
    for (int n = 0; n < MAX_CROSSINGS; n++) {
        Hit h = first(k, at, v3(at.x, limit, at.z), LAYER_TERRAIN);
        if (!h.hit) break;
        if (h.exit) {
            exits++;
            V3 under = v3(at.x, h.pos.y - 0.02f, at.z);
            if (!cast(k, under, v3(under.x, h.pos.y - HEADROOM, under.z), 0, LAYER_TERRAIN).hit) {
                p.underside = h.pos.y;
                break;
            }
        }
        at.y = h.pos.y - 0.01f;
    }
    if (isnan(p.underside)) return p.verdict = exits ? V_HEADROOM : V_NO_UNDERSIDE, p;
    float slab = p.floor - p.underside;
    if (slab < SLAB_MIN) return p.verdict = V_THIN, p;
    if (slab > SLAB_MAX) return p.verdict = V_DEEP, p;
    V3 under = v3(feet.x, p.underside - 0.02f, feet.z);
    V3 far = v3(under.x, p.underside - LANDING_MAX, under.z);
    Hit land = first(k, under, far, LAYER_SOLID);
    if (!land.hit) return p.verdict = V_NO_LANDING, p;
    if (p.underside - land.pos.y < LANDING_MIN) return p.verdict = V_LANDING_CLOSE, p;
    if (land.exit) return p.verdict = V_LANDING_FACE, p;
    if (in_rock(k, v3(feet.x, p.underside - 2.f, feet.z))) return p.verdict = V_ROCK, p;
    if (!room_at(k, v3(feet.x, p.underside, feet.z))) return p.verdict = V_TIGHT, p;
    p.target = v3(feet.x, fminf(p.underside + TARGET_ABOVE, p.floor - TARGET_MIN_DROP), feet.z);
    p.drop = v3(feet.x, p.underside - DROP_BELOW, feet.z);
    p.view = pick_view(k, feet, p.underside, land.pos.y, &p.eye, &p.look);
    return p;
}

// TOTK_DESCEND_DEBUG=1: the faces a line from p crosses up to len metres along dy (+1 up, -1 down), on a layer, logged.
static void walk_log(Caster *k, V3 p, float dy, float len, uint32_t layer, uint32_t faces) {
    char line[600];
    int n = snprintf(line, sizeof line, "descend: debug %s from %.2f on %#x faces %u:", dy > 0 ? "up" : "down", p.y,
                     layer, faces);
    V3 at = p, end = v3(p.x, p.y + dy * len, p.z);
    for (int i = 0; i < 12 && n < (int)sizeof line - 40; i++) {
        Hit h = cast(k, at, end, faces, layer);
        if (!h.hit) break;
        n += snprintf(line + n, sizeof line - n, " %.2f", h.pos.y);
        at.y = h.pos.y + dy * 0.01f;
    }
    rt_log("%s", line);
}

// One probe at the actor's feet on a scratch frame, with every register put back after it.
static Plan probe(Cpu *c, uint64_t actor) {
    Plan p = {V_NO_CAST, NAN, NAN, {0}, {0}, 0, {0}, {0}};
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
    if (g_logged < 0 && g_debug) {
        V3 eye = v3(feet.x, feet.y + 0.3f, feet.z);
        for (uint32_t f = 0; f < 3; f++) {
            walk_log(&k, eye, 1, 40, LAYER_TERRAIN, f);
            walk_log(&k, eye, -1, 40, LAYER_TERRAIN, f);
        }
        walk_log(&k, eye, -1, 40, LAYER_SOLID, 2);
    }
    *c = keep;
    // The marker cast (marker_cast) runs from just above the feet down to the floor, so the marker sits under Link.
    const float m[9] = {feet.x, feet.y + FLOOR_ABOVE, feet.z, feet.x, feet.y - FLOOR_BELOW, feet.z,
                        feet.x, feet.y - FLOOR_BELOW, feet.z};
    for (int i = 0; i < 9; i++) __atomic_store_n(&g_marker[i], bits(m[i]), __ATOMIC_RELAXED);
    __atomic_store_n(&g_marker_ns, plat_now_ns(), __ATOMIC_RELEASE);
    return p;
}

// Straight up from the feet: the top of the first ceiling Link fits on. The line enters the ceiling, and the first face
// it leaves through with UP_HEADROOM of free space over it (no face of either kind, on either layer) is the top.
static int top_at(Caster *k, V3 feet, float *top) {
    V3 at = v3(feet.x, feet.y + FLOOR_ABOVE, feet.z);
    float limit = feet.y + UP_REACH;
    int entered = 0;
    for (int n = 0; n < MAX_CROSSINGS; n++) {
        Hit h = first(k, at, v3(at.x, limit, at.z), LAYER_TERRAIN);
        if (!h.hit) break;
        if (!h.exit) entered = 1;
        else if (entered) {
            V3 over = v3(at.x, h.pos.y + 0.02f, at.z), up = v3(at.x, h.pos.y + UP_HEADROOM, at.z);
            if (!cast(k, over, up, 0, LAYER_TERRAIN).hit && !cast(k, over, up, 0, LAYER_SOLID).hit) {
                *top = h.pos.y;
                return 1;
            }
        }
        at.y = h.pos.y + 0.01f;
    }
    return 0;
}

// The spot on top of the ceiling over the actor (top_at), on a scratch frame with every register put back after it.
static int probe_up(Cpu *c, uint64_t actor, V3 *spot) {
    if (!LD64(g_base + RAY_QUERY_VTABLE) || !LD64(g_base + RAY_FILTER_VTABLE)) return 0;
    V3 feet = load_v3(actor + ACTOR_POSITION);
    Cpu keep = *c;
    Caster k = {c, (c->sp - 0x800) & ~15ull, 0};
    c->sp = k.frame;
    c->x[8] = k.frame + 0x220;
    rt_call(c, g_base + GROUP_OF, 1, actor);
    k.group = LD64(k.frame + 0x220);
    float top;
    int ok = top_at(&k, feet, &top);
    *c = keep;
    if (ok) *spot = v3(feet.x, top, feet.z);
    return ok;
}

// ---- the descent: the game's own Ascend event, carried downward
//
// A press of A on a green marker commits the clipper's pending target (the probe's) and starts the game's Ascend event:
// the selector, the rise into the ceiling, the travel stage (states up to 5, the preview, and 6, leaving it) and, after
// B, a timeout or our drop, the cancel stage that carries Link back to a goal with collision off. The event is ours
// when the committed target is the one the probe armed (resolve); then the rise is skipped, the travel stage's goal is
// not snapped onto a floor, Link keeps his falling pose while he sinks, and A in the preview becomes the drop: the cancel
// stage carries him to the drop point under the slab, speeding up like a fall, and ends into a normal fall once
// collision is back below the underside. B and the timeout keep the game's own return to the start.
#define ARMED_LIFE_NS 1000000000ull   // a probe result A can still commit
#define EVENT_IDLE_NS 3000000000ull   // an event no stage touched for this long is over
#define RETURN_LIFT 1.05f             // the way back ends this far above the start, so collision returns in the air
#define RELEASE_DEPTH 1.5f            // a drop hands over to the fall this far under the underside
#define DROP_SPEED 1.f                // m/s when the drop starts ...
#define DROP_GRAVITY 9.8f             // ... gaining this much each second ...
#define DROP_MAX_STEP 0.67f           // ... up to this many metres per 30 fps step (the cancel stage's own speed)
#define PREVIEW_RUNNING 1.1920929e-7f // the preview timer above this: the preview was left by a press, not the timeout

// Game data (1.2.1)
#define ACTOR_COMPONENTS 552
#define ACTOR_CLOTH_WIND 800          // 12 bytes the cancel stage copies when it starts the fall itself
#define COMPONENT_PLAYER 936
#define COMPONENT_POWER 1144
#define POWER_CLIPPER 56
#define CLIPPER_COMMITTED 36          // vec3: the target A committed
#define PLAYER_WATER_CANCEL 40        // u64: bit 41 plays the cancel splash, which the preview's own B sets
#define PLAYER_EVENT_FLAGS 2788       // u32: 0x80000 cancel requested, 0x1000 collision off
#define PLAYER_PREVIEW 2789           // byte: bit 2 (4) in the preview
#define PLAYER_CANCEL 2790            // byte: bit 3 (8) B was pressed
#define PLAYER_CANCEL_INPUT 2796      // u32: 0x10 a cancel press waiting
#define PLAYER_RETURN 4932            // vec3: where the cancel stage takes Link back to
#define SELECTOR_CEILING 0x20         // float: the ceiling height, NaN until the selector searched
#define SELECTOR_LATCH 0x5F           // byte: the selector's cancel latch
#define NODE_CONTEXT 8                // a stage node's context, whose +8 is the owner, whose +504 is the actor
#define NODE_FLAGS 24                 // byte: bit 1 (2) the node animates
#define STAGE_STATE 32
#define MAIN_TARGET 60                // vec3: where the travel stage takes Link
#define MAIN_TIMER 116                // float: the preview's time left
#define MAIN_PREVIEW 5
#define MAIN_LEAVING 6
#define CANCEL_GOAL 60
#define CANCEL_WIND 72
#define CANCEL_SPEED 84               // float: metres per 30 fps step
#define CANCEL_SLOWDOWN 88
#define CANCEL_DONE 116               // byte: 1 ends the stage
#define CANCEL_SWIRL 0
#define CANCEL_FALLING 3
#define CANCEL_ARRIVED 6
#define COMMAND_SWIRL 0x441DF90ull    // animation command slots: the swirl the cancel stage plays, the fall
#define COMMAND_FALL 0x441DF98ull
#define PLAY_COMMAND 0xBF82B4ull      // (player, 0, command, 15, 0)
#define CHECK_COMMAND 0xBF8934ull     // (player, command): playing it already
#define SELECTOR_POSITION 0x215ACC0ull
#define SNAP_TO_FLOOR 0x1728A30ull    // bool (actor, const vec3 *in, vec3 *out)
#define TRAVEL_ANIMATION 0x1C56D4Cull
#define MAIN_UPDATE 0x1C565ACull      // and its vtable entry
#define MAIN_UPDATE_SLOT 0x441DF48ull
#define RISE_UPDATE 0x1C644D0ull
#define RISE_UPDATE_SLOT 0x441FAD8ull
#define RISE_RESULT 0x1C6436Cull
#define RISE_RESULT_SLOT 0x441FA80ull
#define CANCEL_UPDATE 0x1C57740ull
#define CANCEL_UPDATE_SLOT 0x441E080ull
#define CANCEL_LEAVE 0x1C57EC8ull
#define CANCEL_LEAVE_SLOT 0x441E088ull

typedef struct { int valid, view; V3 origin, target, drop, eye, look; float underside, floor; uint64_t ns; } Armed;
typedef struct {
    int active, dropped, released, goal_logged, view, view_logged, cover_logged;
    uint32_t serial;
    uint64_t actor, player, selector;
    V3 target, drop, start, committed, eye, look;
    float underside;
    uint64_t touched, preview_ns, leave_ns, cancel_ns, fall_ns, released_ns;
} Event;

static PlatMutex g_lock;   // g_armed, g_event
static Armed g_armed;
static Event g_event;
static uint64_t g_fall_player, g_fall_ns;   // the drop asked the cancel stage for the fall animation

static uint64_t follow(uint64_t a, uint64_t off) {
    return a && mem_guest_readable(a + off, 8) ? LD64(a + off) : 0;
}
static uint64_t node_actor(uint64_t node) { return follow(follow(follow(node, NODE_CONTEXT), 8), 504); }
static uint64_t player_of(uint64_t actor) { return follow(follow(actor, ACTOR_COMPONENTS), COMPONENT_PLAYER); }
static uint64_t clipper_of(uint64_t actor) {
    return follow(follow(follow(actor, ACTOR_COMPONENTS), COMPONENT_POWER), POWER_CLIPPER);
}
static int same(V3 a, V3 b) { return !memcmp(&a, &b, sizeof a); }
static float load_f(uint64_t a) { float f; memcpy(&f, (const void *)(uintptr_t)a, sizeof f); return f; }
static void store_f(uint64_t a, float f) { memcpy((void *)(uintptr_t)a, &f, sizeof f); }
static int mm(float f) { return isfinite(f) ? (int)(f * 1000) : -999999; }

// The game's own B in the travel stage: a cancel request, so the cancel stage takes over.
static void request_cancel(uint64_t player, uint64_t selector) {
    uint32_t in = LD32(player + PLAYER_CANCEL_INPUT);
    if (in & 0x10) ST32(player + PLAYER_CANCEL_INPUT, in & ~0x10u);
    ST32(player + PLAYER_EVENT_FLAGS, LD32(player + PLAYER_EVENT_FLAGS) | 0x80000);
    if (selector) ST8(selector + SELECTOR_LATCH, 0);
    if (LD8(player + PLAYER_PREVIEW) & 4) ST64(player + PLAYER_WATER_CANCEL, LD64(player + PLAYER_WATER_CANCEL) | 1ull << 41);
}

// Whether the event of this actor is ours: it starts when the committed target is the armed one, and goes on while the
// same target stays committed and stages keep touching it. Takes g_lock.
static int resolve(uint64_t actor, uint64_t selector) {
    uint64_t clipper = clipper_of(actor), player = player_of(actor);
    if (!clipper || !player) return 0;
    V3 committed = load_v3(clipper + CLIPPER_COMMITTED);
    uint64_t now = plat_now_ns();
    int started = 0, cleared = 0, ours = 0;
    Event e;
    plat_mutex_lock(&g_lock);
    if (g_armed.valid && now - g_armed.ns < ARMED_LIFE_NS && same(committed, g_armed.target)) {
        V3 start = load_v3(player + PLAYER_RETURN);
        if (!isfinite(start.x + start.y + start.z)) start = g_armed.origin;
        g_event = (Event){.active = 1, .serial = g_event.serial + 1, .actor = actor, .player = player,
                          .selector = selector, .target = g_armed.target, .drop = g_armed.drop, .start = start,
                          .committed = committed, .underside = g_armed.underside, .touched = now,
                          .view = g_armed.view, .eye = g_armed.eye, .look = g_armed.look};
        g_armed.valid = 0;
        store_v3(player + PLAYER_RETURN, v3(start.x, start.y + RETURN_LIFT, start.z));
        started = ours = 1;
        e = g_event;
    } else if (g_event.active && g_event.actor == actor && same(committed, g_event.committed) &&
               now - g_event.touched < EVENT_IDLE_NS) {
        if (selector) g_event.selector = selector;
        g_event.touched = now;
        ours = 1;
    } else if (g_event.active) {
        g_event.active = 0;
        cleared = 1;
    }
    plat_mutex_unlock(&g_lock);
    if (cleared) rt_log("descend: event over: the game's own Ascend target is committed");
    if (started)
        rt_log("descend: event %u starts at (%d, %d, %d) mm, underside %d mm, target y %d mm", e.serial,
               mm(e.start.x), mm(e.start.y), mm(e.start.z), mm(e.underside), mm(e.target.y));
    return ours;
}

// Ascend's search (CeilingClipper::update, clipper and context in x0, x1 on entry). Each call that searches resets the
// pending target to Link's feet with reason 0x40, asks a precheck (main+0x175C99C) and then the search proper
// (main+0x175D0B4, target out in [x3]), and marks the target usable (flags bit 0, pending = target) when it lies 1.8 m
// or more from the feet. While Descend aims, the two calls come here (search_precheck, search_target) and answer
// with the probe's plan, so the game writes our answer itself, at the moment it writes its own: the commit on A,
// elsewhere, never sees a half-written answer. The observer around the update notes the aiming and logs.
static Plan g_plan;                  // the plan the search answered with last (game thread)
static int g_through;                // the precheck let Ascend up through a no-Ascend ceiling this frame
static int g_top_ok;                 // the spot on top of that ceiling (probe_up), for the feet it was probed at
static V3 g_top, g_top_at;
static uint64_t g_top_ns;
static V3 g_plan_at;
static uint64_t g_plan_ns;
#define PROBE_AGE 250000000ull       // a plan this old is probed again; so is one from another spot or aim

static void clipper_update(Cpu *c) {
    uint64_t clipper = c->x[0], context = c->x[1];
    rt_original(c);
    if (!clipper || LD8(clipper + CLIPPER_AIMING) != 1) return;
    int armed = __atomic_load_n(&g_down, __ATOMIC_ACQUIRE);
    uint64_t now = plat_now_ns(), was = __atomic_exchange_n(&g_aim_ns, now, __ATOMIC_ACQ_REL);
    if (!was || now - was >= AIM_FRESH_NS) {
        rt_log("descend: Ascend aiming");
        g_up_logged = -1;   // each new aim logs its first answer up
        g_top_ns = 0;       // and probes the top of a no-Ascend ceiling afresh
        __atomic_store_n(&g_aim_start_ns, now, __ATOMIC_RELEASE);
    }
    plat_mutex_lock(&g_lock);
    int cleared = g_event.active;
    g_event.active = 0;   // aiming again: any event of ours is over
    if (!armed) g_armed.valid = 0;
    plat_mutex_unlock(&g_lock);
    if (cleared) rt_log("descend: event over: Ascend aims again");
    uint64_t actor = context && mem_guest_readable(context + 8, 8) ? LD64(context + 8) : 0;
    if (!actor || !mem_guest_readable(actor + ACTOR_POSITION, 12)) return;
    V3 feet = load_v3(actor + ACTOR_POSITION);
    if (!armed) {
        // Aiming up: the game's own answer, logged when it changes (where Ascend can go is where Descend can come back).
        int up = LD8(clipper + CLIPPER_FLAGS) & 1;
        if (up != g_up_logged) {
            g_up_logged = up;
            rt_log("descend: Ascend up %s at (%.2f, %.2f, %.2f)", up ? "usable" : "not usable", feet.x, feet.y, feet.z);
        }
        return;
    }
    if (!g_plan_ns || g_plan_ns < __atomic_load_n(&g_aim_start_ns, __ATOMIC_ACQUIRE)) return;   // not searched yet
    Plan p = g_plan;
    int ok = p.verdict == V_OK;
    plat_mutex_lock(&g_lock);
    g_armed = (Armed){ok, ok && p.view, feet, p.target, p.drop, p.eye, p.look, p.underside, p.floor, now};
    plat_mutex_unlock(&g_lock);
    if (g_debug) {
        static uint32_t last = ~0u;
        uint32_t st = LD8(clipper + CLIPPER_FLAGS) | (uint32_t)LD16(clipper + CLIPPER_REASONS) << 8;
        if (st != last) {
            last = st;
            V3 pd = load_v3(clipper + CLIPPER_PENDING);
            rt_log("descend: debug clipper: flags %#x reasons %#x pending y %.2f", st & 0xff, st >> 8, pd.y);
        }
    }
    if (p.verdict != g_logged) {
        g_logged = p.verdict;
        rt_log("descend: %s at (%.2f, %.2f) (floor %.2f, underside %.2f, target y %.2f%s)", verdict_names[p.verdict],
               p.target.x, p.target.z, p.floor, p.underside, p.target.y, ok && !p.view ? ", no clear preview spot" : "");
    }
}

// The plan for the actor (x21 in the update) where it stands now: the last one while Link stays put and it is fresh.
static Plan *plan_now(Cpu *c) {
    uint64_t actor = c->x[21], now = plat_now_ns();
    if (!actor || !mem_guest_readable(actor + ACTOR_POSITION, 12)) return NULL;
    V3 feet = load_v3(actor + ACTOR_POSITION);
    if (!g_plan_ns || g_plan_ns < __atomic_load_n(&g_aim_start_ns, __ATOMIC_ACQUIRE) || now - g_plan_ns >= PROBE_AGE ||
        !same(feet, g_plan_at)) {
        g_plan = probe(c, actor);
        g_plan_at = feet;
        g_plan_ns = now;
    }
    return &g_plan;
}

void descend_input(uint64_t *buttons) {
    if (!g_on) return;
    uint64_t now = plat_now_ns();
    static int a_was;
    int a_now = (*buttons & 1) != 0;   // HidNpadButton_A
    if (a_now && !a_was) __atomic_store_n(&g_a_ns, now, __ATOMIC_RELEASE);
    a_was = a_now;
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
    static int a_held;
    int a = (*buttons & 1) != 0;   // HidNpadButton_A
    if (g_debug && a && !a_held && __atomic_load_n(&g_down, __ATOMIC_ACQUIRE)) rt_log("descend: debug A while aiming down");
    a_held = a;
    *buttons &= ~STICK_L;   // the click belongs to Descend while Ascend aims
}

// ---- the far reach: Ascend to ceilings far overhead and up through thick ones (the Depths' ceiling)
//
// The game's Ascend looks 19.5 m up for a ceiling (two mov sites of set descend_own raise that to 9984 m, 0x461c0000),
// searches the top at most 3000 m over the ceiling (raised to the same, reach_limit), and its rise gives up once Link
// has risen 20 m without coming out (rise_give_up). The rise moves Link by its animation, at rate 0.6, looking 3.8 m
// ahead each frame for the way out. A long rise plays faster (RISE_PLAIN metres take as long as the game's own longest
// rise; at most RISE_FAST times its speed) and looks as much farther ahead, so it does not pass the way out between
// frames. Its length is known when it starts: from the start to the target A committed.
#define FAR_REACH 9984.f       // metres
#define RISE_PLAIN 20.f        // the game's own longest rise (its give-up distance)
#define RISE_FAST 40.f         // the most a rise speeds up
#define RISE_SPARE 20.f        // a rise gives up this far past its target (the game's own margin)
#define RISE_START 0x24        // rise stage: vec3 where the rise started
#define RISE_GAP_NS 500000000ull   // a stage not updated for this long has ended: its node may come back as a new rise
static uint64_t g_rise_node, g_rise_actor, g_rise_ns;   // the rise being tracked (game thread)
static float g_rise_speed = 1.f, g_rise_give_up = RISE_PLAIN;

static void rise_track(uint64_t node, uint64_t actor) {
    uint64_t now = plat_now_ns(), last = g_rise_ns;
    g_rise_ns = now;
    if (node == g_rise_node && now - last < RISE_GAP_NS) return;
    g_rise_node = node;
    g_rise_actor = actor;
    g_rise_speed = 1.f;
    g_rise_give_up = RISE_PLAIN;
    uint64_t clipper = actor ? clipper_of(actor) : 0;
    if (!clipper || !mem_guest_readable(node + RISE_START, 12)) return;
    float length = load_v3(clipper + CLIPPER_COMMITTED).y - load_v3(node + RISE_START).y;
    if (!(length > RISE_PLAIN)) return;
    g_rise_speed = fminf(length / RISE_PLAIN, RISE_FAST);
    g_rise_give_up = length + RISE_SPARE;
    rt_log("descend: a %.0f m rise, %.1f times as fast", length, g_rise_speed);
}

static void load_raised(Cpu *c, int reg, uint64_t at, float least, float times) {
    float f = load_f(at);
    f = fmaxf(f * times, least);
    c->v[reg] = bits(f);   // a scalar load clears the rest of the vector register
}
// main+0x175C3F0 (CeilingClipper::update) and main+0x175D234 (the search): ldr s0 / s1 of the 3000 m search limit.
static void limit_update(Cpu *c) { load_raised(c, 0, c->x[8] + 0xa0c, FAR_REACH, 1.f); }
static void limit_search(Cpu *c) { load_raised(c, 1, c->x[10] + 0xa0c, FAR_REACH, 1.f); }
// main+0x1C64628 (the rise's look ahead, x19 the stage): ldr s0 of the 3.8 m.
static void rise_ahead(Cpu *c) {
    load_raised(c, 0, c->x[8] + 0xfe4, 0, c->x[19] == g_rise_node ? g_rise_speed : 1.f);
}
// main+0x1C64BA0 (the rise's animation, x22 the actor): ldr s0 of the rate 0.6.
static void rise_rate(Cpu *c) {
    load_raised(c, 0, c->x[8] + 0xcd0, 0, g_rise_node && c->x[22] == g_rise_actor ? g_rise_speed : 1.f);
}
// main+0x1C64CE4, the getter of the give-up distance (fmov s0, #20; ret): a tail branch here answers in s0; and
// main+0x1C64740, the same 20 m set inline in s8 (x19 the stage) when the getter is not asked.
static void rise_give_up(Cpu *c) { c->v[0] = bits(g_rise_node ? g_rise_give_up : RISE_PLAIN); }
static void rise_give_up_inline(Cpu *c) { c->v[8] = bits(c->x[19] == g_rise_node ? g_rise_give_up : RISE_PLAIN); }

// The rise into the ceiling (update, result: vtable entries): skipped for our event, done at once.
static void rise_update(Cpu *c) {
    uint64_t actor = node_actor(c->x[0]);
    if (resolve(actor, 0)) c->x[0] = 0;
    else {
        rise_track(c->x[0], actor);
        rt_original(c);
    }
}
static void rise_result(Cpu *c) {
    if (resolve(node_actor(c->x[0]), 0)) c->x[0] = 2;
    else rt_original(c);
}

// The in-ceiling screen cover flag (see "the screen cover" below).
#define SCENE_SLOT 0x462E188ull
#define SCENE_RENDER 0x128
#define RENDER_FLAGS 0xCA4
#define IN_CEILING 0x8000u
static uint64_t cover_word(void);

// The travel stage moves Link by its speed (+84, metres per step) scaled down over the last slowdown metres (+88,
// 5 m): through a floor 2 m thick the whole sink is that slowdown, about 0.8 s, most of it before the swirl cover is up
// (the camera test sets it only after the camera has been inside a while), so the camera showed the room under the
// floor and then cut to the preview. A sink shorter than SHORT_SINK gets an even speed that takes SINK_SECONDS and a
// short slowdown, and the cover goes on at its first step, as Ascend's own rise stage does from its update. The speed
// assumes a step each 60 fps frame; with the stage's own start, a 1.85 m sink takes 1.8 s from A to the preview.
#define MAIN_SPEED 84
#define MAIN_SLOWDOWN 88
#define SHORT_SINK 8.0f
#define SINK_SECONDS 1.1f
#define SINK_SLOWDOWN 0.05f
static void sink_step(uint64_t node, uint64_t actor, uint32_t state) {
    plat_mutex_lock(&g_lock);
    float depth = g_event.start.y - g_event.target.y;
    plat_mutex_unlock(&g_lock);
    if (depth > 0 && depth < SHORT_SINK) {
        float speed = depth / (SINK_SECONDS * 60);
        if (load_f(node + MAIN_SPEED) > speed) store_f(node + MAIN_SPEED, speed);
        if (load_f(node + MAIN_SLOWDOWN) > SINK_SLOWDOWN) store_f(node + MAIN_SLOWDOWN, SINK_SLOWDOWN);
    }
    uint64_t word = cover_word();
    if (word && !(LD32(word) & IN_CEILING)) ST32(word, LD32(word) | IN_CEILING);
    if (g_debug) {
        static uint32_t last_state = 99;
        if (state != last_state)
            rt_log("descend: debug travel state %u speed %g slowdown %g at %llu ms, Link y %g", state,
                   load_f(node + MAIN_SPEED), load_f(node + MAIN_SLOWDOWN),
                   (unsigned long long)(plat_now_ns() / 1000000 % 100000), load_f(actor + ACTOR_POSITION + 4));
        last_state = state;
    }
}

// The travel stage's update (x0 the node, x1 its context). Notes the preview and how it is left; a press of A in the
// preview (the timer still running, no B) becomes the drop: the return target becomes the drop point and the cancel
// stage is asked for, which carries Link there.
static void travel_update(Cpu *c) {
    uint64_t node = c->x[0], actor = node_actor(node);
    V3 target = actor ? load_v3(node + MAIN_TARGET) : v3(0, 0, 0);
    plat_mutex_lock(&g_lock);
    int owned = actor && g_event.active && g_event.actor == actor && same(target, g_event.target);
    uint64_t player = g_event.player;
    plat_mutex_unlock(&g_lock);
    uint32_t state = owned ? LD32(node + STAGE_STATE) : 0;
    float timer = owned ? load_f(node + MAIN_TIMER) : 0;
    uint32_t pre_ev = owned ? LD32(player + PLAYER_EVENT_FLAGS) : 0, pre_in = owned ? LD32(player + PLAYER_CANCEL_INPUT) : 0;
    uint64_t pre_w = owned ? LD64(player + PLAYER_WATER_CANCEL) : 0;
    int cancelled = owned && (LD8(player + PLAYER_CANCEL) & 8);
    if (owned && state < MAIN_PREVIEW) sink_step(node, actor, state);
    rt_original(c);
    if (!owned) return;
    cancelled |= (LD8(player + PLAYER_CANCEL) & 8) != 0;   // B is read inside the update
    uint32_t now_state = LD32(node + STAGE_STATE);
    uint64_t now = plat_now_ns();
    int leaving = state == MAIN_PREVIEW && now_state == MAIN_LEAVING;
    int confirmed = leaving && !cancelled && timer > PREVIEW_RUNNING;
    int first_preview = 0;
    plat_mutex_lock(&g_lock);
    Event e = g_event;
    if (g_event.active) {
        g_event.touched = now;
        if (now_state == MAIN_PREVIEW && !g_event.preview_ns) g_event.preview_ns = now, first_preview = 1;
        if (leaving && !g_event.leave_ns) g_event.leave_ns = now, g_event.dropped = confirmed;
        e = g_event;
    }
    plat_mutex_unlock(&g_lock);
    if (!e.active) return;
    if (first_preview) rt_log("descend: event %u preview", e.serial);
    if (first_preview && g_debug) rt_log("descend: debug preview at %llu ms", (unsigned long long)(now / 1000000 % 100000));
    if (!leaving) return;
    if (g_debug)
        rt_log("descend: debug preview left: timer %g, player +2788 %#x->%#x, +2790 %#x, +2796 %#x->%#x, +40 %#llx->%#llx, "
               "+0xae4 %#x", timer, pre_ev, LD32(e.player + PLAYER_EVENT_FLAGS), LD8(e.player + PLAYER_CANCEL), pre_in,
               LD32(e.player + PLAYER_CANCEL_INPUT), (unsigned long long)pre_w,
               (unsigned long long)LD64(e.player + PLAYER_WATER_CANCEL), LD32(e.player + 0xae4));
    if (cancelled) {
        rt_log("descend: event %u preview left with B: back to the start", e.serial);
        return;
    }
    if (confirmed) {
        store_v3(e.player + PLAYER_RETURN, e.drop);
        __atomic_store_n(&g_fall_player, e.player, __ATOMIC_RELAXED);
        __atomic_store_n(&g_fall_ns, now, __ATOMIC_RELEASE);
    }
    request_cancel(e.player, e.selector);
    rt_log("descend: event %u %s", e.serial, confirmed ? "drops below" : "preview timed out: back to the start");
}

// The cancel stage's update (x0 the node). For a drop: its first update enters the falling state at once (the game
// would swirl first) and every update sets the speed of a fall; after it, the stage ends once collision is back and
// Link is RELEASE_DEPTH under the underside. For a return: it ends once collision is back and his feet are above the
// start, so he lands on the floor.
static void cancel_update(Cpu *c) {
    uint64_t node = c->x[0], actor = node_actor(node), now = plat_now_ns();
    int first = 0, fall_start = 0;
    plat_mutex_lock(&g_lock);
    int owned = actor && g_event.active && g_event.actor == actor;
    Event e = g_event;
    if (owned) {
        if (!g_event.leave_ns) g_event.leave_ns = now;   // B while sinking: no preview
        first = !g_event.cancel_ns;
        g_event.cancel_ns = g_event.touched = now;
        if (g_event.dropped && !g_event.fall_ns) g_event.fall_ns = now, fall_start = 1;
        e = g_event;
    }
    plat_mutex_unlock(&g_lock);
    if (owned && first)
        rt_log("descend: event %u cancel stage (%s), Link y %d mm, goal y %d mm", e.serial,
               e.dropped ? "drop" : "return", mm(load_v3(actor + ACTOR_POSITION).y), mm(load_v3(node + CANCEL_GOAL).y));
    if (owned && !e.released && e.dropped) {
        if (fall_start) {
            __atomic_store_n(&g_fall_ns, 0, __ATOMIC_RELEASE);
            if (LD32(node + STAGE_STATE) == CANCEL_SWIRL) {
                ST32(node + STAGE_STATE, CANCEL_FALLING);   // the game's own step after the swirl
                ST64(node + CANCEL_WIND, LD64(actor + ACTOR_CLOTH_WIND));
                ST32(node + CANCEL_WIND + 8, LD32(actor + ACTOR_CLOTH_WIND + 8));
            }
            store_f(node + CANCEL_SLOWDOWN, 0);
        }
        float t = (float)(now - e.fall_ns) / 1e9f;
        store_f(node + CANCEL_SPEED, fminf((DROP_SPEED + DROP_GRAVITY * fmaxf(t, 0)) / 30.f, DROP_MAX_STEP));
    }
    rt_original(c);
    if (!owned || e.released) return;
    uint64_t r = c->x[0];
    int collision = !(LD32(e.player + PLAYER_EVENT_FLAGS) & 0x1000);
    V3 link = load_v3(actor + ACTOR_POSITION);
    int done = e.dropped ? collision && link.y <= e.underside - RELEASE_DEPTH : collision && link.y >= e.start.y;
    if (done) {
        ST8(node + CANCEL_DONE, 1);
        plat_mutex_lock(&g_lock);
        if (g_event.serial == e.serial) g_event.released = 1, g_event.released_ns = plat_now_ns();
        plat_mutex_unlock(&g_lock);
        rt_log("descend: event %u %s, Link y %d mm", e.serial, e.dropped ? "falls on" : "is back", mm(link.y));
    } else if (LD32(node + STAGE_STATE) == CANCEL_ARRIVED && !e.goal_logged) {
        plat_mutex_lock(&g_lock);
        if (g_event.serial == e.serial) g_event.goal_logged = 1;
        plat_mutex_unlock(&g_lock);
        rt_log("descend: event %u reached the goal without collision back (collision %d, Link y %d mm)", e.serial,
               collision, mm(link.y));
    }
    c->x[0] = r;
}

static void cancel_leave(Cpu *c) {
    uint64_t actor = node_actor(c->x[0]);
    rt_original(c);
    plat_mutex_lock(&g_lock);
    if (g_event.active && g_event.actor == actor && !g_event.released) g_event.released = 1, g_event.released_ns = plat_now_ns();
    plat_mutex_unlock(&g_lock);
    __atomic_store_n(&g_fall_ns, 0, __ATOMIC_RELEASE);
}

#ifdef RT_PATCH_PAGE

#define HOST_PROMPT_SETUP (RT_PATCH_PAGE + 0xc00)
#define HOST_PROMPT_REFRESH (RT_PATCH_PAGE + 0xc10)
#define HOST_MARKER_CAST (RT_PATCH_PAGE + 0xc20)
#define HOST_SELECTOR (RT_PATCH_PAGE + 0xc30)
#define HOST_SNAP (RT_PATCH_PAGE + 0xc40)
#define HOST_ANIMATION (RT_PATCH_PAGE + 0xc50)
#define HOST_CANCEL_COMMAND (RT_PATCH_PAGE + 0xc60)
#define HOST_RENDER_CAMERA (RT_PATCH_PAGE + 0xc70)
#define HOST_EXIT_CHECK (RT_PATCH_PAGE + 0xc80)
#define HOST_PRECHECK (RT_PATCH_PAGE + 0xc90)
#define HOST_SEARCH (RT_PATCH_PAGE + 0xca0)
#define HOST_COVER_STORE (RT_PATCH_PAGE + 0xcb0)
#define HOST_LIMIT_UPDATE (RT_PATCH_PAGE + 0xcc0)
#define HOST_LIMIT_SEARCH (RT_PATCH_PAGE + 0xcd0)
#define HOST_RISE_AHEAD (RT_PATCH_PAGE + 0xce0)
#define HOST_RISE_RATE (RT_PATCH_PAGE + 0xcf0)
#define HOST_RISE_GIVE_UP (RT_PATCH_PAGE + 0xd20)
#define HOST_RISE_GIVE_UP_INLINE (RT_PATCH_PAGE + 0xd30)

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
// game casts up from Link to find the ceiling to mark; while Ascend aims down and the probe ran during this aim, the
// cast runs from just above Link's feet to under them instead, so the marker sits on the floor Link stands on. The
// game stops searching once its answer settles, and with it the probe, so the probe's age does not count: Link cannot
// walk while Ascend aims, and the cast stays where it was. Then the displaced call.
static void marker_cast(Cpu *c) {
    uint64_t q = c->x[0], t = __atomic_load_n(&g_marker_ns, __ATOMIC_ACQUIRE), now = plat_now_ns();
    if (t && t >= __atomic_load_n(&g_aim_start_ns, __ATOMIC_ACQUIRE) && aiming(now) &&
        __atomic_load_n(&g_down, __ATOMIC_ACQUIRE)) {
        for (int i = 0; i < 3; i++) {
            ST32(q + 0x10 + 4 * i, __atomic_load_n(&g_marker[i], __ATOMIC_RELAXED));
            ST32(q + 0x1c + 4 * i, __atomic_load_n(&g_marker[3 + i], __ATOMIC_RELAXED));
            ST32(q - 0x10 + 4 * i, __atomic_load_n(&g_marker[6 + i], __ATOMIC_RELAXED));
        }
    }
    rt_call(c, g_base + MARKER_CAST_CALLEE, 8, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4], c->x[5], c->x[6],
            c->x[7]);
}

#define CALL_ON(c, fn) rt_call(c, g_base + (fn), 8, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4], c->x[5], c->x[6], c->x[7])

// main+0x215AB3C / 0x215AC5C, the selector's updatePosition (x0 the selector): for our event the ceiling height is the
// start's, so the selector does not search upward for a ceiling.
static void selector_position(Cpu *c) {
    uint64_t sel = c->x[0];
    if (sel && isnan(load_f(sel + SELECTOR_CEILING)) && resolve(node_actor(sel), sel)) {
        plat_mutex_lock(&g_lock);
        float y = g_event.start.y;
        plat_mutex_unlock(&g_lock);
        store_f(sel + SELECTOR_CEILING, y);
    }
    CALL_ON(c, SELECTOR_POSITION);
}

// main+0x1C56244 / 0x1C56B58 / 0x1C648C8, the floor snap of a travel goal (x0 actor, x1 the goal, x2 out): our target
// stays where it is (out = in, false: not snapped).
static void snap_to_floor(Cpu *c) {
    uint64_t actor = c->x[0];
    V3 in = load_v3(c->x[1]);
    plat_mutex_lock(&g_lock);
    int ours = g_event.active && g_event.actor == actor && same(in, g_event.target);
    plat_mutex_unlock(&g_lock);
    if (!ours) {
        CALL_ON(c, SNAP_TO_FLOOR);
        return;
    }
    store_v3(c->x[2], in);
    c->x[0] = 0;
}

// main+0x1C565E8, the travel stage's animation (x0 the node): while our event sinks Link (up to the preview), he keeps
// the falling pose instead of Ascend's rising one.
static void travel_animation(Cpu *c) {
    uint64_t node = c->x[0], actor = node_actor(node), player = player_of(actor);
    int keep = 0;
    if (player && (LD8(node + NODE_FLAGS) & 2)) {
        plat_mutex_lock(&g_lock);
        keep = g_event.active && g_event.actor == actor && !g_event.released &&
               LD32(node + STAGE_STATE) < MAIN_PREVIEW && same(load_v3(node + MAIN_TARGET), g_event.target);
        plat_mutex_unlock(&g_lock);
    }
    if (!keep) {
        CALL_ON(c, TRAVEL_ANIMATION);
        return;
    }
    if (!(rt_call(c, g_base + CHECK_COMMAND, 2, player, g_base + COMMAND_FALL) & 1))
        rt_call(c, g_base + PLAY_COMMAND, 5, player, (uint64_t)0, g_base + COMMAND_FALL, (uint64_t)15, (uint64_t)0);
    c->x[0] = 0;
}

// main+0x1C573EC, the cancel stage's start (x21 the player, x2 the animation command it plays): after a drop it plays
// the fall instead of the swirl. Then the displaced mov x0, x21.
static void cancel_command(Cpu *c) {
    uint64_t t = __atomic_load_n(&g_fall_ns, __ATOMIC_ACQUIRE);
    if (t && plat_now_ns() - t < ARMED_LIFE_NS && c->x[21] == __atomic_load_n(&g_fall_player, __ATOMIC_RELAXED) &&
        c->x[2] == g_base + COMMAND_SWIRL)
        c->x[2] = g_base + COMMAND_FALL;
    c->x[0] = c->x[21];
}

// main+0x1C56B00 (x0 the actor): every frame of the preview the game asks whether Link can come out where he is
// (main+0x17286A0); no answer runs its timer down, and at 0 he goes back. Our Link waits inside the slab, where that
// check says no: for our event the answer is yes once A was pressed in the preview, which then drops him.
#define EXIT_CHECK 0x17286A0ull
static void exit_check(Cpu *c) {
    uint64_t actor = c->x[0];
    plat_mutex_lock(&g_lock);
    int ours = actor && g_event.active && g_event.actor == actor && !g_event.released;
    uint64_t preview = g_event.preview_ns;
    plat_mutex_unlock(&g_lock);
    if (!ours) {
        CALL_ON(c, EXIT_CHECK);
        return;
    }
    uint64_t a = __atomic_load_n(&g_a_ns, __ATOMIC_ACQUIRE);
    c->x[0] = preview && a > preview;
}

// main+0x175C260 / 0x175C2B8 in CeilingClipper::update: the precheck (x0 the clipper; true goes on to the search) and
// the search (x3 the target out; true: found). While Descend aims, both answer with the plan: no usable way down stops
// at the precheck, so the target stays unusable with reason 0x40; a usable one is the search's target.
#define SEARCH_PRECHECK 0x175C99Cull
#define SEARCH_TARGET 0x175D0B4ull
#define PRECHECK_REASONS 0x54b8u   // the CLIPPER_REASONS bits the precheck sets when it refuses
#define NO_ASCEND_SURFACE 0x80u    // one of them: the ceiling hit is marked as not to be Ascended through
// The game's own ceiling column over the spot its search looked at (filled by the search, from the game's coarse
// ceiling data, which also knows ceilings whose collision is not loaded yet, such as a sky island a kilometre up):
// +4 x, +8 z, +0xc the ceiling's underside, +0x10 its top, +0x14 the next ceiling's underside (NaN: none). Through
// such a ceiling the face walk (top_at) finds no top; the column's top is the target when the column is over Link,
// the ceiling is over his head and within reach, and Link fits between its top and the next ceiling. The rise looks
// for the way out itself as it nears it, so the coarse height is enough.
#define SEARCH_COLUMN 0x2508ull
#define COLUMN_NEAR 1.f       // the column's centre at most this far from Link, either way
static int column_top(uint64_t search, V3 feet, V3 *spot) {
    if (!search || !mem_guest_readable(search + SEARCH_COLUMN, 0x18)) return 0;
    float x = load_f(search + SEARCH_COLUMN + 4), z = load_f(search + SEARCH_COLUMN + 8);
    float under = load_f(search + SEARCH_COLUMN + 0xc), top = load_f(search + SEARCH_COLUMN + 0x10);
    float next = load_f(search + SEARCH_COLUMN + 0x14);
    if (!(fabsf(x - feet.x) <= COLUMN_NEAR && fabsf(z - feet.z) <= COLUMN_NEAR)) return 0;
    if (!(under > feet.y + FLOOR_ABOVE && top > under && top - feet.y <= FAR_REACH)) return 0;
    if (isfinite(next) && next - top < UP_HEADROOM) return 0;
    *spot = v3(feet.x, top, feet.z);
    return 1;
}

static void search_precheck(Cpu *c) {
    if (!__atomic_load_n(&g_down, __ATOMIC_ACQUIRE)) {
        // Going up: the game's precheck, except that a ceiling the game marks as not to be Ascended through (a
        // village roof seen from its porch; the precheck's only refusal then is reason NO_ASCEND_SURFACE) is
        // allowed, and the search decides whether Link fits above it, as for any other ceiling.
        uint64_t clipper = c->x[0];
        g_through = 0;
        CALL_ON(c, SEARCH_PRECHECK);
        uint16_t why = LD16(clipper + CLIPPER_REASONS);
        if (!(c->x[0] & 1) && (why & PRECHECK_REASONS) == NO_ASCEND_SURFACE) {
            ST16(clipper + CLIPPER_REASONS, (uint16_t)(why & ~NO_ASCEND_SURFACE));
            c->x[0] = 1;
            g_through = 1;
        }
        return;
    }
    Plan *p = plan_now(c);
    c->x[0] = p && p->verdict == V_OK;
}
static void search_target(Cpu *c) {
    if (!__atomic_load_n(&g_down, __ATOMIC_ACQUIRE)) {
        // Going up: the game's search, and through a no-Ascend ceiling (search_precheck let it pass) our own spot on
        // top of it where the game's search finds none (it wants level ground; village roofs slope): the face walk's
        // top (top_at), or the game's ceiling column (column_top) when the ceiling's collision is not loaded.
        uint64_t out = c->x[3], actor = c->x[21], search = c->x[1];
        CALL_ON(c, SEARCH_TARGET);
        if ((c->x[0] & 1) || !g_through || !actor || !mem_guest_readable(actor + ACTOR_POSITION, 12)) return;
        V3 feet = load_v3(actor + ACTOR_POSITION);
        if (!g_top_ns || !same(feet, g_top_at)) {
            g_top_ok = probe_up(c, actor, &g_top);
            g_top_at = feet;
            g_top_ns = plat_now_ns();
            if (g_debug) rt_log("descend: debug up through a no-Ascend ceiling: %s %.2f", g_top_ok ? "top at" : "no top within",
                                g_top_ok ? g_top.y : feet.y + UP_REACH);
        }
        V3 spot = g_top;
        if (!g_top_ok && !column_top(search, feet, &spot)) return;
        store_v3(out, spot);
        c->x[0] = 1;
        return;
    }
    Plan *p = plan_now(c);
    if (!p || p->verdict != V_OK) {
        c->x[0] = 0;
        return;
    }
    store_v3(c->x[3], p->target);
    c->x[0] = 1;
}

// ---- the preview camera
//
// The game's render camera update (main+0xCB4208, x0 the camera) builds the view from its position (doubles +0xE8) and
// look-at (+0x110), unless an override position (+0x180) or look-at (+0x198) is non-zero: then it uses that and clears
// it. It is reached by a call at main+0xDEB138 and a tail branch at main+0xCB3FEC, both of which come here. For our
// event every camera within CAM_REACH of Link gets an override: cut to the probe's preview spot on the first preview
// frame, held there (looking at Link once he drops), and blended back once he falls on, returns or the event ends.
// The cut is not blended: the sink's swirl cover is still up until the camera leaves the slab, and a blend from the
// game's close view under Link showed a sweep through the room with Link half inside the floor.
#define RENDER_CAMERA 0xCB4208ull
#define CAM_POS 0xE8
#define CAM_LOOK 0x110
#define CAM_OVERRIDE_POS 0x180
#define CAM_OVERRIDE_LOOK 0x198
#define CAM_REACH 60.0
#define CAM_TURN_NS 200000000ull    // the turn to look at Link when he drops
#define CAM_OUT_NS 600000000ull     // the blend back to the game's camera
#define CAM_DROP_MAX_NS 3000000000ull   // a drop that never falls on hands back after this

static double smooth(uint64_t now, uint64_t since, uint64_t span) {
    if (!since || now <= since) return 0;
    double t = (double)(now - since) / (double)span;
    return t >= 1 ? 1 : t * t * (3 - 2 * t);
}

static void render_camera(Cpu *c) {
    uint64_t cam = c->x[0], now = plat_now_ns();
    plat_mutex_lock(&g_lock);
    Event e = g_event;
    V3 aimer = g_armed.origin;
    uint64_t aimed = g_armed.ns;
    plat_mutex_unlock(&g_lock);
    double pos[3], look[3];
    int readable = cam && mem_guest_readable(cam + CAM_POS, 0x18) && mem_guest_readable(cam + CAM_LOOK, 0x18) &&
                   mem_guest_readable(cam + CAM_OVERRIDE_POS, 0x30);
    if (readable) {
        memcpy(pos, (const void *)(uintptr_t)(cam + CAM_POS), sizeof pos);
        memcpy(look, (const void *)(uintptr_t)(cam + CAM_LOOK), sizeof look);
    }
    double w = 0;
    V3 link = {0};
    if (readable && e.active && e.view && e.preview_ns && e.actor && mem_guest_readable(e.actor + ACTOR_POSITION, 12)) {
        link = load_v3(e.actor + ACTOR_POSITION);
        uint64_t end = e.dropped ? (e.released ? e.released_ns : e.leave_ns + CAM_DROP_MAX_NS) : e.leave_ns;
        w = 1 - smooth(now, end, CAM_OUT_NS);
        double dx = pos[0] - link.x, dy = pos[1] - link.y, dz = pos[2] - link.z;
        if (dx * dx + dy * dy + dz * dz > CAM_REACH * CAM_REACH) w = 0;
    }
    if (w > 0) {
        double turn = e.dropped ? smooth(now, e.leave_ns, CAM_TURN_NS) : 0;
        double at[3] = {e.look.x + (link.x - e.look.x) * turn, e.look.y + (link.y + 0.9 - e.look.y) * turn,
                        e.look.z + (link.z - e.look.z) * turn};
        double eye[3] = {e.eye.x, e.eye.y, e.eye.z}, op[3], ol[3];
        for (int i = 0; i < 3; i++) op[i] = pos[i] + (eye[i] - pos[i]) * w, ol[i] = look[i] + (at[i] - look[i]) * w;
        if (op[0] == 0 && op[1] == 0 && op[2] == 0) op[0] = 1e-9;   // all zero reads as no override
        if (ol[0] == 0 && ol[1] == 0 && ol[2] == 0) ol[0] = 1e-9;
        memcpy((void *)(uintptr_t)(cam + CAM_OVERRIDE_POS), op, sizeof op);
        memcpy((void *)(uintptr_t)(cam + CAM_OVERRIDE_LOOK), ol, sizeof ol);
        if (!e.view_logged) {
            plat_mutex_lock(&g_lock);
            int first = g_event.serial == e.serial && !g_event.view_logged;
            if (first) g_event.view_logged = 1;
            plat_mutex_unlock(&g_lock);
            if (first)
                rt_log("descend: event %u preview camera at (%d, %d, %d) mm looking at (%d, %d, %d) mm", e.serial,
                       mm(e.eye.x), mm(e.eye.y), mm(e.eye.z), mm(e.look.x), mm(e.look.y), mm(e.look.z));
        }
    } else if (readable && aimed && now - aimed < AIM_RESET_NS) {
        // A camera near where Descend aims last: the player's side, for the next probe's preview spot.
        double dx = pos[0] - aimer.x, dz = pos[2] - aimer.z;
        if (dx * dx + dz * dz < 30.0 * 30.0) {
            memcpy(g_cam, pos, sizeof pos);
            __atomic_store_n(&g_cam_ns, now, __ATOMIC_RELEASE);
        }
    }
    if (g_debug && e.active) {
        uint64_t word = cover_word();
        static uint32_t was = 1;
        uint32_t bit = word ? (LD32(word) & IN_CEILING) != 0 : 2;
        if (bit != was) rt_log("descend: debug cover %u at %lld ms after the preview", bit, e.preview_ns ? (long long)(now - e.preview_ns) / 1000000 : -1);
        was = bit;
    }
    CALL_ON(c, RENDER_CAMERA);
}

// ---- the screen cover
//
// The swirl that covers the screen inside a ceiling is one render flag: bit 0x8000 of the word at +0xCA4 of the object
// at +0x128 of the game's scene singleton (the pointer at main+0x462E188). Ascend's travel sets it while the camera
// follows Link through the slab and clears it once the camera is out. A Descend drop leaves the slab into an open
// room the preview camera already shows, yet the game's camera test still finds its own (unused) camera inside the
// slab and sets the flag: 0.6 s of swirl over the fall. For a drop that store leaves the bit out. It is the store
// itself, on the game's thread, so no frame sees the bit flip and the effect and scene passes always agree (the
// built-in Descend flips it from other threads, the one-frame swirl flash). A return (B or the timeout) keeps the
// game's cover, which hides Link going back up through the slab.
static uint64_t cover_word(void) {
    uint64_t owner = follow(follow(follow(g_base, SCENE_SLOT), 0), SCENE_RENDER);
    return owner && mem_guest_readable(owner + RENDER_FLAGS, 4) ? owner + RENDER_FLAGS : 0;
}

// Our event is a drop: A in the preview, until Link falls on.
static int dropping(Event *e) {
    plat_mutex_lock(&g_lock);
    *e = g_event;
    plat_mutex_unlock(&g_lock);
    uint64_t a = __atomic_load_n(&g_a_ns, __ATOMIC_ACQUIRE);
    return e->active && !e->released && e->preview_ns && (e->dropped || (!e->leave_ns && a > e->preview_ns));
}

// main+0x1BD22D4: the camera test's store of the flags word with the bit set (str w9, [x8, #0xCA4]) becomes this call,
// which writes the word itself, without the bit during a drop.
static void cover_store(Cpu *c) {
    uint64_t word = c->x[8] + RENDER_FLAGS;
    uint32_t value = (uint32_t)c->x[9];
    Event e;
    if ((value & IN_CEILING) && dropping(&e) && !(LD32(word) & IN_CEILING)) {
        value &= ~IN_CEILING;
        plat_mutex_lock(&g_lock);
        int first = g_event.serial == e.serial && !g_event.cover_logged;
        if (first) g_event.cover_logged = 1;
        plat_mutex_unlock(&g_lock);
        if (first) rt_log("descend: event %u drop keeps the screen cover off", e.serial);
    }
    ST32(word, value);
}

__attribute__((constructor)) static void descend_register(void) {
    rt_register_host(HOST_PROMPT_SETUP, prompt_setup);
    rt_register_host(HOST_PROMPT_REFRESH, prompt_refresh);
    rt_register_host(HOST_MARKER_CAST, marker_cast);
    rt_register_host(HOST_SELECTOR, selector_position);
    rt_register_host(HOST_SNAP, snap_to_floor);
    rt_register_host(HOST_ANIMATION, travel_animation);
    rt_register_host(HOST_CANCEL_COMMAND, cancel_command);
    rt_register_host(HOST_RENDER_CAMERA, render_camera);
    rt_register_host(HOST_EXIT_CHECK, exit_check);
    rt_register_host(HOST_COVER_STORE, cover_store);
    rt_register_host(HOST_LIMIT_UPDATE, limit_update);
    rt_register_host(HOST_LIMIT_SEARCH, limit_search);
    rt_register_host(HOST_RISE_AHEAD, rise_ahead);
    rt_register_host(HOST_RISE_RATE, rise_rate);
    rt_register_host(HOST_RISE_GIVE_UP, rise_give_up);
    rt_register_host(HOST_RISE_GIVE_UP_INLINE, rise_give_up_inline);
    rt_register_host(HOST_PRECHECK, search_precheck);
    rt_register_host(HOST_SEARCH, search_target);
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
    // The game functions Descend wraps, each reached only through its vtable entry in main's data: every entry must
    // hold its function before any is replaced.
    static const struct { uint64_t slot, fn; GuestFn host; const char *name; } wrap[] = {
        {CLIPPER_VTABLE_SLOT, CLIPPER_UPDATE, clipper_update, "descend: CeilingClipper::update"},
        {RISE_UPDATE_SLOT, RISE_UPDATE, rise_update, "descend: rise stage update"},
        {RISE_RESULT_SLOT, RISE_RESULT, rise_result, "descend: rise stage result"},
        {MAIN_UPDATE_SLOT, MAIN_UPDATE, travel_update, "descend: travel stage update"},
        {CANCEL_UPDATE_SLOT, CANCEL_UPDATE, cancel_update, "descend: cancel stage update"},
        {CANCEL_LEAVE_SLOT, CANCEL_LEAVE, cancel_leave, "descend: cancel stage leave"},
    };
    uint64_t base = ldr_module(0)->base;
    g_base = base;
    for (size_t i = 0; i < sizeof wrap / sizeof *wrap; i++)
        if (LD64(base + wrap[i].slot) != base + wrap[i].fn) {
            rt_patch_disable(set);
            rt_log("descend: vtable entry main+%#llx holds %#llx, not main+%#llx (%s); DESCEND_OWN stays off",
                   (unsigned long long)wrap[i].slot, (unsigned long long)LD64(base + wrap[i].slot),
                   (unsigned long long)wrap[i].fn, wrap[i].name + 9);
            return;
        }
    int ua = rt_patch_set("descend");
    if (rt_patch_enabled(ua)) {
        rt_patch_disable(ua);
        rt_log("descend: DESCEND_OWN replaces the built-in Descend, which stays off");
    }
    for (size_t i = 0; i < sizeof wrap / sizeof *wrap; i++)
        ST64(base + wrap[i].slot, hostfn_register_observer(wrap[i].name, wrap[i].host, base + wrap[i].fn));
    __atomic_store_n(&g_text_len, (uint32_t)utf8_to_utf16(menu_text(UI_DESCEND_PROMPT), g_text, 32), __ATOMIC_RELEASE);
    const char *dbg = cfg_get("TOTK_DESCEND_DEBUG");
    g_debug = dbg && *dbg == '1';
    g_on = 1;
    rt_log("descend: on (left-stick click while aiming Ascend switches to aiming down)");
}
