// Cloth at a fixed 1/30 s step (issue #262): hair, garments and ZGW's body and outfits move at any frame rate as they
// do at 30 fps. cloth_fixed.h holds the method; this file connects it to the game.
//
// The game's clock gives Havok Cloth the real frame step (patch set cloth), but the solver projects its constraints a
// fixed number of times per call, so above 30 fps cloth was stiffer, sagged less, bounced faster and jittered.
// garments.c scales the link strength of the game's own panels for that; ZGW's meshes mix soft springs, volumes,
// local ranges and compressible links, which no scale of the strengths brings back to the 30 fps motion.
//
// The patch set clothstep sends the simulate operator's entry here (Havok Cloth 2022.1 hclSimulateOperator, its body
// found by the profiler scope "TtSimulate": 1.2.1 main+0x48f830, 1.4.3 main+0x1511fe0, the same code). x0 operator:
// +0x48 the simulation's index. x1 context: +0x10 the cloth instance: +0x30 its transform sets, +0x40 its simulations.
// The simulation:
//   +0x18 data: +0x48 particle count, +0x50 / +0x58 the pinned particles, +0x60 normals wanted, +0x88 / +0x90 the
//         constraint sets, +0xa8 the map from body bones to collision shapes, +0x10c the transform that carries the
//         motion transfer
//   +0x20 / +0x30 positions now and before (their difference is the speed, in units of a substep)
//   +0x50 the substep that difference is for, +0x54 the damping factor of one substep
//   +0x190 frame step, +0x194 substep, +0x1e8 collision shapes, +0x2c8 motion transfer on
//   +0x2d0 / +0x2e0 replacements for the two maps in the data, when set
// Local range, transition and anti-pinch constraints hold particles near a reference mesh skinned to the frame's body.
// It has to stand at the instant the step ends at, like the pins: left at the frame's pose it drags the cloth back by
// the distance the body covers in the rest of the step (ZGW's body meshes allow 1 to 3 cm). They read it from the
// instance's buffers (+0x20): the set names a buffer, whose +0x110 names the one that holds the positions: +0x18 the
// vertices, +0x24 their stride, +0x90 the matrix to the world.
// Wind and the other cloth actions are called by the body with the step they cover, so they follow the fixed step.
#include "cloth_fixed.h"
#include "cloth_step.h"
#include "garments.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"
#if __has_include("patches.h")
#include "patches.h"
#endif

enum { CLOTHS = 512, MAX_PARTICLES = 4096, MAX_PINS = 1024, MAX_BONES = 128, MAX_SETS = 8, MAX_MATRICES = 2048,
       MAX_BUFFERS = 32, MAX_REFERENCES = 4, MAX_VERTICES = 8192, BUFFER_SIZE = 0x140 };
#define IDLE_NS 250000000ull      // a cloth not stepped for this long starts over: its body has moved on
#define FORGET_NS 5000000000ull   // its slot may go to another cloth

typedef struct {
    uint64_t sim;
    uint64_t used_ns;
    int busy;
    ClothFixed state;
    // Copies of the instance's transform sets for the solver's call. Kept here, not per thread: a guest thread is a
    // fiber and may change places with another inside the call.
    CfVec *matrices;
    size_t room;
    uint8_t object[MAX_SETS][0x40];
    uint64_t list[MAX_SETS];
    CfVec *track;                                  // the values cf_frame extrapolates for the solver
    size_t track_room;
    uint16_t vertex[MAX_VERTICES];                 // the reference vertices the constraints read, by buffer
    uint8_t *mesh[MAX_REFERENCES];                 // copies of the reference buffers for the solver's call
    size_t mesh_room[MAX_REFERENCES];
    uint8_t buffer[MAX_REFERENCES][BUFFER_SIZE];
    uint64_t buffers[MAX_BUFFERS];
    ClothKick kick;
} ClothSlot;

