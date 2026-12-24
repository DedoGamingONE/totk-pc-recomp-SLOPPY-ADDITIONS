// Horses and gliders. Each player's stay their own; the others see a puppet (coop_puppet.h) of the horse a player rides or has
// out, with its coat and tack, its rider on the saddle and the reins in their hands, and of the glider they hang from. All on the
// game's thread unless said.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_hooked.h"
#include "coop_math.h"
#include "coop_puppet.h"
#include "host.h"

#define MAIN 0x7000000000ull

// ---- this game's horse, for the others

// A horse's own component: its colour at 0x20, its feet at 0x24. Only horses with the common skeleton are shown (not the skeletal
// horse or the Lord of the Mountain).
static uint64_t horse_part(uint64_t a) { return coop_actor_part(a, 0x2d0); }
static int horse_drawn(uint64_t a, Bones *b) { return horse_part(a) && model_bones(actor_body(a), b) && b->n == HORSE_BONES; }
static uint64_t horse_ridden(uint64_t link) {   // the rider component: 1 at 0x38 while he rides, what he rides at 0x20
    uint64_t rider = coop_actor_part(link, 0x410);
    uint32_t state = 0;
    return rider && coop_get(rider + 0x38, &state, 4) && state == 1 ? coop_linked(rider + 0x20) : 0;
}
static uint64_t horse_taken_out(Cpu *c) {   // the stable's horse that is out now: the scene's system 21 knows
    uint64_t scene = STEPS(MAIN, 0x3add238, 0x1e8), system = STEPS(scene, 0x58, 21 * 8), table = STEPS(system, 0), as = 0;
    int32_t n = 0;
    if (!table || !(as = coop_get64(table)) || !coop_get(scene + 0x50, &n, 4) || n <= 21) return 0;   // as: its cast to the type asked for
    uint64_t kind = rt_call(c, 0x7000c1eb70ull, 0), manager = rt_call(c, as, 2, system, kind);
    return coop_object(manager) ? coop_linked(manager + 0x98) : 0;
}
// Tests, with TOTK_COOP_ECHO=1: TOTK_COOP_HORSE_TEST=<actor>[@<seconds>] makes a horse 4 m beside Link and counts it as his;
// TOTK_COOP_HORSE_RIDE=1 shows it ridden.
static uint64_t horse_test(Cpu *c, const float me[3], double t) {
    static CoopRef horse;
    static uint64_t watch;
    static double due;
    static char name[48];
    const char *want = cfg_get("TOTK_COOP_HORSE_TEST");
    if (!want || !*want) return 0;
    if (!due) {
        size_t n = strcspn(want, "@");
        snprintf(name, sizeof name, "%.*s", (int)n, want), due = t + (want[n] ? atof(want + n + 1) : 20);
    }
    if (watch) {
        uint64_t a = coop_order_ready(c, &watch);
        if (a && a != COOP_ORDER_FAILED) coop_ref_set(&horse, a);
    } else if (due > 0 && t >= due) {
        due = -1;
        static const CoopSetting tack[] = {{"EquipmentUser_Accessory2", "GameRomHorseReins_01", 0}, {"EquipmentUser_Accessory3", "GameRomHorseSaddle_01", 0}};
        coop_thing_order(c, name, &(CoopSpot){{me[0] + 4, me[1], me[2]}, {0, 0, 0, 1}}, tack, 2, &watch);
    }
    return coop_ref(&horse) ? horse.actor : 0;
}

// The reins hang from four places, 0xc0 bytes each: 0 and 1 their ends on the horse, 2 and 3 in the rider's left and right hand.
// Each begins with its link (the number at 0x10, -1 none) and has the bone it found at 0x50.
enum { REIN = 0xc0 };
static uint64_t reins_ends(uint64_t reins) {
    uint64_t bind = actor_bind(reins), ends = 0;
    uint32_t mode[3];
    return bind && coop_get(bind + 0x1a0, mode, sizeof mode) && mode[0] == 5 && mode[2] >= 4 && coop_object(ends = coop_get64(bind + 0x1b0)) ? ends : 0;
}
enum { MANE, REINS, SADDLE };
static const uint32_t kTackAt[3] = {0x188, 0x1a0, 0x1b8};   // their links in the horse's gear

