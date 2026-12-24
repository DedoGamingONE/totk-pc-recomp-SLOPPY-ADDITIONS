// A thing that breaks in one game breaks in all. Who has it loaded sees it break; whoever comes later finds it broken.
//
// Lines. <place> is the hash of where the map has it (or the key of a thing made in play, coop_made.h), <reason> the game's own
// number for how it died:
//   b <place> <reason>                      it broke just now
//   b <place> <reason> c <x> <y> <z>        a tree, felled that way
//   b <place> <reason> p [<resets>]         it stays so: the save says it is gone (coop_reset.h says what brings it back)
//   b k <place> <reason> <kind> <x> <y> <z> it is gone and no save says so: 1 a tree, 2 a burnt thing, 3 fused to a weapon
//   b g <place>                             such a one grew back
//   b r <place>                             one that stays came back after all
//   b o <place> <item> <n>                  the ores one player mined, for everyone's pouch
//
// Most of what breaks is back when its area loads again, and needs no more than the first line. Of the rest the game says "gone" in
// its save once the death is over; a tree or ivy it only leaves out until then, so a game that loads it late has to do it again.
#include "coop_breaks.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "coop_body.h"
#include "coop_clock.h"
#include "coop_game.h"
#include "coop_hooked.h"
#include "coop_items.h"
#include "coop_keys.h"
#include "coop_made.h"
#include "coop_moves.h"
#include "coop_records.h"
#include "coop_reset.h"
#include "coop_rewards.h"
#include "coop_solo.h"
#include "host.h"

#define MAIN 0x7000000000ull
enum { EXPLODED_BY_ANCIENT = 2, FIRE = 3, ICE = 4, EXPLODED = 8, BURNED = 9, FROZEN = 10, SHOCKED = 11, LIFE_OVER = 16, MELTED = 18 };   // reasons
enum { STAYS, TREE, BURNT, FUSED };
enum { MOST = 1024, SLOTS = 4096, A_FRAME = 48 };
#define LOOK_S 5.0             // all that is loaded is looked through this often
#define AGAIN_S 3.0            // a thing that would not break is asked again
#define OURS_S 40.0            // a death here, so long after another game asked for it, is not told back
#define COMING_S 20.0          // a thing that is made is live by then

typedef struct {
    uint64_t place;
    int kind, reason;
    uint32_t resets;           // STAYS: what brings it back; COOP_RESET_UNKNOWN: an older game's line, looked up here
    float way[3];              // TREE
    int here, ours;            // broken in this game; by its player
    double tried;
} Broken;
static PlatMutex lock = PLAT_MUTEX_INIT;      // for all below; never held over a call into the game
static Broken broken[MOST];
static int broken_n, unknown_n, look;
static uint16_t slot[SLOTS];                  // place -> its number + 1
static int slots_old;
static struct { uint64_t place; int reason, has_way; float way[3]; } news[32];      // broke just now elsewhere
static int news_n;
typedef struct { uint64_t place, actor, record; int listed, reason, has_way, woken; float way[3]; double at; } Coming;
static Coming coming[64];                     // to break as soon as it is live; without an actor yet: scenery
static int coming_n;
static struct { uint64_t place; double at; } asked[64];
static struct { CoopRef ref; uint64_t place, lumber; int kind, reason; float way[3]; double at, gone; } mine[48];   // broke here; what stays of it is not known yet
static struct { uint64_t place, actor, lumber; uint32_t runs; double until; int quiet; } falling[16];
static struct { uint64_t tree, trunk; } trunks[16];
static int trunks_n, quiet_n;

