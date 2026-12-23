// Link's movement settings (the Cheats page's "Movement" and "Stamina" groups): real multipliers, read live, on 1.2.1
// and 1.4.3. All rest at the game's own value, and each patch set below is on only while one of its settings is not.
//
// Speeds (TOTK_SPEED_RUN, _WALK, _CLIMB, _SWIM, _GLIDER; patch set move_speed)
//   Link walks, runs, climbs and swims by his animations' root motion, and one function (1.2.1 main+0x65afb0, 1.4.3
//   main+0x47f4c0; he is its only caller's actor) works out how fast those play each step: food, armour, rain and gloom
//   all end in its result s8. ENTER, on its first instruction, notes what Link is doing; SPEED, where it returns s8,
//   multiplies it by the slider of that. The swim dash moves him by a factor of its own (main+0x171e8c0 /
//   main+0x1cfcf90, SWIM_DASH). The glider speeds up and slows down towards a target from the speed it has: GLIDER, in
//   ExecutePlayerParasailGlide (main+0x1d6ede0 / main+0x23f9f94), multiplies that target and both rates, and GLIDER_CAP
//   (main+0x1d6ee08 / main+0x23f9fbc) the limit after them, so it flies as the game's own does, only faster. (Its result
//   multiplied would come back as the next step's speed and grow.)
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "movement.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

// Guest calls (@call) name their C function by its guest address, which differs per version; X makes both
#define HOST_FN(at, fn) \
    void f_700472b##at(Cpu *c) { fn(c); } \
    void f_7003adf##at(Cpu *c) { fn(c); }

#define G8(a) (*(volatile uint8_t *)(uintptr_t)(a))
#define G32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define G64(a) (*(volatile uint64_t *)(uintptr_t)(a))

#define MAIN_BASE 0x7000000000ull

enum { GO_NONE, GO_WALK, GO_RUN, GO_CLIMB, GO_SWIM, GO_GLIDE, GO_COUNT };
static const char *const go_names[GO_COUNT] = {"other", "walk", "run", "climb", "swim", "glide"};

// The settings in use; written by the present thread, read by the game's. Each is one aligned word.
static struct {
    float speed[GO_COUNT];
    int log;
} g = {.speed = {1, 1, 1, 1, 1, 1}};

static float getf(const Cpu *c, int r) {
    float f;
    memcpy(&f, &c->v[r], 4);
    return f;
}

// A write to s<r>: the rest of the register is zero, as on the console
static void setf(Cpu *c, int r, float f) {
    memset(&c->v[r], 0, sizeof c->v[r]);
    memcpy(&c->v[r], &f, 4);
}

// ---- speeds

#define VERB_INVOKER 0x11c   // the action is an invoker's; its own verb is at +0x4c
enum { VERB_DASH_UP = 0x45, VERB_CLIMB = 0x46, VERB_LADDER = 0x47,
       VERB_PARASAIL = 0x5e, VERB_SWIM = 0x61 };

static _Thread_local int going;   // what Link does in the speed function that runs now
static int last_verb = -1, last_going = -1;
static int glide_brake;           // the glider slider went down during this glide (host_glider)

static uint32_t verb_of(uint64_t actor) {
    uint64_t parts = G64(actor + 0x228);
    uint64_t invoker = parts ? G64(parts + 0x158) : 0, action = invoker ? G64(invoker + 0x1f0) : 0;
    if (!action) return 0;
    uint32_t verb = G32(action + 0x28);
    return verb == VERB_INVOKER ? G32(action + 0x4c) : verb;
}

// The verbs the function itself applies the moving factors to (its bit mask), beside climbing and swimming
static int on_foot(uint32_t verb) {
    return verb == 1 || verb == 0xc || verb == 0x28 || verb == 0x3f || verb == 0x41 || verb == 0x42;
}