static int horse_look(Cpu *c, uint64_t horse, uint64_t link, int ridden, int test, CoopHorseLook *l) {
    static uint64_t asked;
    static int nature;
    uint64_t part = horse_part(horse), eu = actor_eu(horse), reins = 0;
    memset(l, 0, sizeof *l), l->hands = -1;
    if (!part || !eu || !coop_actor_name(horse, l->name) || !coop_get(part + 0x20, &l->color, 4) || !coop_get(part + 0x24, &l->foot, 4)) return 0;
    if (horse != asked) asked = horse, nature = (int)(uint32_t)rt_call(c, 0x7000b1eaa8ull, 1, part);
    l->nature = nature, l->ridden = ridden || test;
    for (int i = 0; i < 3; i++) {
        uint64_t a = coop_linked(eu + kTackAt[i]);
        if (!a || !coop_actor_name(a, l->tack[i])) l->tack[i][0] = 0;
        if (i == REINS) reins = a;
    }
    if (test) l->has_bind = 1, l->bind[0] = l->bind[5] = l->bind[10] = 1, l->hands = 3;
    if (!ridden) return 1;
    uint64_t bind = actor_bind(link), ends = reins_ends(reins);
    l->has_bind = bind && coop_get(bind + 0x40, l->bind, sizeof l->bind);
    uint32_t left, right;
    if (ends && coop_get(ends + 2 * REIN + 0x10, &left, 4) && coop_get(ends + 3 * REIN + 0x10, &right, 4)) l->hands = (left != 0xffffffff) | (right != 0xffffffff) << 1;
    return 1;
}
// Its head follows the closest player, its owner or another: turned after the game's animation, and the others get it with
// its bones. The game thread says which way, the hook turns the neck (coop_hooks.c, job threads).
#define LOOK_M 9.0f            // from how far it looks at somebody
#define LOOK_TURN 1.25f        // how far it turns to a side (radians); somebody much farther round is left alone
static struct { uint64_t model; float yaw, much; } g_look;   // the model 0: none; yaw in the horse's own directions, 0 ahead
static float angle_between(float from, float to) { return remainderf(to - from, 6.2831853f); }
static void horse_look_at(uint64_t horse, uint64_t link, const float pos[3], const float rot[9], int ridden, double t) {
    static uint64_t whose;
    static double before;
    static float was[3], yaw, much, speed;
    float dt = before && t > before && t - before < 0.5 ? (float)(t - before) : 0, near = LOOK_M, goal = 0;
    if (horse != whose) whose = horse, much = 0, yaw = 0, speed = 0;
    else if (dt > 0) speed += (hypotf(pos[0] - was[0], pos[2] - was[2]) / dt - speed) * fminf(1, dt * 5);
    before = t, memcpy(was, pos, sizeof was);
    int found = 0, others = 0;
    for (int s = -1; s < SLOTS; s++) {
        uint64_t a = s < 0 ? (ridden ? 0 : link) : figure_actor(s);
        float at[3];
        if (!a || !coop_actor_place(a, at)) continue;
        others |= s >= 0;
        float x = at[0] - pos[0], z = at[2] - pos[2], far = hypotf(x, z), side = rot[0] * x + rot[6] * z, ahead = rot[2] * x + rot[8] * z;
        if (far < 0.6f || far >= near || fabsf(at[1] - pos[1]) > 4) continue;
        float to = atan2f(side, ahead);
        near = far, found = fabsf(to) < 2.2f, goal = fmaxf(-LOOK_TURN, fminf(LOOK_TURN, to));
    }
    int looks = others && found && (!ridden || speed < 0.4f);   // a horse under way looks where it goes
    if (looks) yaw = much < 0.02f ? goal : yaw + (goal - yaw) * fminf(1, dt * 4);
    much += ((looks ? 1.0f : 0.0f) - much) * fminf(1, dt * 3);
    __atomic_store(&g_look.yaw, &yaw, __ATOMIC_RELAXED), __atomic_store(&g_look.much, &much, __ATOMIC_RELAXED);
    static double told;
    if (cfg_get("TOTK_COOP_HORSE_TEST") && t > told + 1) told = t, rt_log("test: horse looks: %d, %.0f degrees, %.2f; it is at %.1f %.1f %.1f", looks, yaw * 57.3f, much, pos[0], pos[1], pos[2]);
    __atomic_store_n(&g_look.model, much > 0.01f ? actor_body(horse) : 0, __ATOMIC_RELEASE);
}
void coop_horse_neck(uint64_t model) {
    static const struct { int bone; float part; } kNeck[] = {{1, 0}, {2, 0}, {4, 0}, {17, .3f}, {18, .25f}, {19, .2f}, {20, .25f}};   // Skl_Root to Head, each on the one before
    enum { JOINTS = sizeof kNeck / sizeof *kNeck };
    if (!model || __atomic_load_n(&g_look.model, __ATOMIC_ACQUIRE) != model) return;
    float yaw, much, axes[JOINTS][12], all[JOINTS + 1][9] = {{1, 0, 0, 0, 1, 0, 0, 0, 1}};
    __atomic_load(&g_look.yaw, &yaw, __ATOMIC_RELAXED), __atomic_load(&g_look.much, &much, __ATOMIC_RELAXED);
    Bones b;
    if (!model_bones(model, &b) || b.n != HORSE_BONES) return;
    for (int i = 0; i < JOINTS; i++) {   // all: how each stands on the horse; a bone has its three axes one after the other
        if (!coop_get(b.bone + (uint64_t)kNeck[i].bone * BONE_SIZE + 0x20, axes[i], sizeof axes[i])) return;
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 3; k++)
                all[i + 1][3 * r + k] = all[i][3 * r] * axes[i][4 * k] + all[i][3 * r + 1] * axes[i][4 * k + 1] + all[i][3 * r + 2] * axes[i][4 * k + 2];
    }
    float side = all[JOINTS][0], ahead = all[JOINTS][6], level = hypotf(side, ahead);   // the nose is along the head's first axis
    if (!(level > 0.35f)) return;   // it grazes or drinks
    float turn = angle_between(atan2f(side, ahead), yaw) * much * fminf(1, (level - 0.35f) / 0.3f);
    if (!(fabsf(turn) > 0.001f && fabsf(turn) < 3)) return;
    for (int i = 3; i < JOINTS; i++) {   // each joint its part of the turn, about the horse's upright as seen from the bone it is on
        const float *on = all[i], up[3] = {on[3], on[4], on[5]}, s = sinf(turn * kNeck[i].part), k = cosf(turn * kNeck[i].part);
        uint64_t at = b.bone + (uint64_t)kNeck[i].bone * BONE_SIZE;
        for (int a = 0; a < 3; a++) {
            float *v = &axes[i][4 * a], along = (up[0] * v[0] + up[1] * v[1] + up[2] * v[2]) * (1 - k);
            float w[3] = {v[0] * k + (up[1] * v[2] - up[2] * v[1]) * s + up[0] * along, v[1] * k + (up[2] * v[0] - up[0] * v[2]) * s + up[1] * along,
                          v[2] * k + (up[0] * v[1] - up[1] * v[0]) * s + up[2] * along};
            memcpy(v, w, sizeof w);
        }
        uint32_t flags;
        if (coop_get(at, &flags, 4)) flags &= 0xf0ffffff, coop_put(at, &flags, 4);
        coop_put(at + 0x20, axes[i], sizeof axes[i]);
    }
    uint16_t flags;
    if (coop_get(b.unit + 0x12, &flags, 2)) flags |= 0x100, coop_put(b.unit + 0x12, &flags, 2);   // its matrices are to be made
}