static int on(const char *name) { const char *v = cfg_get(name); return !(v && *v == '0'); }
static int enabled(void) { static int is = -1; if (is < 0) is = on("TOTK_COOP_BREAKS"); return is; }        // =0: nothing of this
static int late(void) { static int is = -1; if (is < 0) is = on("TOTK_COOP_KEYLESS"); return is; }          // =0: only what a save keeps
static int felling(void) { static int is = -1; if (is < 0) is = on("TOTK_COOP_TREE_FELL"); return is; }     // =0: a tree dies as a crate does
#define ULL(x) ((unsigned long long)(x))
__attribute__((format(printf, 1, 2))) static void say(const char *fmt, ...) {
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    coop_say(line);
}

// ---- the list (under the lock)

static unsigned slot_of(uint64_t place) { return (unsigned)(place * 0x9e3779b97f4a7c15ull >> 52); }
_Static_assert(SLOTS == 1 << 12, "slot_of");
static Broken *find(uint64_t place) {
    if (slots_old) {
        memset(slot, 0, sizeof slot), slots_old = 0;
        for (int i = 0; i < broken_n; i++) {
            unsigned s = slot_of(broken[i].place);
            while (slot[s]) s = (s + 1) % SLOTS;
            slot[s] = (uint16_t)(i + 1);
        }
    }
    for (unsigned s = slot_of(place); slot[s]; s = (s + 1) % SLOTS) if (broken[slot[s] - 1].place == place) return &broken[slot[s] - 1];
    return NULL;
}
static void drop(Broken *b) {
    unknown_n -= b->kind == STAYS && b->resets == COOP_RESET_UNKNOWN;
    *b = broken[--broken_n], slots_old = 1;
}
static Broken *add(uint64_t place, int kind, int reason) {
    Broken *b = find(place);
    if (b && b->kind == STAYS) return b;
    if (b) drop(b);   // the save's word is the stronger one
    for (int i = 0; broken_n == MOST && i < MOST; i++) if (broken[i].kind != STAYS) drop(&broken[i]);
    if (broken_n == MOST) return NULL;
    b = &broken[broken_n++], slots_old = 1;
    *b = (Broken){.place = place, .kind = kind, .reason = reason, .way = {0, 0, 1}, .tried = -AGAIN_S};
    unknown_n += kind == STAYS;
    return b;
}
static void resets_set(Broken *b, uint32_t resets) {
    if (b->kind != STAYS || b->resets != COOP_RESET_UNKNOWN || resets == COOP_RESET_UNKNOWN) return;
    b->resets = resets, unknown_n--;
}
static void comes_back(Broken *b) { coop_key_forget(b->place), drop(b); }

static void ask(uint64_t place, double t) {
    static unsigned at;
    asked[at % 64].place = place, asked[at++ % 64].at = t;
}
static int asked_lately(uint64_t place) {
    double t = coop_now();
    for (int i = 0; i < 64; i++) if (asked[i].place == place && t - asked[i].at < OURS_S) return 1;
    return 0;
}

// ---- lines

