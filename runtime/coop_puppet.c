#include "coop_hooked.h"
#include "coop_puppet.h"

#include <math.h>
#include <string.h>

#include "coop_math.h"
#include "host.h"

// Posing: the game's animation writes a model's bones each frame; the last moment before its matrices are made is hooked
// (coop_hooks.c, job threads), and there a puppet's bones are written over.

int slot_of(int id) { return id >= 0 && id < COOP_PLAYERS ? id % SLOTS : -1; }
int id_of(int slot) { return slot ? slot : coop_player_seen(4) ? 4 : 0; }

#define PUPPET_FAR_M 1500.0f    // farther from this Link: none
#define PUPPET_WAIT_S 6.0       // not made by then: asked for again
enum { BONES_MOST = 1024 };

static const char *const kPuppetKind[PUPPET_KINDS] = {"figure", "horse", "glider"};
Puppet g_puppet[PUPPET_KINDS][SLOTS];
static uint8_t g_figure_bones[SLOTS][2][BONES_MOST * BONE_SIZE], g_horse_bones[SLOTS][2][HORSE_BONES * BONE_SIZE],
               g_glider_bones[SLOTS][2][GLIDER_BONES * BONE_SIZE];
static uint8_t *puppet_bones(int kind, int slot, uint32_t side) {
    return kind == PUPPET_FIGURE ? g_figure_bones[slot][side] : kind == PUPPET_HORSE ? g_horse_bones[slot][side] : g_glider_bones[slot][side];
}
static int bones_room(int kind) { return kind == PUPPET_FIGURE ? BONES_MOST : kind == PUPPET_HORSE ? HORSE_BONES : GLIDER_BONES; }
uint64_t puppet_actor(int kind, int slot) { return __atomic_load_n(&g_puppet[kind][slot].actor, __ATOMIC_RELAXED); }   // any thread

// ---- parts of an actor

uint64_t coop_steps(uint64_t a, const uint32_t *step, int n) {
    for (int i = 0; i < n; i++)
        if (!a || !coop_object(a = coop_get64(a + step[i]))) return 0;
    return a;
}
int model_bones(uint64_t model, Bones *b) {
    uint16_t n = 0;
    b->unit = STEPS(model, 0x40, 0xe8), b->skeleton = STEPS(b->unit, 0x110), b->bone = STEPS(b->skeleton, 0x18);
    uint64_t file = 0;
    if (!b->bone || !(file = coop_get64(b->skeleton)) || !coop_get(file + 0x38, &n, 2)) return 0;
    return b->n = n, n > 0;
}

// ---- making and deleting

void puppet_drop(Cpu *c, int kind, int slot, const char *why) {
    Puppet *p = &g_puppet[kind][slot];
    __atomic_store_n(&p->posed, 0, __ATOMIC_RELEASE);
    if (p->watch) coop_order_drop(c, &p->watch);
    if (p->actor) {
        rt_log("peer: player %d's %s 0x%llx removed (%s)", id_of(slot), kPuppetKind[kind], (unsigned long long)p->actor, why);
        if (coop_ref(&p->ref)) coop_thing_remove(c, p->actor);
    }
    uint32_t side = p->side;
    __atomic_store_n(&p->actor, 0, __ATOMIC_RELAXED);
    memset(p, 0, sizeof *p), p->side = side;
}
int puppet_gone(int kind, int slot) {   // the game itself deleted it
    const Puppet *p = &g_puppet[kind][slot];
    return p->actor && !coop_ref(&p->ref);
}
// The puppet, made when there is none: 1 once it stands. `with`: what it looks like.
int puppet_stands(Cpu *c, int kind, int slot, const char *name, const CoopBody *b, double t, const CoopSetting *with, int n) {
    Puppet *p = &g_puppet[kind][slot];
    if (p->actor) return 1;
    if (p->watch) {
        uint64_t a = coop_order_ready(c, &p->watch);
        if (a && a != COOP_ORDER_FAILED) {
            coop_ref_set(&p->ref, a);
            __atomic_store_n(&p->actor, a, __ATOMIC_RELAXED);
            rt_log("peer: player %d's %s is 0x%llx (%s)", id_of(slot), kPuppetKind[kind], (unsigned long long)a, name);
            return 1;
        }
        if (a) p->asked = 0;   // failed: again at once
        else if (t - p->asked > PUPPET_WAIT_S) {
            coop_order_drop(c, &p->watch), p->asked = 0;
            rt_log("peer: player %d's %s was not made in %.0f s: asked for again", id_of(slot), kPuppetKind[kind], PUPPET_WAIT_S);
        }
    } else if (!p->asked || t - p->asked > PUPPET_WAIT_S) {
        p->asked = t;
        coop_thing_order(c, name, &(CoopSpot){{b->pos[0], b->pos[1], b->pos[2]}, {b->rot[0], b->rot[1], b->rot[2], b->rot[3]}}, with, n, &p->watch);
    }
    return 0;
}
int near_enough(const float pos[3], const float me[3]) {
    return hypotf(hypotf(pos[0] - me[0], pos[1] - me[1]), pos[2] - me[2]) < PUPPET_FAR_M;
}
void puppet_place(Cpu *c, int kind, int slot, const CoopBody *b) {
    CoopSpot at;
    float turn[9];
    memcpy(at.p, b->pos, 12), memcpy(at.q, b->rot, 16);
    if (coop_thing_put(c, g_puppet[kind][slot].actor, &at)) return;
    quat_to_matrix(b->rot, turn), coop_actor_write(g_puppet[kind][slot].actor, b->pos, turn);   // no bodies: the actor alone
}