static void own_horse(Cpu *c, uint64_t link, const float me[3], double t) {
    static CoopRef rode, out;         // the one he rode last; the stable's
    static double asked;
    static uint64_t shown;
    static int shown_ridden;
    static uint8_t bones[HORSE_BONES * BONE_SIZE];
    uint64_t horse = horse_ridden(link), test = link ? horse_test(c, me, t) : 0;
    int ridden = horse != 0;
    if (ridden && rode.actor != horse) coop_ref_set(&rode, horse);
    if (t - asked > 0.5) asked = t, coop_ref_set(&out, horse_taken_out(c));
    const uint64_t others[3] = {test, coop_ref(&rode) ? rode.actor : 0, coop_ref(&out) ? out.actor : 0};
    Bones b;
    for (int i = 0; !ridden && !horse && i < 3; i++)   // one far away is not drawn, and has no bones
        if (others[i] && horse_drawn(others[i], &b)) horse = others[i];
    CoopHorseLook l;
    float pos[3], rot[9];
    int as_ridden = horse && horse == test && cfg_get("TOTK_COOP_HORSE_RIDE");
    if (!horse || !horse_drawn(horse, &b) || !horse_look(c, horse, link, ridden, as_ridden, &l) || !coop_actor_place(horse, pos) || !coop_actor_turn(horse, rot) ||
        !coop_get(b.bone, bones, sizeof bones)) {
        if (shown) shown = 0, rt_log("coop: no horse shown to the others any more");
        coop_player_set_horse(NULL, NULL, NULL, NULL);
        __atomic_store_n(&g_look.model, 0, __ATOMIC_RELEASE);
        return;
    }
    horse_look_at(horse, link, pos, rot, ridden, t);
    if (horse != shown || ridden != shown_ridden)
        shown = horse, shown_ridden = ridden, rt_log("coop: %s shown to the others, %s: colour %d, feet %d, nature %d, mane '%s', reins '%s', saddle '%s'", l.name,
                                                     ridden ? "ridden" : "beside him", l.color, l.foot, l.nature, l.tack[MANE], l.tack[REINS], l.tack[SADDLE]);
    coop_player_set_horse(&l, pos, rot, bones);
}