void coop_breaks_line(const char *line) {
    unsigned long long place = 0;
    char what = 0, item[48];
    int reason = 0, kind = 0, n = 0;
    float w[3];
    if (!enabled() || line[1] != ' ') return;
    if (line[2] && line[3] == ' ') {
        if (sscanf(line, "b %c %llx", &what, &place) != 2 || !place) return;
        if (what == 'o') {
            if (sscanf(line, "b o %*x %47s %d", item, &n) == 2 && n > 0 && !strncmp(item, "Item_Ore_", 9)) coop_rewards_ore(item, n > 99 ? 99 : n, place);
            return;
        }
        plat_mutex_lock(&lock);
        Broken *b = find(place);
        if (what == 'k' && late() && sscanf(line, "b k %*x %d %d %f %f %f", &reason, &kind, &w[0], &w[1], &w[2]) == 5 && kind > STAYS) {
            if ((b = add(place, kind, reason)) && b->kind != STAYS) memcpy(b->way, w, sizeof w), b->here |= asked_lately(place), look = 1;
        } else if (what == 'g' && b && b->kind != STAYS) drop(b);
        else if (what == 'r' && b && b->kind == STAYS) comes_back(b);
        plat_mutex_unlock(&lock);
        return;
    }
    int got = sscanf(line, "b %llx %d %c %f %f %f", &place, &reason, &what, &w[0], &w[1], &w[2]);
    if (got < 2 || !place) return;
    plat_mutex_lock(&lock);
    if (what == 'p') {
        unsigned resets = COOP_RESET_UNKNOWN;
        sscanf(line, "b %*x %*d p %u", &resets);
        Broken *b = add(place, STAYS, reason);
        if (b) resets_set(b, resets), look = 1;
    } else if (news_n < 32) {
        news[news_n].place = place, news[news_n].reason = reason;
        if ((news[news_n].has_way = what == 'c' && got == 6)) memcpy(news[news_n].way, w, sizeof w);
        news_n++;
    }
    plat_mutex_unlock(&lock);
}
static int line_of(const Broken *b, char *out, size_t cap) {
    if (b->kind != STAYS) return snprintf(out, cap, "b k %llx %d %d %.4f %.4f %.4f\n", ULL(b->place), b->reason, b->kind, b->way[0], b->way[1], b->way[2]);
    if (b->resets == COOP_RESET_UNKNOWN) return snprintf(out, cap, "b %llx %d p\n", ULL(b->place), b->reason);
    return snprintf(out, cap, "b %llx %d p %u\n", ULL(b->place), b->reason, b->resets);
}
size_t coop_breaks_list(char *out, size_t cap, int *from, int ours) {
    size_t n = 0;
    plat_mutex_lock(&lock);
    for (; *from >= 0 && n + 128 < cap; ++*from) {
        if (*from >= broken_n) { *from = -1; break; }
        if (!ours || broken[*from].ours) n += (size_t)line_of(&broken[*from], out + n, cap - n);
    }
    plat_mutex_unlock(&lock);
    return n;
}

// ---- trees

// What a lumberjack's tree falls by is a part of its own: hits give it the way to fall, and its update then makes the trunk and
// the stump and only after that lets the tree die. A death from outside skips all of it.
#define LUMBER_UPDATE (MAIN + 0xe2b5ac)   // (part, &seconds)
enum { PART_LUMBER = 0x320, AT_OWNER = 0x18, AT_WHAT = 0x50, AT_FLAGS = 0x40, AT_STATE = 0x44, AT_RUNS = 0x48, AT_WAY = 0x1980 };
enum { STANDING = 1, FELLED = 3, FALL_NOW = 1 << 3 };
static uint64_t lumber_part(uint64_t actor) {   // 0 also for low trees, which leave no trunk
    uint64_t part = coop_actor_part(actor, PART_LUMBER), kind = part ? coop_get64(coop_get64(part + AT_WHAT) + 0x150) : 0;
    uint8_t known = 0;
    uint32_t type;
    return part && coop_get64(part + AT_OWNER) == actor && kind && coop_get(kind + 0x9a, &known, 1) && known & 1 && coop_get(kind + 0x90, &type, 4) && !type ? part : 0;
}
static int lumber_state(uint64_t part, uint64_t actor) { return coop_get64(part + AT_OWNER) == actor ? (int)coop_get32(part + AT_STATE) : FELLED; }

