// The ragdoll button (TOTK_RAGDOLL_KEY / TOTK_RAGDOLL_PAD, Keybinds tab): Link goes limp and tumbles the way he was
// moving, as after a blow that sends him flying, takes no damage and gets up on his own.
//
// It is the game's own reaction to such a blow. A node of the player's behaviour tree, SelectorPlayerSchedulerReaction,
// picks each step between no reaction and the reactions to a hit (its children, looked up by name when it is made: None
// at +0x20, HugeHit at +0x26). HugeHit runs ExecutePlayerReactionHugeHit (enter: 1.2.1 main+0x1d74388, 1.4.3
// main+0x23ff400), which throws Link, and its animation switches his ragdoll on. Asking for that child goes past the hit
// itself, so no life is taken and no attacker is needed. The set `ragdoll` has three sites:
//   PICK    in the node's step (main+0xe46fc4 / main+0x883c3c), where it found no hit, fall or event to react to and loads
//           the None child: loads HugeHit while a request waits. Real hits and events so keep their place.
//   SPEED   in the enter, before the launch speeds are used ([x29-8] along the ground, [x29-4] up; x22 the actor): the
//           damage record they come from is that of the last real hit, so ours go in their place.
//   HEADING in the enter, before the call that sets the speed along the ground: sp holds the direction (3 floats) and
//           sp+12 its angle, again from the last real hit.
// Held limp (ragdoll_hold; a co-op player who is down), he is thrown a little, tumbles, and settles. The game then plays the
// animation that gets him up, which begins as he lies: its rate is kept at 0 until he is let go, and then he gets up from it.
// The sites stay off until the first request. PICK also follows Link's position, for the speed he is launched with.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "ragdoll.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define HOST_PICK (RT_PATCH_PAGE + 0xe90)
#define HOST_SPEED (RT_PATCH_PAGE + 0xea0)
#define HOST_HEADING (RT_PATCH_PAGE + 0xeb0)

#define CHILD_NONE 0x20
#define CHILD_HUGE_HIT 0x26
#define VERB_INVOKER 0x11c    // the action is an invoker's; its own verb is at +0x4c
#define VERB_HUGE_HIT 0x22    // InterruptHugeHit, the verb the HugeHit child asks for
#define VERB_GET_UP 0x62      // LDamageStandUp, which follows it
#define VERB_SWIM 0x61        // held or not, in water he floats
#define ANIM_RATE 0xd0        // in what the first slot of an actor's animations plays
#define ACTOR_POS 0x2b4       // 3 floats, then the 3x3 rotation in rows; its third column is the way the actor faces
#define ACTOR_FORWARD 0x2c8   // the third column's first row; the next rows are 12 bytes on
#define REQUEST_MS 300        // a request the game has not taken by then is dropped, not kept for later
#define GAME_STEP 30.0f       // the game's speeds are metres per 1/30 s

static uint64_t requested_at;   // atomic: plat_now_ms of the press, 0 for none
static int holding;             // atomic: limp until told otherwise
static uint64_t held_rate;      // atomic: the rate that is kept at 0, by its address; 0 for none
static int launching;           // the enter that runs now is ours; game thread only
static float heading[3];        // its direction along the ground; game thread only
static struct { uint64_t actor, ms; float pos[3], vel[3]; int ready; } motion;   // game thread only, m/s; ready: vel
                                                                              // comes from two recent positions

static int set_index(void) {
    static int set = -2;
    if (set == -2) set = rt_patch_set("ragdoll");
    return set;
}

int ragdoll_available(void) { return set_index() >= 0; }

void ragdoll_request(void) {
    int set = set_index();
    if (set < 0) return;
    if (!rt_patch_enabled(set)) rt_patch_switch(set, 1);
    __atomic_store_n(&requested_at, plat_now_ms(), __ATOMIC_RELEASE);
}

static void rate_let_go(void) {
    uint64_t at = __atomic_exchange_n(&held_rate, 0, __ATOMIC_ACQ_REL);
    if (at && mem_guest_readable(at, 4) && *(volatile float *)(uintptr_t)at == 0) *(volatile float *)(uintptr_t)at = 1;
}
static void rate_hold(uint64_t actor) {
    static const uint16_t way[] = {0x228, 0x40, 0x18, 0x18, 0x20, 0};
    uint64_t at = actor;
    for (size_t i = 0; i < sizeof way / sizeof *way; i++) {
        if (!mem_guest_readable(at + way[i], 8)) return;
        at = *(volatile uint64_t *)(uintptr_t)(at + way[i]);
    }
    at += ANIM_RATE;
    if (__atomic_load_n(&held_rate, __ATOMIC_ACQUIRE) != at) {
        rate_let_go();
        if (!mem_guest_readable(at, 4) || *(volatile float *)(uintptr_t)at != 1) return;
        __atomic_store_n(&held_rate, at, __ATOMIC_RELEASE);
    }
    *(volatile float *)(uintptr_t)at = 0;
}

void ragdoll_hold(int on) {
    int set = set_index();
    if (set < 0) return;
    if (!on) rate_let_go();
    if (on != __atomic_exchange_n(&holding, on, __ATOMIC_ACQ_REL) && on && !rt_patch_enabled(set)) rt_patch_switch(set, 1);
}