static ClothSlot slots[CLOTHS];
static atomic_flag slots_lock = ATOMIC_FLAG_INIT;
static uint64_t simulate_body, update_normals;
static uint64_t apply_local_range, apply_transition, apply_anti_pinch, apply_bone_planes;

static ClothSlot *slot_take(uint64_t sim, uint64_t now_ns) {
    ClothSlot *found = NULL, *spare = NULL;
    while (atomic_flag_test_and_set_explicit(&slots_lock, memory_order_acquire)) {}
    unsigned start = (unsigned)((sim >> 4) * 2654435761u) % CLOTHS;
    for (unsigned i = 0; i < 32 && !found; i++) {
        ClothSlot *s = &slots[(start + i) % CLOTHS];
        if (s->sim == sim) found = s;
        else if (!spare && !s->busy && (!s->sim || now_ns - s->used_ns > FORGET_NS)) spare = s;
    }
    if (!found && spare) {
        found = spare;
        found->sim = sim;
        found->state.valid = 0;
        found->kick.pins = 0;
    }
    if (found && found->busy) found = NULL;
    if (found) {
        if (now_ns - found->used_ns > IDLE_NS) found->state.valid = 0, found->kick.pins = 0;
        found->busy = 1;
        found->used_ns = now_ns;
    }
    atomic_flag_clear_explicit(&slots_lock, memory_order_release);
    return found;
}

static void slot_give(ClothSlot *s) {
    while (atomic_flag_test_and_set_explicit(&slots_lock, memory_order_acquire)) {}
    s->busy = 0;
    atomic_flag_clear_explicit(&slots_lock, memory_order_release);
}

typedef struct { unsigned set, bone; } BoneRef;
typedef struct { unsigned index, first, count, last; } MeshRef;   // buffer; its part of the slot's vertex list; highest
typedef struct {
    Cpu *cpu;
    ClothSlot *slot;
    uint64_t op, context, instance, sim;
    unsigned refs;
    BoneRef ref[MAX_BONES];
    unsigned meshes, vertices;
    MeshRef mesh[MAX_REFERENCES];
} Solve;

static float load_float(uint64_t a) {
    float f;
    memcpy(&f, (const void *)(uintptr_t)a, sizeof f);
    return f;
}

// The matrix of one bone in the instance's transform sets, NULL when the map does not fit them.
static const CfVec *bone_matrix(uint64_t instance, BoneRef r) {
    uint64_t sets = LD64(instance + 0x30);
    if (!sets || r.set >= LD32(instance + 0x38) || r.set >= MAX_SETS) return NULL;
    uint64_t set = LD64(sets + 8*(uint64_t)r.set);
    uint64_t matrices = set ? LD64(set + 0x18) : 0;
    unsigned count = matrices ? LD32(set + 0x20) : 0;
    return r.bone < count && count <= MAX_MATRICES ? (const CfVec *)(uintptr_t)(matrices + 64*(uint64_t)r.bone) : NULL;
}

static void add_ref(Solve *s, int set, int bone) {
    BoneRef r = {(unsigned)set, (unsigned)bone};
    if (set < 0 || bone < 0 || s->refs >= MAX_BONES || !bone_matrix(s->instance, r)) return;
    for (unsigned i = 0; i < s->refs; i++)
        if (s->ref[i].set == r.set && s->ref[i].bone == r.bone) return;
    s->ref[s->refs++] = r;
}