static void fell(uint64_t actor, uint64_t part, uint64_t place, const float way[3], int quiet, double t) {
    int k = 0;
    uint32_t flags = coop_get32(part + AT_FLAGS) | FALL_NOW;
    while (k < 16 && falling[k].actor && falling[k].actor != actor) k++;
    if (k == 16) return;
    coop_put(part + AT_WAY, way, 12), coop_put(part + AT_FLAGS, &flags, 4);
    plat_mutex_lock(&lock);
    if (falling[k].actor != actor) quiet_n += quiet, falling[k].quiet = quiet;
    falling[k].place = place, falling[k].actor = actor, falling[k].lumber = part, falling[k].runs = coop_get32(part + AT_RUNS), falling[k].until = t + 15;
    plat_mutex_unlock(&lock);
    rt_log("breaks: tree %016llx falls here too%s", ULL(place), quiet ? ", long felled elsewhere" : "");
}
// The game does not run that update for a tree nobody here has hit, so it is run from here, in frames the game did not.
static void trees_fall(Cpu *c, double t) {
    static float step __attribute__((aligned(16)));
    for (int k = 0; k < 16; k++) {
        uint64_t actor = falling[k].actor, part = falling[k].lumber, gone[16];
        if (!actor) continue;
        int state = coop_thing_state(actor), n = 0;
        if (state >= 0 && state < 7 && lumber_state(part, actor) < FELLED && t < falling[k].until) {
            uint32_t runs = coop_get32(part + AT_RUNS);
            if (runs == falling[k].runs) step = 1.0f / 30, rt_call(c, LUMBER_UPDATE, 2, part, (uint64_t)(uintptr_t)&step), runs = coop_get32(part + AT_RUNS);
            falling[k].runs = runs;
            continue;
        }
        if (t >= falling[k].until) rt_log("breaks: tree %016llx would not fall", ULL(falling[k].place));
        plat_mutex_lock(&lock);   // one felled long ago leaves nothing: its logs are where the others have them
        for (int i = 0; i < trunks_n; i++) if (trunks[i].tree == actor) gone[n++] = trunks[i].trunk, trunks[i--] = trunks[--trunks_n];
        quiet_n -= falling[k].quiet;
        memset(&falling[k], 0, sizeof falling[k]);
        plat_mutex_unlock(&lock);
        char name[48];
        while (n--) if (coop_actor_name(gone[n], name) && strstr(name, "_Trunk")) coop_thing_remove(c, gone[n]);
    }
}

// ---- broken here

static int breaks_it(int reason) {   // by a blow or an element. What drowns, falls, melts or is crushed does so in every game by itself
    return reason == EXPLODED_BY_ANCIENT || reason == FIRE || reason == ICE || (reason >= EXPLODED && reason <= SHOCKED) || reason == LIFE_OVER;
}
void coop_breaks_died(uint64_t actor, int reason) {
    char name[48] = "?";
    if (!enabled() || !breaks_it(reason) || coop_actor_part(actor, COOP_PART_BRAIN) || coop_actor_part(actor, COOP_PART_ITEM) || coop_items_copied(actor)) return;
    uint64_t place = coop_placed(actor), key = place ? place : coop_key(actor);
    if (!key || coop_solo_actor(actor, "(break)")) return;
    coop_actor_name(actor, name);
    if (coop_moves_driven(key)) {   // the game that moves it says when it breaks
        rt_log("breaks: %s (%016llx) broke only here: another game moves it", name, ULL(key));
        return;
    }
    plat_mutex_lock(&lock);
    if (!asked_lately(key)) {
        uint64_t part = place ? lumber_part(actor) : 0;
        int k = 0;
        while (k < 48 && mine[k].place) k++;
        if (k == 48) k = -1;
        if (!part || k < 0) say("b %llx %d\n", ULL(key), reason);   // a tree: once it is known which way
        if (place && k >= 0) {
            coop_ref_set(&mine[k].ref, actor), mine[k].place = place, mine[k].reason = reason, mine[k].lumber = part;
            mine[k].kind = part ? TREE : reason == BURNED ? BURNT : STAYS, mine[k].at = coop_now(), mine[k].gone = 0;
            memcpy(mine[k].way, (float[3]){0, 0, 1}, 12);
        }
        rt_log("breaks: %s (%016llx) broke here (%d)", name, ULL(key), reason);
    }
    plat_mutex_unlock(&lock);
}
void coop_breaks_fused(uint64_t actor) {
    uint64_t place = coop_placed(actor);
    if (!place || !enabled() || !late()) return;
    plat_mutex_lock(&lock);
    Broken *b = add(place, FUSED, 0);
    if (b && b->kind == FUSED) b->here = b->ours = 1, say("b k %llx 0 3 0 0 1\n", ULL(place));
    plat_mutex_unlock(&lock);
}
static void ours(double t) {   // under the lock: what becomes of what broke here
    for (int k = 0; k < 48; k++) {
        __typeof__(mine[0]) *m = &mine[k];
        if (!m->place) continue;
        if (m->lumber) {
            uint64_t actor = m->ref.actor;
            int there = coop_get64(m->lumber + AT_OWNER) == actor;
            if (there && lumber_state(m->lumber, actor) < FELLED && t - m->at < 20) continue;
            float w[3];
            if (there && coop_get(m->lumber + AT_WAY, w, 12) && isfinite(w[0] + w[1] + w[2])) memcpy(m->way, w, 12), say("b %llx %d c %.4f %.4f %.4f\n", ULL(m->place), m->reason, w[0], w[1], w[2]);
            else say("b %llx %d\n", ULL(m->place), m->reason);
            m->lumber = 0;
        }
        if (coop_ref(&m->ref) && t - m->at < 30) continue;
        if (!m->gone) m->gone = t;
        if (t - m->gone < 0.5) continue;     // the save is written a moment later
        int stays = coop_key_gone(m->place, NULL) == 1;
        Broken *b = stays || (m->kind && late()) ? add(m->place, stays ? STAYS : m->kind, m->reason) : NULL;
        if (b) {
            char line[160];
            b->here = b->ours = 1, b->tried = t;
            if (stays) resets_set(b, coop_key_resets(m->place));
            else memcpy(b->way, m->way, 12);
            line_of(b, line, sizeof line), coop_say(line);
        }
        rt_log("breaks: %016llx %s", ULL(m->place), stays ? "stays broken" : b ? "is gone until its area loads again" : "comes back with its area");
        m->place = 0;
    }
}

