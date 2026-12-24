// Link and enemies (the Cheats tab's group): damage dealt and taken, slow healing, hearts and stamina set by hand,
// defeating the enemies around Link, copies of dropped items. Four patch sets, each off while nothing needs it:
//
//   player_life     LIFE, in the update of the life component every actor has (1.2.1 main+0x64b264, 1.4.3
//                   main+0x4400b0), between the sum of the frame's damage (w9; x19 the component) and its use. The
//                   durability slider's site is the instruction before it. Hearts are changed here as well: the update
//                   goes on with the values it finds and stores them in the save's data itself, so nothing races it.
//   player_stamina  STAMINA, before the update of Link's stamina (x20), likewise. Its maximum is not in the object: the
//                   game reads it from the save's data (PlayerStatus.MaxStamina) on each step, so it is set there.
//   damage_dealt    where the attack multiplier of Link's status effects is stored: the patched code multiplies it by the
//                   float at page+0x2f0. An attack meal or armour bonus still counts.
//   player_drop     DROP and HELD, in place of the calls that take dropped materials, and a weapon, bow or shield let
//                   go of, out of the pouch.
//
// Life counts in quarter hearts. A component points at its values, each with the current one at +8.
#include "player_cheats.h"

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"
#include "spawner.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define DAMAGE_DEALT_AT 0x2f0     // the page's float the damage_dealt sites load
#define SCRATCH_AT 0x2f4          // a float the game's getter writes

enum {
    COMP_ACTOR = 0x18, COMP_LIFE = 0x1830, COMP_MAX = 0x1838, COMP_BROKEN = 0x1848,
    VALUE = 8,
    ACTOR_NAME = 0x218, ACTOR_PARTS = 0x228, PART_LIFE = 0x2f8,
    STAMINA_NOW = 0x74,
};
#define H_MAX_STAMINA 0xf9212c74u   // murmur3 of PlayerStatus.MaxStamina
#define ITEMS 0x4290322eu            // murmur3 of a kind's list in the pouch (Content), and of a field in it
#define ITEM_NAME 0x25efa387u        // Name
#define ITEM_FUSE 0x42a18401u        // the part with the name of what is fused to it
#define REASON_DROP 3
#define LETHAL 1000000
#define ENEMIES_MS 1500             // how long the request holds, so that enemies that skip frames get it too

static const struct Game {
    uint64_t gmd_slot, set_float, set_float_slow, get_float, get_float_slow, remove_item, remove_index, pouch_mgr, element, get_string, part, give_item;
} g121 = {0x462e3d8, 0x9f2014, 0xb9660c, 0, 0xb963f0, 0xcdd8f8, 0xdd8a34, 0x46cbc98, 0x942fe8, 0xd44600, 0x80e6c4, 0xce0eec},
  g143 = {0x395dff0, 0x31d824, 0, 0x31d524, 0, 0x209b754, 0x923854, 0x3a81678, 0x282ed8, 0x6e8e88, 0x16fac0, 0x20986b0};
#define GAME (rt_game_version == 143 ? &g143 : &g121)
#define G(a) (MOD_MAIN_BASE + (a))

// ---- settings, read again when they change (player_cheats_frame, once a presented frame)
static struct { float taken, regen; uint32_t delay_ms; int copies; } set_ = {.taken = 1};
static int s_life = -1, s_stamina = -1, s_dealt = -1, s_drop = -1;
static float dealt = 1;
static unsigned seen;

static PlatMutex lock = PLAT_MUTEX_INIT;
static struct { int on; float value; } asked[PC_REQUESTS];   // under lock
static int n_asked;                                          // how many are on; read without the lock
static uint64_t enemies_until;
static struct { int valid; PlayerStats v; } now_;   // under lock: Link's values at the last step
static uint64_t menu_read;                                   // when the menu last asked for them

static double number(const char *key, double lo, double hi) {
    double v = strtod(cfg_value(key), NULL);
    return !(v >= lo) ? lo : v > hi ? hi : v;
}