// Adds the reference vertices of one constraint set: `count` elements of `stride` bytes with the vertex at +2.
static int add_vertices(Solve *s, int named, uint64_t element, unsigned count, unsigned stride) {
    uint64_t buffers = LD64(s->instance + 0x20);
    unsigned total = LD32(s->instance + 0x28);
    if (!count) return 1;
    if (!buffers || !element || total > MAX_BUFFERS || named < 0 || (unsigned)named >= total) return 0;
    uint64_t buffer = LD64(buffers + 8*(uint64_t)named);
    unsigned index = buffer ? LD32(buffer + 0x110) : total;
    if (index >= total || !(buffer = LD64(buffers + 8*(uint64_t)index)) || !LD64(buffer + 0x18) ||
        LD8(buffer + 0x24) < 12) return 0;
    for (unsigned i = 0; i < s->meshes; i++)
        if (s->mesh[i].index == index && i + 1 != s->meshes) return 0;   // one run of the list per buffer
    if (!s->meshes || s->mesh[s->meshes-1].index != index) {
        if (s->meshes == MAX_REFERENCES) return 0;
        s->mesh[s->meshes++] = (MeshRef){.index = index, .first = s->vertices};
    }
    MeshRef *m = &s->mesh[s->meshes-1];
    uint16_t *list = s->slot->vertex;
    uint64_t seen[65536/64];
    memset(seen, 0, sizeof seen);
    for (unsigned i = 0; i < m->count; i++) seen[list[m->first+i] >> 6] |= 1ull << (list[m->first+i] & 63);
    for (unsigned i = 0; i < count; i++) {
        unsigned v = LD16(element + (uint64_t)stride*i + 2);
        if (seen[v >> 6] >> (v & 63) & 1) continue;
        if (s->vertices == MAX_VERTICES) return 0;
        seen[v >> 6] |= 1ull << (v & 63);
        list[s->vertices++] = (uint16_t)v;
        m->count++;
        if (v > m->last) m->last = v;
    }
    return 1;
}

// What the constraint sets read of the body: reference vertices and the bones of the bone planes.
static int find_constraint_refs(Solve *s, uint64_t data) {
    uint64_t sets = LD64(data + 0x88);
    unsigned count = LD32(data + 0x90);
    if (!sets) return 1;
    if (count > 256) return 0;
    for (unsigned i = 0; i < count; i++) {
        uint64_t set = LD64(sets + 8*(uint64_t)i);
        if (!set) continue;
        uint64_t apply = LD64(LD64(set) + 0x38), element = LD64(set + 0x28);
        unsigned n = LD32(set + 0x30);
        if (apply == apply_local_range) {
            if (!add_vertices(s, (int)LD32(set + 0x68), element, n, 16)) return 0;
        } else if (apply == apply_transition) {
            if (!add_vertices(s, (int)LD32(set + 0x48), element, n, 16)) return 0;
        } else if (apply == apply_anti_pinch) {
            if (!add_vertices(s, (int)LD32(set + 0x44), element, n, 4)) return 0;
        } else if (apply == apply_bone_planes) {
            for (unsigned k = 0; k < n; k++) add_ref(s, (int)LD32(set + 0x38), LD16(element + 32*(uint64_t)k + 0x12));
        }
    }
    return 1;
}

// The body transforms the step reads: the collision shapes' bones and the motion transfer's.
static void find_refs(Solve *s) {
    uint64_t data = LD64(s->sim + 0x18);
    if (LD8(s->sim + 0x2c8)) {
        uint64_t map = LD64(s->sim + 0x2d0);
        if (!map) map = data + 0x10c;
        add_ref(s, (int)LD32(map), (int)LD32(map + 4));
    }
    uint64_t map = LD64(s->sim + 0x2e0);
    if (!map) map = data + 0xa8;
    int set = (int)LD32(map), count = (int)LD32(s->sim + 0x1e8);
    uint64_t bones = LD64(map + 8);
    for (int i = 0; set >= 0 && bones && i < count; i++) add_ref(s, set, (int)LD32(bones + 4*(uint64_t)i));
}