// ---- broken elsewhere

void coop_breaks_made(uint64_t actor, uint64_t maker) {
    if (!enabled() || (!__atomic_load_n(&broken_n, __ATOMIC_RELAXED) && !__atomic_load_n(&quiet_n, __ATOMIC_RELAXED))) return;
    uint64_t place = maker ? 0 : coop_placed(actor);
    if (!maker && !place) return;
    plat_mutex_lock(&lock);
    if (maker) {
        for (int k = 0; k < 16; k++) if (falling[k].quiet && falling[k].actor == maker && trunks_n < 16) trunks[trunks_n].tree = maker, trunks[trunks_n++].trunk = actor;
    } else {
        Broken *b = find(place);
        if (b && b->kind != STAYS && b->here) {
            drop(b), say("b g %llx\n", ULL(place));
            rt_log("breaks: %016llx grew back", ULL(place));
        } else if (b && coming_n < 64) coming[coming_n++] = (Coming){.place = place, .actor = actor, .record = coop_record_of(actor), .listed = 1, .at = coop_now()};
    }
    plat_mutex_unlock(&lock);
}

typedef struct { uint64_t actor, place; int reason, kind, quiet; float way[3]; } Todo;
typedef struct { Todo todo[A_FRAME]; uint64_t wake[4]; int n, wakes, whole; double t; } Work;
static void to_do(Work *w, uint64_t actor, const Broken *b, uint64_t place, int reason, const float *way) {
    Todo *d = &w->todo[w->n++];
    *d = (Todo){actor, place, reason, b ? b->kind : STAYS, b && b->kind != STAYS, {0, 0, 1}};
    if (way) memcpy(d->way, way, 12);
}
static int listed(Work *w, uint64_t actor, Broken *b) {   // is it to break here now?
    if (w->n == A_FRAME || !coop_thing_live(actor) || w->t - b->tried < AGAIN_S) return 0;
    if (b->kind == STAYS ? b->resets == COOP_RESET_UNKNOWN || !coop_life(actor) : b->here) return 0;
    if (coop_solo_actor(actor, "(another game's break)")) return 0;
    b->tried = w->t, b->here = 1;
    to_do(w, actor, b, b->place, b->reason, b->way);
    return 1;
}
static void later(uint64_t actor, int i, double t) {
    if (coming_n == 64) return;
    coming[coming_n] = (Coming){.place = news[i].place, .actor = actor, .record = coop_record_of(actor), .reason = news[i].reason, .has_way = news[i].has_way, .at = t};
    memcpy(coming[coming_n++].way, news[i].way, 12);
}
static void newly(Work *w, uint64_t actor, int i) {
    if (w->n == A_FRAME || coop_solo_actor(actor, "(another game's break)")) return;
    if (coop_thing_live(actor)) to_do(w, actor, NULL, news[i].place, news[i].reason, news[i].has_way ? news[i].way : NULL);
    else later(actor, i, w->t);
}
static int each(uint64_t actor, const char *name, void *ctx) {
    Work *w = ctx;
    uint64_t place = coop_placed(actor);
    (void)name;
    if (!place) return 0;
    for (int i = 0; i < news_n; i++) if (news[i].place == place) { newly(w, actor, i), news[i].place = 0; break; }
    Broken *b = w->whole ? find(place) : NULL;
    if (b) listed(w, actor, b);
    return 0;
}
static void theirs(Work *w) {   // under the lock
    static double next;
    static unsigned moons;
    if (moons != coop_moons_seen()) {
        int back = 0, was = broken_n;
        moons = coop_moons_seen();
        for (int i = broken_n; i--;)
            if (broken[i].kind != STAYS) drop(&broken[i]), back++;
            else if (resets_set(&broken[i], coop_keys_ready() ? coop_key_resets(broken[i].place) : COOP_RESET_UNKNOWN), coop_comes_back(broken[i].resets)) comes_back(&broken[i]), back++;
        if (was) rt_log("breaks: a Blood Moon: %d of %d broken things come back", back, was);
    }
    for (int i = broken_n; unknown_n && i-- && coop_keys_ready();) {   // an older game's list
        Broken *b = &broken[i];
        if (b->kind != STAYS || b->resets != COOP_RESET_UNKNOWN) continue;
        resets_set(b, coop_key_resets(b->place));
        if (coop_comes_back(b->resets)) say("b r %llx\n", ULL(b->place)), comes_back(b);
        else if (b->resets != COOP_RESET_NONE) say("b %llx %d p %u\n", ULL(b->place), b->reason, b->resets);
    }
    for (int i = 0; i < coming_n; i++) {
        Coming *m = &coming[i];
        uint64_t record = m->actor ? m->record : coop_record(m->place), actor = m->actor ? m->actor : record ? coop_record_actor(record) : 0;
        int over = w->t - m->at > COMING_S || (m->actor ? coop_record_of(actor) != record : !record && w->t - m->at > 2 && coop_records_ready());
        if (!over && record && !actor && !m->woken && w->wakes < 4) m->woken = 1, w->wake[w->wakes++] = record;   // the game makes an actor of it
        if (!over && !coop_thing_live(actor)) continue;
        if (!over && w->n == A_FRAME) break;
        Broken *b = over ? NULL : find(m->place);
        if (b) listed(w, actor, b);
        else if (!over && !m->listed) to_do(w, actor, NULL, m->place, m->reason, m->has_way ? m->way : NULL);
        coming[i--] = coming[--coming_n];
    }
    for (int i = 0; i < news_n; i++) {       // made in play
        uint64_t actor = coop_key_made(news[i].place) ? coop_made_actor(news[i].place) : 0;
        if (actor) newly(w, actor, i), news[i].place = 0;
    }
    w->whole = broken_n && (look || w->t >= next || next - w->t > LOOK_S);
    if (w->whole) look = 0, next = w->t + LOOK_S;
    if (news_n || w->whole) coop_actor_each(each, w);
    for (int i = 0; i < news_n; i++) if (news[i].place) later(0, i, w->t);
    news_n = 0;
    for (int i = 0; w->whole && i < broken_n; i++) {   // what stands there as scenery still
        const Broken *b = &broken[i];
        uint64_t record = b->here || w->t - b->tried < AGAIN_S || coming_n == 64 ? 0 : coop_record(b->place);
        if (record && !coop_record_actor(record) && (b->kind != STAYS || coop_key_gone(b->place, NULL) != 1)) coming[coming_n++] = (Coming){.place = b->place, .listed = 1, .at = w->t};
    }
    for (int i = 0; i < w->n; i++) {
        Broken *b = find(w->todo[i].place);
        if (b) b->here = 1, b->tried = w->t;
        ask(w->todo[i].place, w->t);
    }
}