static void read_settings(void) {
    seen = cfg_version();
    double d = strtod(cfg_value("TOTK_CHEAT_DAMAGE"), NULL);
    dealt = !(d > 0) ? 1 : d > 100 ? 100 : (float)d;         // 0 was "off" while this was a list of four values
    set_.taken = (float)number("TOTK_DAMAGE_TAKEN", 0, 10);
    set_.regen = (float)number("TOTK_HEALTH_REGEN", 0, 40);
    set_.delay_ms = (uint32_t)(number("TOTK_HEALTH_REGEN_DELAY", 0, 60) * 1000);
    set_.copies = (int)number("TOTK_DROP_COPIES", 0, 20);
    char *page = rt_patch_page();
    if (page) __atomic_store((float *)(page + DAMAGE_DEALT_AT), &dealt, __ATOMIC_RELAXED);
}

// TOTK_PLAYER_CHEATS_LOG=1 (environment only): the life and stamina sites stay on; Link's hearts and stamina and all
// damage of his and the enemies' are logged
static int logging(void) {
    static int on = -1;
    if (on < 0) { const char *e = cfg_get("TOTK_PLAYER_CHEATS_LOG"); on = e && !strcmp(e, "1"); }
    return on;
}

static void turn(int set, int on) {
    if (set >= 0 && rt_patch_enabled(set) != on) rt_patch_switch(set, on);
}

static void switch_sets(void) {
    uint64_t now = plat_now_ms();
    int menu = now - __atomic_load_n(&menu_read, __ATOMIC_RELAXED) < 2000;
    int any = __atomic_load_n(&n_asked, __ATOMIC_ACQUIRE) > 0 || menu || logging();
    turn(s_life, any || set_.taken != 1 || set_.regen > 0 || now < __atomic_load_n(&enemies_until, __ATOMIC_RELAXED));
    turn(s_stamina, any);
    turn(s_dealt, dealt != 1);
    turn(s_drop, set_.copies > 0);
}

static void say(void) {
    rt_log("player cheats: damage dealt x%g, taken x%g, healing %g quarter hearts a second after %g s, %d copies of a drop",
           dealt, set_.taken, set_.regen, set_.delay_ms / 1000.0, set_.copies);
}

void player_cheats_init(void) {
    s_life = rt_patch_set("player_life"), s_stamina = rt_patch_set("player_stamina");
    s_dealt = rt_patch_set("damage_dealt"), s_drop = rt_patch_set("player_drop");
    read_settings();
    say();
    switch_sets();
}

void player_cheats_frame(void) {
    if (seen != cfg_version()) {
        float t = set_.taken, r = set_.regen, d = dealt;
        int c = set_.copies;
        uint32_t m = set_.delay_ms;
        read_settings();
        if (t != set_.taken || r != set_.regen || d != dealt || c != set_.copies || m != set_.delay_ms) say();
    }
    switch_sets();
}

int player_cheats_supported(void) { return s_life >= 0 && s_stamina >= 0 && s_dealt >= 0 && s_drop >= 0; }
int player_cheats_damage_on(void) { return s_dealt >= 0 && dealt != 1; }

void player_cheats_request(PlayerCheat what, float value) {
    if ((unsigned)what >= PC_REQUESTS || !player_cheats_supported()) return;
    plat_mutex_lock(&lock);
    if (!asked[what].on) asked[what].on = 1, __atomic_add_fetch(&n_asked, 1, __ATOMIC_RELEASE);
    asked[what].value = value;
    plat_mutex_unlock(&lock);
}

int player_cheats_command(const char *text) {
    static const char *const names[PC_REQUESTS] = {"heal", "kill", "enemies", "life", "max_life", "stamina", "max_stamina"};
    char word[16] = "";
    float v = 0;
    int n = sscanf(text, "%15s %f", word, &v);
    for (int i = 0; n > 0 && i < PC_REQUESTS; i++)
        if (!strcmp(word, names[i]) && (i < PC_LIFE || n == 2)) return player_cheats_request((PlayerCheat)i, v), 1;
    return 0;
}

int player_cheats_stats(PlayerStats *out) {
    __atomic_store_n(&menu_read, plat_now_ms(), __ATOMIC_RELAXED);
    plat_mutex_lock(&lock);
    int ok = now_.valid;
    *out = now_.v;
    plat_mutex_unlock(&lock);
    return ok;
}

// 1 and its value when this was asked for; taken off the list
static int take(PlayerCheat what, float *value) {
    if (!__atomic_load_n(&n_asked, __ATOMIC_ACQUIRE)) return 0;
    plat_mutex_lock(&lock);
    int on = asked[what].on;
    if (on) asked[what].on = 0, *value = asked[what].value, __atomic_sub_fetch(&n_asked, 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&lock);
    return on;
}

// ---- LIFE