static int request_waits(void) {
    uint64_t at = __atomic_load_n(&requested_at, __ATOMIC_ACQUIRE);
    if (!at) return 0;
    if (plat_now_ms() - at <= REQUEST_MS) return 1;
    __atomic_compare_exchange_n(&requested_at, &at, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    return 0;
}

// Link's velocity from the last two positions at least 20 ms apart; a jump of more than 100 m/s is a warp, not motion
static void follow_motion(uint64_t actor) {
    if (!actor || !mem_guest_readable(actor + ACTOR_POS, 12)) { motion.ready = 0; return; }
    float p[3];
    memcpy(p, (const void *)(uintptr_t)(actor + ACTOR_POS), sizeof p);
    uint64_t now = plat_now_ms(), dt = now - motion.ms;
    if (motion.actor == actor && dt < 20) return;
    float v[3] = {0}, sq = 0;
    motion.ready = motion.actor == actor && dt < 250;
    if (motion.ready)
        for (int i = 0; i < 3; i++) v[i] = (p[i] - motion.pos[i]) * 1000.0f / (float)dt, sq += v[i] * v[i];
    if (!(sq < 100.0f * 100.0f)) memset(v, 0, sizeof v);
    motion.actor = actor, motion.ms = now;
    memcpy(motion.pos, p, sizeof p), memcpy(motion.vel, v, sizeof v);
}

// The action Link does now, by the way the node's step reads it: a verb, or the one an invoker asked for
static uint32_t current_verb(uint64_t actor) {
    uint64_t parts = *(volatile uint64_t *)(uintptr_t)(actor + 0x228);
    uint64_t invoker = *(volatile uint64_t *)(uintptr_t)(parts + 0x158);
    uint64_t action = *(volatile uint64_t *)(uintptr_t)(invoker + 0x1f0);
    if (!action) return 0;
    uint32_t verb = *(volatile uint32_t *)(uintptr_t)(action + 0x28);
    return verb == VERB_INVOKER ? *(volatile uint32_t *)(uintptr_t)(action + 0x4c) : verb;
}

static void host_pick(Cpu *c) {
    uint64_t node = c->x[19];
    // The actor, by the way the function takes to it; it has read all of it by now
    uint64_t owner = *(volatile uint64_t *)(uintptr_t)(node + 8);
    uint64_t actor = *(volatile uint64_t *)(uintptr_t)(*(volatile uint64_t *)(uintptr_t)(owner + 8) + 0x1f8);
    follow_motion(actor);
    // The sites are off until the first press, so its first step knows one position only: the request waits the step or
    // two until his speed is known
    if (__atomic_load_n(&holding, __ATOMIC_ACQUIRE)) {
        uint32_t verb = current_verb(actor);
        if (verb == VERB_GET_UP) rate_hold(actor);
        else rate_let_go();
        if (verb != VERB_GET_UP && verb != VERB_HUGE_HIT && verb != VERB_SWIM && motion.ready) __atomic_store_n(&requested_at, plat_now_ms(), __ATOMIC_RELEASE);
    }
    int pick = motion.ready && request_waits();
    if (pick && current_verb(actor) == VERB_HUGE_HIT) {   // limp already: throwing him again and again would let him fly
        __atomic_store_n(&requested_at, 0, __ATOMIC_RELEASE);
        pick = 0;
    }
    // The original ldrb, into w1; 1.2.1 wants it in w20, which lifted code does not reload after a call, so its site
    // moves it there itself
    c->x[1] = *(volatile uint8_t *)(uintptr_t)(node + (pick ? CHILD_HUGE_HIT : CHILD_NONE));
}

// The 1.2.1 site calls the hook by the name of its guest address (recomp/patches.py @call)
void f_700472be90(Cpu *c) { host_pick(c); }

static void host_speed(Cpu *c) {
    c->x[0] = c->x[24];   // the original mov x0, x24
    launching = request_waits();
    if (!launching) return;
    __atomic_store_n(&requested_at, 0, __ATOMIC_RELEASE);
    // The way he moves, or the way he faces when he stands
    float dx = motion.vel[0], dz = motion.vel[2], ground = sqrtf(dx * dx + dz * dz), speed = ground;
    uint64_t actor = c->x[22];
    if (ground < 0.5f) {
        dx = *(volatile float *)(uintptr_t)(actor + ACTOR_FORWARD);
        dz = *(volatile float *)(uintptr_t)(actor + ACTOR_FORWARD + 24);
        ground = sqrtf(dx * dx + dz * dz), speed = 0;
    }
    if (!(ground > 1e-4f)) dx = 0, dz = 1, ground = 1;
    heading[0] = dx / ground, heading[1] = 0, heading[2] = dz / ground;
    if (speed > 30) speed = 30;
    int hold = __atomic_load_n(&holding, __ATOMIC_ACQUIRE);
    float along = (speed + (hold ? 0.5f : 2.0f)) / GAME_STEP, up = (hold ? 1.5f : 5.0f) / GAME_STEP;
    *(volatile float *)(uintptr_t)(c->x[29] - 8) = along;
    *(volatile float *)(uintptr_t)(c->x[29] - 4) = up;
    rt_log("ragdoll: thrown at %.1f m/s", (double)(along * GAME_STEP));
}

static void host_heading(Cpu *c) {
    c->x[1] = c->sp;   // the original mov x1, sp
    if (!launching) return;
    launching = 0;
    float out[4] = {heading[0], heading[1], heading[2], atan2f(heading[0], heading[2])};
    memcpy((void *)(uintptr_t)c->sp, out, sizeof out);
}

__attribute__((constructor)) static void ragdoll_register(void) {
    rt_register_host(HOST_PICK, host_pick);
    rt_register_host(HOST_SPEED, host_speed);
    rt_register_host(HOST_HEADING, host_heading);
}

#else
int ragdoll_available(void) { return 0; }
void ragdoll_request(void) {}
void ragdoll_hold(int on) { (void)on; }
#endif