// How a thing dies here is a row of its own table, by the reason. The same reason is right unless that row waits for a word from
// the thing's own mind, which it gives only when it was hit here (an ore deposit); or it drops ores, which the miner has for all.
// Then it melts: that is gone without a drop, until the game brings it back.
#define DEATH_ROW (MAIN + 0x1b4c180)      // (life part, reason)
#define ROW_DOES (MAIN + 0x1b4f9dc)       // each: (row), a pointer to the value
#define ROW_DROPS (MAIN + 0x1b4febc)
#define ROW_IGNORES (MAIN + 0x1b4f910)
#define ROW_WAITS (MAIN + 0x1b4fa4c)
static int row_says(Cpu *c, uint64_t row, uint64_t what) {
    uint8_t yes = 0;
    return row && coop_get(rt_call(c, what, 1, row), &yes, 1) && yes;
}
static int reason_here(Cpu *c, uint64_t actor, const char *name, int reason) {   // -1: it cannot be
    enum { DELETES = 2, FADES = 3 };
    uint64_t life = coop_actor_part(actor, COOP_PART_LIFE), row = life ? rt_call(c, DEATH_ROW, 2, life, (uint64_t)reason) : 0;
    if (!life) return -1;
    if (row && !row_says(c, row, ROW_WAITS) && !(coop_mining_kind(name) && row_says(c, row, ROW_DROPS))) return reason;
    if (!strcmp(name, "Obj_Mineral_B_02")) return -1;   // part of an event
    if (!(row = rt_call(c, DEATH_ROW, 2, life, (uint64_t)MELTED))) return -1;
    uint32_t does = coop_get32(rt_call(c, ROW_DOES, 1, row));
    return (does == DELETES || does == FADES) && !row_says(c, row, ROW_IGNORES) && !row_says(c, row, ROW_WAITS) && !row_says(c, row, ROW_DROPS) ? MELTED : -1;
}
static void break_here(Cpu *c, const Todo *d, double t) {
    char name[48] = "?";
    uint64_t tree = felling() ? lumber_part(d->actor) : 0;
    coop_actor_name(d->actor, name);
    if (tree && lumber_state(tree, d->actor) == STANDING) { fell(d->actor, tree, d->place, d->way, d->quiet, t); return; }
    if (d->quiet) {   // long gone elsewhere: no flames, nothing dropped
        if (d->kind != TREE) rt_log("breaks: %s (%016llx) is gone elsewhere: %s", name, ULL(d->place), coop_thing_remove(c, d->actor) ? "here too" : "it stays here");
        return;
    }
    int reason = reason_here(c, d->actor, name, d->reason), done = reason < 0 ? -1 : coop_thing_die(c, d->actor, reason);
    rt_log("breaks: %s (%016llx) broke elsewhere (%d): here %s (%d)", name, ULL(d->place), d->reason, done > 0 ? "too" : done ? "it cannot" : "it will not", reason);
}