static int32_t *value_of(uint64_t comp, int which) {
    uint64_t v = LD64(comp + (uint64_t)which);
    return v ? (int32_t *)(uintptr_t)(v + VALUE) : NULL;
}
static int32_t load(const int32_t *p) { return p ? __atomic_load_n(p, __ATOMIC_ACQUIRE) : 0; }
static void store(int32_t *p, int32_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }

// The enemies the request defeats: not the bosses a story step waits for, whose fights go by stages, nor the dragons
static int is_foe(const char *name) {
    static const char *const kept[] = {"DungeonBoss", "MiddleBoss", "Ganon", "Dragon_", "Assassin_Boss"};
    if (strncmp(name, "Enemy_", 6)) return 0;
    for (size_t i = 0; i < sizeof kept / sizeof *kept; i++)
        if (strstr(name, kept[i])) return 0;
    return 1;
}

static _Atomic uint64_t last_fight;   // when Link was last hurt or an enemy last took damage

static int32_t link_damage(int32_t sum) {
    static float part;                // under one quarter heart, kept so that small hits at 0.1x add up
    if (sum <= 0 || set_.taken == 1) return sum;
    double d = (double)sum * set_.taken + part;
    if (d > LETHAL) d = LETHAL;
    int32_t whole = (int32_t)(d + 1e-4);
    part = set_.taken > 0 ? (float)(d - whole) : 0;
    return whole;
}

static int32_t link_step(uint64_t comp, int32_t sum) {
    static uint64_t last_ms;
    static double grown;
    int32_t *life = value_of(comp, COMP_LIFE), *max = value_of(comp, COMP_MAX), *gloom = value_of(comp, COMP_BROKEN);
    uint64_t now = plat_now_ms(), dt = now - last_ms;
    last_ms = now;
    if (dt > 100) dt = 100;           // Link's update stood still: a menu, a load
    if (!life || !max) return sum;
    if (load(life) <= 0 || frame_step_world_us() < 0) {   // defeated, or the title screen's Link: nothing is kept for later
        plat_mutex_lock(&lock);
        for (int i = 0; i < PC_REQUESTS; i++) asked[i].on = 0;
        __atomic_store_n(&n_asked, 0, __ATOMIC_RELEASE);
        now_.valid = 0;
        plat_mutex_unlock(&lock);
        return sum;
    }
    int32_t broken = load(gloom), v = 0;
    if (broken < 0) broken = 0;
    float f;
    if (take(PC_MAX_LIFE, &f)) {
        v = (int32_t)(f / 4 + 0.5f) * 4;
        int32_t least = (broken + 3) / 4 * 4 + 4;   // a heart stays whole
        if (least < 12) least = 12;
        v = v < least ? least : v > 160 ? 160 : v;
        rt_log("player cheats: maximum life %d -> %d quarter hearts", load(max), v);
        store(max, v);
        if (load(life) > v - broken) store(life, v - broken);
    }
    int32_t full = load(max) - broken;
    if (take(PC_LIFE, &f)) {
        v = (int32_t)(f + 0.5f);
        v = v < 1 ? 1 : v > full ? full : v;
        rt_log("player cheats: life %d -> %d of %d quarter hearts", load(life), v, full);
        store(life, v);
    }
    int heal = 0;
    if (__atomic_load_n(&n_asked, __ATOMIC_ACQUIRE)) {
        plat_mutex_lock(&lock);
        if (asked[PC_HEAL].on && asked[PC_HEAL].value == 0) asked[PC_HEAL].value = 1, heal = 1;   // STAMINA ends it
        plat_mutex_unlock(&lock);
    }
    if (heal && load(life) < full) {
        rt_log("player cheats: healed from %d to %d quarter hearts", load(life), full);
        store(life, full);
    }
    if (sum > 0) atomic_store_explicit(&last_fight, now, memory_order_relaxed);
    sum = link_damage(sum);
    if (set_.regen > 0 && sum <= 0 && load(life) < full &&
        now - atomic_load_explicit(&last_fight, memory_order_relaxed) >= set_.delay_ms) {
        grown += dt * (double)set_.regen / 1000;
        if (grown >= 1) {
            v = load(life) + (int32_t)grown;
            grown -= (int32_t)grown;
            store(life, v > full ? full : v);
        }
    } else grown = 0;
    if (take(PC_KILL, &f)) sum = LETHAL, rt_log("player cheats: Link is defeated on request");
    plat_mutex_lock(&lock);
    now_.valid = 1;
    now_.v.life = load(life), now_.v.max_life = load(max), now_.v.broken = broken;
    plat_mutex_unlock(&lock);
    static int was = -1, was_max = -1;
    if (logging() && (sum || load(life) != was || was_max != load(max)))
        rt_log("player cheats: life %d of %d, broken %d, damage %d", was = load(life), was_max = load(max), broken, sum);
    return sum;
}