// Loose cloth. The kick reads the pins' new places, which the solver's step starts from. A cloth
// nobody loosens forgets them.
static void loose_kick(ClothSlot *slot, uint64_t sim, float loose) {
    if (!(loose > 0.f)) { slot->kick.pins = 0; return; }
    uint64_t data = LD64(sim + 0x18);
    cloth_kick(&slot->kick, (const float (*)[4])(uintptr_t)LD64(sim + 0x20), (float (*)[4])(uintptr_t)LD64(sim + 0x30),
               LD32(sim + 0x28), (const uint16_t *)(uintptr_t)LD64(data + 0x50), LD32(data + 0x58), load_float(sim + 0x190),
               load_float(sim + 0x50), loose);
}

// Runs the operator's body over one fixed step. The transform sets belong to the model, so the extrapolated ones go
// into copies that only this call sees.
static void solve_step(void *context, const CfVec *track) {
    Solve *s = context;
    ClothSlot *slot = s->slot;
    uint64_t sets = LD64(s->instance + 0x30);
    unsigned count = LD32(s->instance + 0x38);
    int swapped = 0;
    if (s->refs && count <= MAX_SETS) {
        size_t total = 0;
        for (unsigned i = 0; i < count; i++) {
            uint64_t set = LD64(sets + 8*(uint64_t)i);
            total += set ? LD32(set + 0x20) : 0;
        }
        if (total <= MAX_MATRICES && slot->room < total) {
            plat_aligned_free(slot->matrices);
            slot->matrices = plat_aligned_alloc(total * 64, 64);
            slot->room = slot->matrices ? total : 0;
        }
        if (total && slot->room >= total) {
            CfVec *out = slot->matrices;
            for (unsigned i = 0; i < count; i++) {
                uint64_t set = LD64(sets + 8*(uint64_t)i);
                slot->list[i] = set;
                if (!set || !LD64(set + 0x18)) continue;
                unsigned n = LD32(set + 0x20);
                memcpy(slot->object[i], (const void *)(uintptr_t)set, sizeof slot->object[i]);
                memcpy(out, (const void *)(uintptr_t)LD64(set + 0x18), n * 64u);
                for (unsigned k = 0; k < s->refs; k++) {
                    if (s->ref[k].set != i) continue;
                    CfVec *m = out + 4*s->ref[k].bone;
                    for (int a = 0; a < 3; a++) {   // the extrapolated axes keep their length
                        CfVec v = track[4*k + a];
                        float now = cf_dot(m[a], m[a]), next = cf_dot(v, v);
                        if (next > 1.e-12f) m[a] = v * sqrtf(now / next);
                    }
                    m[3] = track[4*k + 3];
                }
                uint64_t at = (uint64_t)(uintptr_t)out;
                memcpy(slot->object[i] + 0x18, &at, 8);
                slot->list[i] = (uint64_t)(uintptr_t)slot->object[i];
                out += 4*(size_t)n;
            }
            ST64(s->instance + 0x30, (uint64_t)(uintptr_t)slot->list);
            swapped = 1;
        }
    }

    uint64_t buffers = LD64(s->instance + 0x20);
    if (s->meshes) {
        memcpy(slot->buffers, (const void *)(uintptr_t)buffers, 8u * LD32(s->instance + 0x28));
        const CfVec *at = track + 4*s->refs;
        for (unsigned i = 0; i < s->meshes; i++) {
            const MeshRef *m = &s->mesh[i];
            uint64_t buffer = LD64(buffers + 8*(uint64_t)m->index);
            unsigned stride = LD8(buffer + 0x24);
            memcpy(slot->buffer[i], (const void *)(uintptr_t)buffer, BUFFER_SIZE);
            memcpy(slot->mesh[i], (const void *)(uintptr_t)LD64(buffer + 0x18), (size_t)m->last*stride + 16);
            memcpy(slot->buffer[i] + 0x90, at, 64);
            at += 4;
            for (unsigned k = 0; k < m->count; k++)
                memcpy(slot->mesh[i] + (size_t)slot->vertex[m->first+k]*stride, at++, 12);
            uint64_t copy = (uint64_t)(uintptr_t)slot->mesh[i];
            memcpy(slot->buffer[i] + 0x18, &copy, 8);
            slot->buffers[m->index] = (uint64_t)(uintptr_t)slot->buffer[i];
        }
        ST64(s->instance + 0x20, (uint64_t)(uintptr_t)slot->buffers);
    }

    float frame = load_float(s->sim + 0x190), sub = load_float(s->sim + 0x194);
    float unit = load_float(s->sim + 0x50), damping = load_float(s->sim + 0x54);
    float fixed = CF_STEP, fixed_sub = CF_STEP * (sub / frame), fixed_damping = damping;
    if (damping > 0.f && damping < 1.f && unit > 0.f) fixed_damping = powf(damping, fixed_sub / unit);
    memcpy((void *)(uintptr_t)(s->sim + 0x190), &fixed, 4);
    memcpy((void *)(uintptr_t)(s->sim + 0x194), &fixed_sub, 4);
    memcpy((void *)(uintptr_t)(s->sim + 0x50), &fixed_sub, 4);
    memcpy((void *)(uintptr_t)(s->sim + 0x54), &fixed_damping, 4);
    loose_kick(slot, s->sim, garment_loose(s->context));
    rt_call(s->cpu, simulate_body, 2, s->op, s->context);
    memcpy((void *)(uintptr_t)(s->sim + 0x190), &frame, 4);
    memcpy((void *)(uintptr_t)(s->sim + 0x194), &sub, 4);
    memcpy((void *)(uintptr_t)(s->sim + 0x50), &unit, 4);
    memcpy((void *)(uintptr_t)(s->sim + 0x54), &damping, 4);
    if (swapped) ST64(s->instance + 0x30, sets);
    if (s->meshes) ST64(s->instance + 0x20, buffers);
}