// ---- posing

// Its owner's bones over the model's own, for the hook: a bone keeps its flags but those that promise it does not turn or move.
// Bone 0 is the actor's place, not the pose's. map: which of the model's bones each of the owner's is (NULL: the same);
// stretch 0: the owner's bone lengths too; else the model keeps its own, and only its hip moves, that much as the owner's.
void puppet_pose(int kind, int slot, const CoopBody *b, const int16_t *map, float stretch) {
    Puppet *p = &g_puppet[kind][slot];
    static const float one[4] = {1, 1, 1, 0};
    Bones own;
    if (!model_bones(p->model, &own) || own.n > bones_room(kind)) return;
    uint32_t side = p->side ^ 1;
    uint8_t *to = puppet_bones(kind, slot, side);
    if (!coop_get(own.bone, to, (size_t)own.n * BONE_SIZE)) return;
    for (int i = 1; i < b->bones; i++) {
        int j = map ? map[i] : i;
        if (j < 1 || j >= own.n) continue;
        uint8_t *e = to + j * BONE_SIZE;
        const float *from = b->bone[i];
        uint32_t flags;
        float m[9];
        memcpy(&flags, e, 4), flags &= 0xf0ffffff, memcpy(e, &flags, 4);
        memcpy(e + 0x10, one, 16);
        quat_to_matrix(from, m);
        for (int a = 0; a < 3; a++) memcpy(e + 0x20 + 0x10 * a, (float[4]){m[a], m[3 + a], m[6 + a], 0}, 16);
        if (!stretch) memcpy(e + 0x50, from + 4, 12);
        else if (i == 1) memcpy(e + 0x50, (float[3]){from[4] * stretch, from[5] * stretch, from[6] * stretch}, 12);
    }
    __atomic_store_n(&p->bones, (uint32_t)own.n, __ATOMIC_RELAXED);
    __atomic_store_n(&p->side, side, __ATOMIC_RELEASE);
    __atomic_store_n(&p->posed, p->model, __ATOMIC_RELEASE);
}
// The hook, for every model of the game (coop_hooks.c, job threads).
void coop_puppet_matrices(uint64_t model) {
    if (!model) return;
    for (int kind = 0; kind < PUPPET_KINDS; kind++)
        for (int slot = 0; slot < SLOTS; slot++) {
            Puppet *p = &g_puppet[kind][slot];
            if (__atomic_load_n(&p->posed, __ATOMIC_ACQUIRE) != model) continue;
            const uint8_t *from = puppet_bones(kind, slot, __atomic_load_n(&p->side, __ATOMIC_ACQUIRE));
            Bones b;
            if (!model_bones(model, &b) || (uint32_t)b.n != __atomic_load_n(&p->bones, __ATOMIC_RELAXED)) return;
            coop_put(b.bone + BONE_SIZE, from + BONE_SIZE, (size_t)(b.n - 1) * BONE_SIZE);
            uint16_t flags;
            if (coop_get(b.unit + 0x12, &flags, 2)) flags |= 0x100, coop_put(b.unit + 0x12, &flags, 2);   // its matrices are to be made
            return;
        }
}

// ---- hanging one actor from another's bone, as the game hangs Link from a saddle and a glider from Link

// The bind component: the link to what it hangs from at 0x70, the bone's name in the buffer at [0x88] (its size at 0x90), the
// bone found at 0x38 (-1: look for it), the place there at 0x40 (3x4), on with bit 0 of 0x1a4.
void bind_bone(uint64_t bind, const char *bone) {
    uint64_t text = 0;
    uint32_t room = 0, search = 0xffffffff;
    size_t n = strlen(bone) + 1;
    if ((text = coop_get64(bind + 0x88)) >= bind && text < bind + 0x200 && coop_get(bind + 0x90, &room, 4) && room >= n) coop_put(text, bone, n);
    coop_put(bind + 0x38, &search, 4);
}
void bind_to(Cpu *c, uint64_t bind, const CoopRef *to, const char *bone) {
    static struct { uint64_t zero, data; uint32_t id; uint8_t flag, pad[3]; } link;
    memset(&link, 0, sizeof link), link.data = to->data, link.id = to->id;
    rt_call(c, 0x70001b0614ull, 3, bind + 0x70, (uint64_t)(uintptr_t)&link, (uint64_t)0);
    bind_bone(bind, bone);
    uint8_t on;
    if (coop_get(bind + 0x1a4, &on, 1)) on |= 1, coop_put(bind + 0x1a4, &on, 1);
}
// What hangs is placed right only when the other was done first that frame: the game's list of such pairs. 0: there is none.
int done_first(Cpu *c, uint64_t first, uint64_t then, int on) {
    uint64_t list = STEPS(0x7000000000ull, 0x3ad6d80);
    if (list) rt_call(c, on ? 0x70005b811cull : 0x7000baeb7cull, 3, list, first, then);
    return list != 0;
}