// ---- theirs

typedef struct {
    char key[256];                  // the body and coat it was made with: another is another horse
    char tack[3][48];
    uint64_t rider, ordered;        // the figure on its saddle; the horse that comes before it
    uint64_t holder, reins;         // the figure that holds the reins, and those
    int hands;
} HorsePuppet;
static HorsePuppet g_horse_puppet[SLOTS];
int horse_carries(int slot) {
    uint64_t rider = g_horse_puppet[slot].rider;
    return rider && rider == figure_actor(slot) && puppet_actor(PUPPET_HORSE, slot);
}
static const char *horse_body(const char *name) {   // the CoopPeer actor for a horse (build_mod.py, HORSES); NULL: none
    static const char *const kOwn[] = {"00L", "01L", "Epona", "Gold", "Zelda", "SpPattern"};
    static char body[32];
    if (strncmp(name, "GameRomHorse", 12)) return NULL;
    name += 12;
    for (size_t i = 0; i < sizeof kOwn / sizeof *kOwn; i++)
        if (!strcmp(name, kOwn[i])) return snprintf(body, sizeof body, "CoopPeer_horse_%s", name), body;
    size_t digits = strspn(name, "0123456789");
    return !*name || (digits == 2 && (!name[2] || !strcmp(name + 2, "S"))) ? "CoopPeer_horse" : NULL;
}