// ---- ores

// A boulder rolls its ores when it loads, in each game for itself, and lets go of them when it is moved. Who moves it has them
// lying there and tells the others; theirs lets nothing go.
enum { INSIDE = 8, BOULDERS = 64 };
static struct { uint32_t id; uint64_t place; int n; struct { char item[40]; int n; } in[INSIDE]; } boulder[BOULDERS];
static void ore_say(uint64_t place, const char *item, int n) {
    say("b o %llx %s %d\n", ULL(place), item, n);
    rt_log("breaks: %d %s mined here: everyone gets them", n, item);
}
void coop_ore_dropped(uint64_t dropper, const char *item, int n) {
    if (!enabled() || coop_self() < 0 || n < 1 || !item || strncmp(item, "Item_Ore_", 9)) return;
    uint64_t place = coop_placed(dropper);
    if (!place) place = coop_key(dropper);
    plat_mutex_lock(&lock);
    int told = asked_lately(place);
    plat_mutex_unlock(&lock);
    if (!told) ore_say(place, item, n);
}
void coop_ore_reserved(uint64_t dropper, const char *item, int n, int first) {
    static unsigned next;
    uint32_t id = coop_get32(dropper + 0x10);
    if (!enabled() || coop_self() < 0 || !id) return;
    plat_mutex_lock(&lock);
    int k = 0;
    while (k < BOULDERS && boulder[k].id != id) k++;
    if (first) {
        if (k == BOULDERS) k = (int)(next++ % BOULDERS);
        boulder[k].id = id, boulder[k].n = 0, boulder[k].place = coop_placed(dropper);
    } else if (k < BOULDERS && item && n > 0 && !strncmp(item, "Item_Ore_", 9) && boulder[k].n < INSIDE) {
        snprintf(boulder[k].in[boulder[k].n].item, sizeof boulder[k].in[0].item, "%s", item);
        boulder[k].in[boulder[k].n++].n = n;
    }
    plat_mutex_unlock(&lock);
}
void coop_ore_released(uint32_t id) {   // the hook of the boulder's letting go
    __typeof__(boulder[0]) b = {0};
    if (!enabled() || coop_self() < 0 || !id) return;
    plat_mutex_lock(&lock);
    for (int k = 0; k < BOULDERS; k++) if (boulder[k].id == id) b = boulder[k], boulder[k].id = 0;
    plat_mutex_unlock(&lock);
    if (b.place && !coop_moves_theirs(b.place)) for (int i = 0; i < b.n; i++) ore_say(b.place, b.in[i].item, b.in[i].n);
}
static void boulders_keep(double t) {   // those that another player moves let nothing go here, as when the game itself forbids it
    enum { PART_DROPS = 0x1e8, MAY_DROP = 0x33d6 };
    static double next;
    uint64_t moved[128];
    char name[48];
    if (t < next && next - t < 1) return;
    next = t + 0.5;
    for (int i = coop_moves_copies(moved, 128); i--;) {
        uint64_t part = coop_actor_name(moved[i], name) && coop_mining_kind(name) == COOP_ORE_BOULDER ? coop_actor_part(moved[i], PART_DROPS) : 0;
        uint8_t may;
        if (part && coop_get(part + MAY_DROP, &may, 1) && may & 1) may &= 0xfe, coop_put(part + MAY_DROP, &may, 1);
    }
}

void coop_breaks_tick(Cpu *c, double t) {
    static Work w;
    if (!enabled()) return;
    w.n = w.wakes = 0, w.t = t;
    trees_fall(c, t);
    plat_mutex_lock(&lock);
    ours(t);
    theirs(&w);
    plat_mutex_unlock(&lock);
    for (int i = 0; i < w.wakes; i++) coop_record_wake(c, w.wake[i]);
    for (int i = 0; i < w.n; i++) break_here(c, &w.todo[i], t);
    boulders_keep(t);
}