// The sum is in w9; the site's own instruction stores it after this
static void host_life(Cpu *c) {
    uint64_t comp = c->x[19], actor = LD64(comp + COMP_ACTOR), name = actor ? LD64(actor + ACTOR_NAME) : 0;
    int32_t sum = (int32_t)c->x[9];
    if (!name) return;
    const char *s = (const char *)(uintptr_t)name;   // the game's update has just used the actor
    if (s[0] == 'P' && !strcmp(s, "Player")) {
        c->x[9] = (uint32_t)link_step(comp, sum);
        return;
    }
    if (s[0] != 'E' || strncmp(s, "Enemy_", 6)) return;
    uint64_t now = plat_now_ms();
    float f;
    if (take(PC_ENEMIES, &f)) {
        __atomic_store_n(&enemies_until, now + ENEMIES_MS, __ATOMIC_RELAXED);
        rt_log("player cheats: defeating the enemies around Link");
    }
    if (sum > 0) atomic_store_explicit(&last_fight, now, memory_order_relaxed);
    if (logging() && sum > 0) rt_log("player cheats: %s takes %d of %d", s, sum, load(value_of(comp, COMP_LIFE)));
    if (now < __atomic_load_n(&enemies_until, __ATOMIC_RELAXED) && is_foe(s) && load(value_of(comp, COMP_LIFE)) > 0) {
        rt_log("player cheats: %s is defeated", s);
        c->x[9] = LETHAL;
    }
}

// ---- STAMINA

static float max_stamina(Cpu *c) {
    const struct Game *g = GAME;
    uint64_t slot = LD64(G(g->gmd_slot)), mgr = slot ? LD64(slot) : 0;
    float *out = (float *)((char *)rt_patch_page() + SCRATCH_AT);
    if (!mgr) return 0;
    uint64_t to = (uint64_t)(uintptr_t)out, h = H_MAX_STAMINA;
    *out = 0;
    // as the update does it: one function on 1.4.3; on 1.2.1 the changed values, the table of all, then the slow way
    if (g->get_float) {
        rt_call(c, G(g->get_float), 3, mgr, to, h);
        return *out;
    }
    if (rt_call(c, LD64(LD64(mgr + 0x188) + 0x20), 3, mgr + 0x188, to, h) & 1) return *out;
    uint64_t index = LD64(mgr + 0x1a0);
    uint32_t n = LD32(mgr + 0x1ac), at = n ? H_MAX_STAMINA % n : 0;
    for (uint32_t k = 0; index && k < n; k++, at = at + 1 < n ? at + 1 : 0) {
        uint32_t key = LD32(index + 8 * (uint64_t)at);
        if (!key) break;
        if (key != H_MAX_STAMINA) continue;
        uint32_t i = LD32(index + 8 * (uint64_t)at + 4);
        if (i >= LD32(mgr + 0x190)) i = 0;
        memcpy(out, (const void *)(uintptr_t)(LD64(mgr + 0x198) + 0x28 * (uint64_t)i + 0x1c), 4);
        return *out;
    }
    rt_call(c, G(g->get_float_slow), 4, mgr + 0x1e8, to, h, (uint64_t)0);
    return *out;
}

static void set_max_stamina(Cpu *c, float v) {
    const struct Game *g = GAME;
    uint64_t slot = LD64(G(g->gmd_slot)), mgr = slot ? LD64(slot) : 0;
    if (!mgr) return;
    __uint128_t s0 = 0;
    memcpy(&s0, &v, 4);
    c->v[0] = s0;
    if (g->get_float) {
        rt_call(c, G(g->set_float), 2, mgr, (uint64_t)H_MAX_STAMINA);
    } else if (!(rt_call(c, G(g->set_float), 2, mgr + 0x188, (uint64_t)H_MAX_STAMINA) & 1)) {
        c->v[0] = s0;
        rt_call(c, G(g->set_float_slow), 3, mgr + 0x1e8, (uint64_t)H_MAX_STAMINA, (uint64_t)0);
    }
}