static void rein_to(Cpu *c, uint64_t end, uint64_t actor) {   // 0: from nothing
    static struct { uint64_t zero, data; uint32_t id; uint8_t usable, pad[3]; } none = {.id = 0xffffffff, .usable = 1};
    uint32_t search = 0xffffffff;
    if (actor) rt_call(c, 0x70000155ecull, 3, end, actor, (uint64_t)0);
    else rt_call(c, 0x70001b0614ull, 3, end, (uint64_t)(uintptr_t)&none, (uint64_t)0);
    coop_put(end + 0x50, &search, 4);
}
static void horse_reins(Cpu *c, int slot, uint64_t rider, int hands) {   // rider 0: back on the horse
    HorsePuppet *h = &g_horse_puppet[slot];
    uint64_t horse = puppet_actor(PUPPET_HORSE, slot), eu = actor_eu(horse), reins = eu ? coop_linked(eu + kTackAt[REINS]) : 0, ends = reins ? reins_ends(reins) : 0;
    if (!rider || hands < 0) hands = 0;
    if (h->holder && (h->holder != rider || h->reins != reins)) {
        if (h->holder == figure_actor(slot)) done_first(c, h->holder, h->reins, 0);
        h->holder = h->reins = 0;
    }
    if (!ends) return;
    if (hands && !h->holder && done_first(c, rider, reins, 1)) h->holder = rider, h->reins = reins;
    uint32_t his = 0, its = 0;
    if (rider) coop_get(rider + 0x10, &his, 4);
    coop_get(horse + 0x10, &its, 4);
    for (int i = 0; i < 2; i++) {   // changed only when it is not so already: the game may let go by itself
        uint64_t on_horse = ends + (uint64_t)i * REIN, in_hand = on_horse + 2 * REIN;
        uint32_t a = 0, b = 0;
        int held = hands >> i & 1;
        coop_get(on_horse + 0x10, &a, 4), coop_get(in_hand + 0x10, &b, 4);
        if (held ? b == his && a == 0xffffffff : a == its && b == 0xffffffff) continue;
        rein_to(c, in_hand, held ? rider : 0), rein_to(c, on_horse, held ? 0 : horse);
    }
    if (hands != h->hands) rt_log("peer: player %d's reins: hands %d", id_of(slot), hands);
    h->hands = hands;
}
static void horse_dismount(Cpu *c, int slot, const char *why) {
    HorsePuppet *h = &g_horse_puppet[slot];
    if (!h->rider) return;
    horse_reins(c, slot, 0, 0);
    uint64_t bind = h->rider == figure_actor(slot) ? actor_bind(h->rider) : 0;
    if (bind) {
        if (h->ordered) done_first(c, h->ordered, h->rider, 0);
        rt_call(c, 0x7000954074ull, 1, bind), rt_call(c, 0x70009f7344ull, 1, bind);   // as the game lets a rider off
        bind_bone(bind, "Root");
    }
    rt_log("peer: player %d's figure is off the horse (%s)", id_of(slot), why);
    h->rider = h->ordered = 0;
}
static void horse_mount(Cpu *c, int slot, uint64_t figure, const float place[12]) {
    HorsePuppet *h = &g_horse_puppet[slot];
    Puppet *p = &g_puppet[PUPPET_HORSE][slot];
    uint64_t bind = actor_bind(figure);
    if (!bind) return;
    if (h->rider != figure) {
        horse_dismount(c, slot, "another figure");
        bind_to(c, bind, &p->ref, "Saddle_Root");
        h->ordered = done_first(c, p->actor, figure, 1) ? p->actor : 0, h->rider = figure;
        rt_log("peer: player %d's figure is on the horse", id_of(slot));
    }
    coop_put(bind + 0x40, place, 48);
}
static void horse_drop(Cpu *c, int slot, const char *why) {
    horse_dismount(c, slot, why);
    puppet_drop(c, PUPPET_HORSE, slot, why);
    memset(&g_horse_puppet[slot], 0, sizeof g_horse_puppet[slot]);
}
static void horse_tick(Cpu *c, int slot, const float me[3], double t) {
    static CoopHorse now;
    HorsePuppet *h = &g_horse_puppet[slot];
    Puppet *p = &g_puppet[PUPPET_HORSE][slot];
    const CoopHorseLook *l = &now.look;
    int have = coop_player_horse(id_of(slot), &now);
    const char *body = have && near_enough(now.body.pos, me) ? horse_body(l->name) : NULL;
    char key[256] = "";
    if (body) snprintf(key, sizeof key, "%s %d %d %d %d%d%d", body, l->color, l->foot, l->nature, !!*l->tack[MANE], !!*l->tack[REINS], !!*l->tack[SADDLE]);
    int gone = puppet_gone(PUPPET_HORSE, slot);
    if ((p->actor || p->watch) && (gone || strcmp(key, h->key))) horse_drop(c, slot, gone ? "the game took it" : !have ? "none" : !body ? "not shown" : "another horse");
    if (!body) return;
    if (!p->actor) snprintf(h->key, sizeof h->key, "%s", key), memcpy(h->tack, p->watch ? h->tack : l->tack, sizeof h->tack);
    const CoopSetting as[] = {{"EquipmentUser_Accessory1", l->tack[MANE], 0}, {"EquipmentUser_Accessory2", l->tack[REINS], 0}, {"EquipmentUser_Accessory3", l->tack[SADDLE], 0},
                              {"OverwriteColorType", NULL, l->color}, {"OverwriteFootType", NULL, l->foot}, {"OverwriteNatureType", NULL, l->nature}};
    if (!puppet_stands(c, PUPPET_HORSE, slot, body, &now.body, t, as, sizeof as / sizeof *as)) return;
    puppet_place(c, PUPPET_HORSE, slot, &now.body);
    for (int i = 0; i < 3; i++)
        if (*l->tack[i] && strcmp(l->tack[i], h->tack[i])) {
            uint64_t eu = actor_eu(p->actor);
            int ok = eu ? gear_wear(c, eu, 15 + i, l->tack[i], (uint32_t)NO_COLOUR) : 0;
            rt_log("peer: player %d's horse wears %s: %d", id_of(slot), l->tack[i], ok);
            snprintf(h->tack[i], sizeof h->tack[i], "%s", l->tack[i]);
        }
    Bones b;
    if (!p->model && horse_drawn(p->actor, &b)) p->model = actor_body(p->actor);
    if (p->model) puppet_pose(PUPPET_HORSE, slot, &now.body, NULL, 0);
    uint64_t figure = figure_actor(slot);
    if (l->ridden && l->has_bind && figure && p->model) horse_mount(c, slot, figure, l->bind), horse_reins(c, slot, figure, l->hands);
    else horse_dismount(c, slot, l->ridden ? "no figure" : "got off");
}