static void host_enter(Cpu *c) {
    uint64_t actor = c->x[0], parts = G64(actor + 0x228), state = parts ? G64(parts + 0x3a8) : 0;
    going = GO_NONE;
    if (!state) return;
    uint32_t verb = verb_of(actor), flags = G32(state + 0xad8);
    if (verb != VERB_PARASAIL) glide_brake = 0;
    if (flags >> 19 & 1 || verb == VERB_SWIM) going = GO_SWIM;   // the function's own test; the dash has another flag
    else if (verb == VERB_CLIMB || verb == VERB_LADDER || verb == VERB_DASH_UP) going = GO_CLIMB;
    else if (on_foot(verb)) going = flags & 1 ? GO_RUN : GO_WALK;
    if (g.log && ((int)verb != last_verb || going != last_going)) {
        last_verb = (int)verb, last_going = going;
        rt_log("movement: verb %#x flags %#x: %s", verb, flags, go_names[going]);
    }
}

static void host_speed(Cpu *c) { setf(c, 0, getf(c, 8) * g.speed[going]); }   // the original mov s0, s8

static void host_swim_dash(Cpu *c) { setf(c, 8, getf(c, 8) * g.speed[GO_SWIM]); }

// s0 the speed the glider goes for, s11 how fast it gets there, s2 how slowly it loses what is above it. The rate it
// loses speed at is a tenth of the other, so a slider turned down would take most of a minute: then it brakes instead.
static void host_glider(Cpu *c) {
    float k = g.speed[GO_GLIDE], rate = getf(c, 11) * k;
    setf(c, 0, getf(c, 0) * k);
    setf(c, 2, glide_brake ? rate * 10 : getf(c, 2) * k);
    setf(c, 11, rate);   // the original fmov s1, s11 follows
}

static void host_glider_cap(Cpu *c) { setf(c, 1, getf(c, 1) * g.speed[GO_GLIDE]); }

HOST_FN(700, host_enter)
HOST_FN(720, host_swim_dash)
HOST_FN(730, host_glider)
HOST_FN(760, host_glider_cap)

__attribute__((constructor)) static void movement_register(void) { rt_register_host(RT_PATCH_PAGE + 0x710, host_speed); }

// ---- the settings

static int set_speed = -1;
static unsigned seen;

static float ranged(const char *key, double lo, double hi) {
    double v = cfg_double(key);
    return (float)(v < lo ? lo : v > hi ? hi : v);
}

static void apply(void) {
    static const struct { int go; const char *key; } speeds[] = {{GO_WALK, "TOTK_SPEED_WALK"}, {GO_RUN, "TOTK_SPEED_RUN"},
        {GO_CLIMB, "TOTK_SPEED_CLIMB"}, {GO_SWIM, "TOTK_SPEED_SWIM"}, {GO_GLIDE, "TOTK_SPEED_GLIDER"}};
    const char *lg = cfg_get("TOTK_MOVEMENT_LOG");   // environment only
    g.log = lg && !strcmp(lg, "1");
    int speed = g.log;
    float glide = g.speed[GO_GLIDE];
    for (int i = 0; i < 5; i++)
        speed |= (g.speed[speeds[i].go] = ranged(speeds[i].key, 0.25, speeds[i].go == GO_GLIDE ? 10 : 5)) != 1;
    if (g.speed[GO_GLIDE] != glide) glide_brake = g.speed[GO_GLIDE] < glide;
    speed |= glide_brake;
    if (speed != rt_patch_enabled(set_speed)) rt_log("movement: speeds %s", speed ? "changed" : "the game's");
    rt_patch_switch(set_speed, speed);
}

int movement_live(void) { return set_speed >= 0; }

void movement_init(void) {
    set_speed = rt_patch_set("move_speed");
    if (movement_live()) apply();
    seen = cfg_version();
}

void movement_frame(void) {
    unsigned v = cfg_version();
    if (v == seen) return;
    seen = v;
    if (movement_live()) apply();
}

int movement_hides(const char *core) {
    static const struct { int go; const char *start; } same[] = {
        {GO_CLIMB, "climbing speed"}, {GO_SWIM, "swimming speed"}, {GO_GLIDE, "glider speed"}};
    if (movement_live())
        for (int i = 0; i < 3; i++)
            if (g.speed[same[i].go] != 1 && !strncmp(core, same[i].start, strlen(same[i].start))) return 1;
    return 0;
}

#else
void movement_init(void) {}
void movement_frame(void) {}
int movement_live(void) { return 0; }
int movement_hides(const char *core) { return (void)core, 0; }
#endif