static void host_stamina(Cpu *c) {
    uint64_t x[19];
    __uint128_t v[32];
    memcpy(x, c->x, sizeof x);
    memcpy(v, c->v, sizeof v);
    float *cur = (float *)(uintptr_t)(c->x[20] + STAMINA_NOW), f, max = max_stamina(c);
    if (take(PC_MAX_STAMINA, &f)) {
        f = roundf(f / 200) * 200;    // a vessel is a fifth of a wheel
        f = !(f >= 1000) ? 1000 : f > 3000 ? 3000 : f;
        rt_log("player cheats: maximum stamina %g -> %g", max, f);
        set_max_stamina(c, f);
        max = f;
        if (*cur > max) *cur = max;
    }
    if (take(PC_STAMINA, &f) && max > 0) {
        f = !(f >= 0) ? 0 : f > max ? max : f;
        rt_log("player cheats: stamina %g -> %g of %g", *cur, f, max);
        *cur = f;
    }
    int heal = 0;
    plat_mutex_lock(&lock);
    if (asked[PC_HEAL].on && asked[PC_HEAL].value == 1)   // LIFE has done the hearts
        asked[PC_HEAL].on = 0, heal = 1, __atomic_sub_fetch(&n_asked, 1, __ATOMIC_RELEASE);
    now_.v.stamina = *cur, now_.v.max_stamina = max;
    plat_mutex_unlock(&lock);
    if (heal && *cur < max) *cur = max;
    static float was, was_max;
    if (logging() && (max != was_max || fabsf(*cur - was) >= 100))
        rt_log("player cheats: stamina %g of %g", was = *cur, was_max = max);
    memcpy(c->x, x, sizeof x);
    memcpy(c->v, v, sizeof v);
}

// ---- DROP: the call removeItem(pouch, &name, 1, 1, 3, 0) for each thing Link lets go of. The copies are made by the
// spawner on the next game pad read, a few at a time.
static struct { char name[64], fuse[64]; int n; } drops[8];   // under lock

static void queue_drop(const char *name, const char *fuse) {
    plat_mutex_lock(&lock);
    for (int i = 0; i < 8; i++) {
        if (drops[i].n && (strcmp(drops[i].name, name) || strcmp(drops[i].fuse, fuse))) continue;
        if (!drops[i].n) {
            snprintf(drops[i].name, sizeof drops[i].name, "%s", name);
            snprintf(drops[i].fuse, sizeof drops[i].fuse, "%s", fuse);
        }
        drops[i].n += set_.copies;
        break;
    }
    plat_mutex_unlock(&lock);
}

static void host_drop(Cpu *c) {
    uint64_t at = c->x[1], name = at ? LD64(at) : 0;
    if (name && set_.copies > 0) {
        queue_drop((const char *)(uintptr_t)name, "");
    }
    rt_call(c, G(GAME->remove_item), 6, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4], c->x[5]);
}

static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return a && plat_mem_read(a, &p, 8) && p >= 0x100000000ull ? p : 0;
}

// The name in the record of the piece of gear `index` of a kind (0 weapon, 1 bow, 3 shield) in the pouch, or in one part
// of that record (ITEM_FUSE). The GameData calls and the pouch's lists are those of runtime/auto_attach.c.
static int gear_text(Cpu *c, uint64_t kind, uint64_t index, uint32_t part, char out[64]) {
    static uint64_t scratch[8];   // the menu's thread only: +0 the item's handle, +0x10 its part's, +0x20 the text's pointer
    uint64_t at = (uint64_t)(uintptr_t)scratch, pm = LD64(G(GAME->pouch_mgr)), slot = LD64(G(GAME->gmd_slot)), mgr = slot ? LD64(slot) : 0;
    memset(scratch, 0, sizeof scratch), memset(out, 0, 64);
    if (!pm || !mgr || kind > 3 || kind == 2) return 0;
    uint32_t copy = LD32(pm + 0x188);
    uint64_t list = pm + 8 + (copy < 2 ? copy : 0) * 0xc0 + 16 * kind;
    if (!(rt_call(c, G(GAME->element), 5, mgr, at, list, (uint64_t)ITEMS, index) & 1)) return 0;
    if (part && !(rt_call(c, G(GAME->part), 4, mgr, at + 0x10, at, (uint64_t)part) & 1)) return 0;
    if (!(rt_call(c, G(GAME->get_string), 4, mgr, at + 0x20, part ? at + 0x10 : at, (uint64_t)ITEM_NAME) & 1)) return 0;
    uint64_t p = read_ptr(at + 0x20);
    return p && plat_mem_read(p, out, 63) && out[0];
}