// ---- gliders

// The game makes a Parasail when one opens and deletes it when it closes. The hooks on its glide say when (coop_hooks.c, any
// thread); the actor is then looked for in the next frames, once per opening.
static uint64_t g_gliding;        // who, 0 nobody (atomic, as the next)
static uint32_t g_glides;
void coop_glide(uint64_t actor, int on) {
    __atomic_store_n(&g_gliding, on ? actor : 0, __ATOMIC_RELEASE);
    if (on) __atomic_add_fetch(&g_glides, 1, __ATOMIC_RELEASE);
}
static int own_parasail(uint64_t a, const char *name, void *ctx) {
    (void)ctx;
    if (strcmp(name, "Parasail")) return 0;
    for (int s = 0; s < SLOTS; s++)
        if (puppet_actor(PUPPET_GLIDER, s) == a) return 0;
    return 1;
}
static void own_glider(uint64_t link) {
    static CoopRef glider;
    static uint32_t opened;
    static int tries;
    static uint64_t shown;
    static uint8_t bones[GLIDER_BONES * BONE_SIZE];
    uint32_t glides = __atomic_load_n(&g_glides, __ATOMIC_ACQUIRE);
    int open = link && __atomic_load_n(&g_gliding, __ATOMIC_ACQUIRE) == link;
    if (!open || glides != opened) memset(&glider, 0, sizeof glider), opened = glides, tries = 30;
    if (open && !glider.actor && tries) tries--, coop_ref_set(&glider, coop_actor_each(own_parasail, NULL));
    uint64_t a = coop_ref(&glider) ? glider.actor : 0;
    Bones b;
    float pos[3], rot[9], place[12];
    if (!a || !model_bones(actor_body(a), &b) || b.n > GLIDER_BONES || !coop_actor_place(a, pos) || !coop_actor_turn(a, rot) || !coop_get(b.bone, bones, (size_t)b.n * BONE_SIZE)) {
        if (shown && !open) shown = 0, rt_log("coop: glider closed");
        coop_player_set_glider(NULL, NULL, NULL, 0, NULL, NULL);
        return;
    }
    uint64_t bind = actor_bind(a), text = 0;
    char bone[32] = "";
    int hangs = bind && coop_linked(bind + 0x70) == link && (text = coop_get64(bind + 0x88)) >= bind && text < bind + 0x200 && coop_get(text, bone, sizeof bone - 1) && *bone &&
                coop_get(bind + 0x40, place, sizeof place);
    if (a != shown) shown = a, rt_log("coop: glider shown to the others (%d bones, hung from '%s')", b.n, hangs ? bone : "");
    coop_player_set_glider(pos, rot, bones, b.n, hangs ? bone : NULL, hangs ? place : NULL);
}