// The values the solver needs at the end of its step: 4 vectors per bone, then per reference buffer its matrix and
// its vertices, which stay in the buffer's own space. Returns how many, 0 without memory.
static unsigned gather_track(Solve *s) {
    ClothSlot *slot = s->slot;
    unsigned count = 4*s->refs + 4*s->meshes + s->vertices;
    if (slot->track_room < count + 1) {
        plat_aligned_free(slot->track);
        slot->track = plat_aligned_alloc((count + 1) * sizeof *slot->track, 64);
        slot->track_room = slot->track ? count + 1 : 0;
        if (!slot->track) return 0;
    }
    CfVec *at = slot->track;
    for (unsigned i = 0; i < s->refs; i++, at += 4) memcpy(at, bone_matrix(s->instance, s->ref[i]), 64);
    for (unsigned i = 0; i < s->meshes; i++) {
        const MeshRef *m = &s->mesh[i];
        uint64_t buffer = LD64(LD64(s->instance + 0x20) + 8*(uint64_t)m->index), vertices = LD64(buffer + 0x18);
        unsigned stride = LD8(buffer + 0x24);
        size_t size = (size_t)m->last*stride + 16;
        if (slot->mesh_room[i] < size) {
            plat_aligned_free(slot->mesh[i]);
            slot->mesh[i] = plat_aligned_alloc(size, 64);
            slot->mesh_room[i] = slot->mesh[i] ? size : 0;
            if (!slot->mesh[i]) return 0;
        }
        memcpy(at, (const void *)(uintptr_t)(buffer + 0x90), 64);
        at += 4;
        for (unsigned k = 0; k < m->count; k++, at++) {
            *at = (CfVec){0};
            memcpy(at, (const void *)(uintptr_t)(vertices + (uint64_t)slot->vertex[m->first+k]*stride), 12);
        }
    }
    return count + 1;
}