// GEAR: removeItem by index (pouch, kind, index, 0, reason, copy, 0) for a piece dropped from the inventory
static void host_gear(Cpu *c) {
    char name[64], fuse[64] = "";
    uint64_t arg[7];
    for (int i = 0; i < 7; i++) arg[i] = c->x[i];
    if (set_.copies > 0 && (arg[4] & 0xffffffff) == REASON_DROP && gear_text(c, arg[1] & 0xffffffff, arg[2] & 0xffffffff, 0, name)) {
        gear_text(c, arg[1] & 0xffffffff, arg[2] & 0xffffffff, ITEM_FUSE, fuse);
        rt_log("player cheats: dropped %s%s%s from the inventory", name, fuse[0] ? " + " : "", fuse);
        queue_drop(name, fuse);
    }
    rt_call(c, G(GAME->remove_index), 7, arg[0], arg[1], arg[2], arg[3], arg[4], arg[5], arg[6]);
}

// TAKE and BACK (the set native_arrow_materials): a material that goes on an arrow stays in the pouch, so the same one
// must not be added when it comes off unused or the bow is put away. The game's function for that gives back other
// things too, so only as many of a name are held back as were left in the pouch.
static char left_in[8][64];   // under lock

static int item_name(uint64_t at, char out[64]) {
    uint64_t p = read_ptr(at);
    memset(out, 0, 64);
    return p && plat_mem_read(p, out, 63) && out[0];
}

static void host_take(Cpu *c) {
    static unsigned next;
    char name[64];
    if (!item_name(c->x[1], name)) return;
    plat_mutex_lock(&lock);
    memcpy(left_in[next++ % 8], name, sizeof name);
    plat_mutex_unlock(&lock);
}

static void host_back(Cpu *c) {
    char name[64];
    int skip = 0;
    if (item_name(c->x[1], name)) {
        plat_mutex_lock(&lock);
        for (int i = 0; i < 8 && !skip; i++)
            if (!strcmp(left_in[i], name)) left_in[i][0] = 0, skip = 1;
        plat_mutex_unlock(&lock);
    }
    if (logging()) rt_log("player cheats: %s comes back from the bow%s", name, skip ? ", it never left the pouch" : "");
    if (!skip) rt_call(c, G(GAME->give_item), 8, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4], c->x[5], c->x[6], c->x[7]);
}

void player_cheats_drops(void) {
    for (int i = 0; i < 8; i++) {
        if (!__atomic_load_n(&drops[i].n, __ATOMIC_RELAXED)) continue;
        plat_mutex_lock(&lock);
        int n = drops[i].n > 20 ? 20 : drops[i].n;
        if (spawner_drop(drops[i].name, drops[i].fuse, n)) drops[i].n -= n;
        plat_mutex_unlock(&lock);
        return;                       // the spawner's queue is short: one request a read
    }
}

// The generated C names a host function by its guest address (recomp/patches.py @call), one name per version's page
#define HOSTS(X) X(280, life) X(290, stamina) X(2a0, drop) X(2b0, gear) X(2c0, take) X(2d0, back)
#define X(at, fn) void f_700472b##at(Cpu *c) { host_##fn(c); } void f_7003adf##at(Cpu *c) { host_##fn(c); }
HOSTS(X)
#undef X

__attribute__((constructor)) static void player_cheats_register(void) {
    if (rt_game_version != 121 && rt_game_version != 143) return;
#define X(at, fn) rt_register_host(RT_PATCH_PAGE + 0x##at, rt_game_version == 143 ? f_7003adf##at : f_700472b##at);
    HOSTS(X)
#undef X
}

#else
int player_cheats_supported(void) { return 0; }
void player_cheats_request(PlayerCheat what, float value) { (void)what, (void)value; }
int player_cheats_command(const char *text) { (void)text; return 0; }
int player_cheats_stats(PlayerStats *out) { (void)out; return 0; }
int player_cheats_damage_on(void) { return 0; }
void player_cheats_init(void) {}
void player_cheats_frame(void) {}
void player_cheats_drops(void) {}
#endif