static uint64_t g_glider_from[SLOTS];   // the figure it hangs from
static void glider_drop(Cpu *c, int slot, const char *why) {
    uint64_t from = g_glider_from[slot], a = puppet_actor(PUPPET_GLIDER, slot);
    if (from && a && from == figure_actor(slot)) done_first(c, from, a, 0);
    g_glider_from[slot] = 0;
    puppet_drop(c, PUPPET_GLIDER, slot, why);
}
static void glider_tick(Cpu *c, int slot, const float me[3], double t) {
    static CoopGlider now;
    Puppet *p = &g_puppet[PUPPET_GLIDER][slot];
    int have = coop_player_glider(id_of(slot), &now), want = have && near_enough(now.body.pos, me), gone = puppet_gone(PUPPET_GLIDER, slot);
    if ((p->actor || p->watch) && (!want || gone)) glider_drop(c, slot, gone ? "the game took it" : have ? "far away" : "closed");
    if (!want || !puppet_stands(c, PUPPET_GLIDER, slot, "Parasail", &now.body, t, NULL, 0)) return;
    uint64_t figure = figure_actor(slot), bind = *now.hung && figure ? actor_bind(p->actor) : 0;
    if (!bind) puppet_place(c, PUPPET_GLIDER, slot, &now.body);
    else {
        if (g_glider_from[slot] != figure) {
            bind_to(c, bind, &g_puppet[PUPPET_FIGURE][slot].ref, now.hung);
            done_first(c, figure, p->actor, 1), g_glider_from[slot] = figure;
            rt_log("peer: player %d's glider hangs from their %s", id_of(slot), now.hung);
        }
        coop_put(bind + 0x40, now.hang, 48);
    }
    Bones b;
    if (!p->model && model_bones(actor_body(p->actor), &b) && b.n == now.body.bones) p->model = actor_body(p->actor);
    if (p->model) puppet_pose(PUPPET_GLIDER, slot, &now.body, NULL, 0);
}

// ---- each frame, both roles

void coop_figures_tick(Cpu *c, double t) {
    uint64_t link = game_player_actor();
    float me[3] = {0};
    int here = link && coop_actor_place(link, me);
    figure_bursts(c);
    own_horse(c, here ? link : 0, me, t);
    own_glider(link);
    for (int s = 0; s < SLOTS; s++) {
        if (!here) { figures_away(c, s); continue; }   // a loading screen: nothing of theirs either
        horse_tick(c, s, me, t), glider_tick(c, s, me, t), figures_tick(c, s, me, t);
    }
}