static int simulate_fixed(Cpu *c) {
    Solve s = {.cpu = c, .op = c->x[0], .context = c->x[1]};
    s.instance = LD64(s.context + 0x10);
    s.sim = LD64(LD64(s.instance + 0x40) + 8*(uint64_t)LD32(s.op + 0x48));
    if (garment_flowing(s.context)) return 0;   // tuned on the frame's own step, against the frame's own legs
    uint64_t data = LD64(s.sim + 0x18), now = LD64(s.sim + 0x20), prev = LD64(s.sim + 0x30);
    uint64_t pin = LD64(data + 0x50);
    unsigned n = LD32(s.sim + 0x28), pins = LD32(data + 0x58);
    float dt = load_float(s.sim + 0x190), sub = load_float(s.sim + 0x194), unit = load_float(s.sim + 0x50);
    if (!now || !prev || now == prev || !n || n > MAX_PARTICLES || LD32(s.sim + 0x38) != n || pins >= n ||
        pins > MAX_PINS || (pins && !pin) || !LD32(s.sim + 0x178) || sub != unit) return 0;
    for (unsigned i = 0; i < pins; i++) if (LD16(pin + 2*(uint64_t)i) >= n) return 0;
    ClothSlot *slot = slot_take(s.sim, plat_now_ns());
    if (!slot) return 0;

    s.slot = slot;
    find_refs(&s);
    unsigned tracks = find_constraint_refs(&s, data) ? gather_track(&s) : 0;
    int done = 0;
    if (tracks) done = cf_frame(&slot->state, (CfVec *)(uintptr_t)now, (CfVec *)(uintptr_t)prev, n,
                                (const uint16_t *)(uintptr_t)pin, pins, slot->track, tracks - 1, dt, sub, solve_step, &s);
    else slot->state.valid = 0;
    slot_give(slot);
    if (done && LD8(data + 0x60)) rt_call(c, update_normals, 1, s.sim);   // of the drawn particles
    return done;
}

// The operator returns 0 (done).
void f_7003adfb60(Cpu *c) {
    uint64_t op = c->x[0], context = c->x[1];
    if (simulate_fixed(c)) c->x[0] = 0;
    else {
        uint64_t instance = LD64(context + 0x10);
        uint64_t sim = LD64(LD64(instance + 0x40) + 8*(uint64_t)LD32(op + 0x48));
        float amount = garment_loose(context);
        ClothSlot *slot = amount > 0.f ? slot_take(sim, plat_now_ns()) : NULL;
        if (slot) {
            uint64_t data = LD64(sim + 0x18);
            if (LD64(sim + 0x20) && LD64(sim + 0x30) && LD64(sim + 0x20) != LD64(sim + 0x30) && LD64(data + 0x50) &&
                LD32(sim + 0x38) == LD32(sim + 0x28)) loose_kick(slot, sim, amount);
            slot_give(slot);
        }
        c->x[0] = rt_call(c, simulate_body, 2, op, context);
    }
}
void f_700472bb60(Cpu *c) { f_7003adfb60(c); }

void cloth_fixed_init(void) {
#ifdef RT_PATCH_PAGE
    if (rt_game_version != 121 && rt_game_version != 143) return;
    simulate_body = MOD_MAIN_BASE + (rt_game_version == 143 ? 0x1511fe0 : 0x48f830);
    update_normals = MOD_MAIN_BASE + (rt_game_version == 143 ? 0x1452ae0 : 0x3d0860);
    apply_local_range = MOD_MAIN_BASE + (rt_game_version == 143 ? 0x1460890 : 0x3de470);
    apply_transition = MOD_MAIN_BASE + (rt_game_version == 143 ? 0x145a860 : 0x3d8440);
    apply_anti_pinch = MOD_MAIN_BASE + (rt_game_version == 143 ? 0x15108c0 : 0x48e110);
    apply_bone_planes = MOD_MAIN_BASE + (rt_game_version == 143 ? 0x145f7d0 : 0x3dd3b0);
    rt_register_host(RT_PATCH_PAGE + 0xb60, rt_game_version == 143 ? f_7003adfb60 : f_700472bb60);
#endif
}
