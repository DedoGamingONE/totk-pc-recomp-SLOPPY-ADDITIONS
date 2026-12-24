// Shots that everyone sees and can be hit by. Link's arrow is shot in every world: his figure there shoots a real one from its own bow,
// aimed as he aimed, while his own decides what is hit. A rod's ball is a thing like any other let go (coop_items.c), without its
// blow. What is fused to an arrow, a weapon or a shield and goes off, goes off in every world. 1.4.3.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "coop_body.h"
#include "coop_figures.h"
#include "coop_game.h"
#include "coop_hooked.h"
#include "coop_items.h"
#include "coop_player.h"
#include "coop_strike.h"
#include "host.h"

#define MAIN 0x7000000000ull
#define SHOOT (MAIN + 0x1b76274)          // (gear): lets the arrow on its string go
#define ARROW_STATE (MAIN + 0x7307e8)     // (arrow part, state, 0)
#define NO_BLOWS (MAIN + 0x2833dc)        // (part that hits, kind of blow)
#define EFFECT_KEY (MAIN + 0xc96fc4)      // (player of effects or sounds, &key, name)
#define PLAY_EFFECT (MAIN + 0x28def64)    // (effects, &key, &handle)
#define PLAY_SOUND (MAIN + 0x28e0ed8)     // (sounds, &key, &handle)
enum { PART_ARROW = 0x440, PART_SHOOTER = 0x448, PART_BLOWS = 0x428, PART_EFFECTS = 0x68 };
enum { ASLEEP, READY, FLYING, STUCK };    // an arrow's state, at 0x24 of its part
enum { ON_STRING = 0x3efc, ARROW_POOL = 0x3ef8 };   // in the gear: the place in the pool of the arrow on the string, -1 none; which pool

// ---- arrows

static int arrow_state(uint64_t arrow) { uint64_t p = coop_actor_part(arrow, PART_ARROW); return p ? (int)coop_get32(p + 0x24) : -1; }
int coop_shots_flying(uint64_t arrow) { return arrow_state(arrow) == FLYING; }
int coop_shots_stuck(uint64_t arrow) { return arrow_state(arrow) == STUCK; }
void coop_shots_sleep(Cpu *c, uint64_t arrow) {
    uint64_t p = coop_actor_part(arrow, PART_ARROW);
    if (p) rt_call(c, ARROW_STATE, 3, p, (uint64_t)ASLEEP, (uint64_t)0);
}
static uint64_t fused_to_arrow(uint64_t arrow) {
    uint64_t p = coop_actor_part(arrow, PART_ARROW), link = p ? coop_get64(p + 0x130) : 0;
    return coop_object(link) && coop_get32(link + 0x18) & 0xff ? coop_linked(link) : 0;
}

// What is fused to an arrow of ours, until it goes off.
static PlatMutex lock = PLAT_MUTEX_INIT;
static struct { uint64_t arrow, thing; } on_arrow[16];

// To the game a figure is a villager: an arrow bounces off it, harmless, and drops. So with duels on, each of ours is followed: when it
// bounces off something and a friend is right there on its way, it hit them. One that sticks where it is hit a wall. In every blow
// of a duel the weapon decides, not the armour: an arrow takes a heart.
static struct { uint64_t arrow; float speed[3], last[3]; int stuck; double until; } flying[8];
enum { ARROW_QUARTERS = 4 };
#define FLIES_S 4.0
#define FALLS_S 0.3
#define FALLEN_M 0.02f
#define REACH_M 5.0f   // what an arrow flies in a frame, and more: it is last seen before the frame it hits in
#define TALL_M 1.7f
#define WIDE_M 0.6f
static void follow(uint64_t arrow, const float speed[3]) {
    static int at;
    if (!cfg_bool("TOTK_COOP_DUEL") || !game_player_pos(flying[at].last)) return;
    flying[at].arrow = arrow, flying[at].stuck = 0, flying[at].until = coop_now() + FLIES_S, memcpy(flying[at].speed, speed, 12), at = (at + 1) % 8;
}
// How near somebody who stands there comes to the next REACH_M from a, that way.
static float beside(const float a[3], const float way[3], const float feet[3]) {
    float best = INFINITY, whole = way[0] * way[0] + way[1] * way[1] + way[2] * way[2];
    for (int i = 0; i <= 8 && whole > 1e-6f; i++) {   // up his body
        float to[3] = {feet[0] - a[0], feet[1] + TALL_M * (float)i / 8 - a[1], feet[2] - a[2]}, off = 0;
        float u = fminf(fmaxf((to[0] * way[0] + to[1] * way[1] + to[2] * way[2]) / whole, 0), REACH_M / sqrtf(whole));
        for (int k = 0; k < 3; k++) off += powf(u * way[k] - to[k], 2);
        best = fminf(best, sqrtf(off));
    }
    return best;
}
static void bounced(const float a[3], const float way[3]) {
    CoopTag tag[COOP_PLAYERS];
    int n = coop_player_tags(tag, COOP_PLAYERS), who = -1;
    float best = WIDE_M;
    for (int k = 0; k < n; k++) {
        float off = tag[k].stale || tag[k].down || tag[k].dying || !tag[k].same_map ? INFINITY : beside(a, way, tag[k].feet);
        if (off < best) best = off, who = tag[k].id;
    }
    if (who < 0) return;
    coop_items_say("i h %d %x 1 2 1 %d 1 0 100000000000001 0 %.3f %.3f %.3f %.3f %.3f %.3f\n", coop_self(), who, ARROW_QUARTERS, a[0], a[1], a[2], way[0], way[1], way[2]);
    rt_log("shots: our arrow hit player %d", who);
}
void coop_shots_tick(double t) {
    for (int i = 0; i < 8; i++) {
        float p[3];
        if (!flying[i].arrow) continue;
        if (t > flying[i].until || !coop_actor_place(flying[i].arrow, p)) { flying[i].arrow = 0; continue; }
        if (!flying[i].stuck) {
            if ((flying[i].stuck = coop_shots_stuck(flying[i].arrow))) flying[i].until = t + FALLS_S;
            memcpy(flying[i].last, p, sizeof p);
        } else if (p[1] < flying[i].last[1] - FALLEN_M) bounced(flying[i].last, flying[i].speed), flying[i].arrow = 0;
    }
}

static void link_shot(uint64_t arrow, const float speed[3], const float from[3]) {
    char name[48] = "-";
    uint64_t thing = arrow ? fused_to_arrow(arrow) : 0;
    if (!arrow) return;
    if (thing) {
        static int at;
        if (!coop_actor_name(thing, name)) strcpy(name, "-");
        plat_mutex_lock(&lock);
        on_arrow[at].arrow = arrow, on_arrow[at].thing = thing, at = (at + 1) % 16;
        plat_mutex_unlock(&lock);
    }
    coop_items_say("i s %d %llx %.3f %.3f %.3f %.5f %.5f %.5f %s\n", coop_self(), (unsigned long long)arrow, speed[0], speed[1], speed[2], from[0], from[1], from[2], name);
    coop_item_share(arrow, ITEM_ARROW, NULL);
    follow(arrow, speed);
}
// Every launch of the game passes here, before and after; the shooter is who or what shoots.
static struct { uint64_t figure, arrow[COOP_VOLLEY]; const CoopShot *shot; int n, most, asked; } theirs;   // the figure that shoots right now (the game thread)
static uint64_t shooter_of(uint64_t part) { return part ? coop_get64(part + 0x18) : 0; }
void coop_shot_before(uint64_t part, uint64_t from, uint64_t way) {
    if (!theirs.figure || shooter_of(part) != theirs.figure) return;
    const CoopShot *s = &theirs.shot[theirs.asked < theirs.most ? theirs.asked : theirs.most - 1];   // a bow may shoot several at once
    theirs.asked++;
    if (from) coop_put(from, s->from, 12);
    if (way) coop_put(way, s->way, 12);
}
void coop_shot(uint64_t part, uint64_t shot, const float from[3], const float way[3]) {
    uint64_t shooter = shooter_of(part), link = game_player_actor();
    if (!shooter || !shot || !link || !coop_items_on() || coop_self() < 0) return;
    if (theirs.figure && shooter == theirs.figure) {
        if (theirs.n < COOP_VOLLEY) theirs.arrow[theirs.n++] = coop_linked(shot + 0x20);
    } else if (shooter == link) link_shot(coop_linked(shot + 0x20), from, way);
    // A rod's ball comes from what is fused to Link's weapon, in his hand or thrown; a ball may shoot on (lightning over water).
    else if (coop_fused_to(coop_worn(link, 0)) == shooter || coop_item_ours(shooter) == ITEM_BALL || coop_item_wielder(shooter))
        coop_item_share(coop_linked(shot + 0x20), ITEM_BALL, NULL);
}

// The game says how a ball's flight ended just before it puts the ball back.
static struct { uint64_t actor; int why; } last_end;   // under the lock
void coop_shot_why(uint64_t actor, int why) {
    plat_mutex_lock(&lock);
    last_end.actor = actor, last_end.why = why;
    plat_mutex_unlock(&lock);
}
void coop_shot_end(uint64_t actor) {
    int kind = coop_item_ours(actor);
    if (kind != ITEM_BALL && kind != ITEM_ARROW) return;
    plat_mutex_lock(&lock);
    int why = kind == ITEM_BALL && last_end.actor == actor ? last_end.why : 0;
    last_end.actor = 0;
    plat_mutex_unlock(&lock);
    coop_item_ended(actor, why);
}

// ---- another player's

// The arrow on the string has its place in one of the shooter's pools: those by their key in a table (0x38 bytes an entry), each with a
// row of places (0xf8 bytes): the arrow's link at 0x20, its state at 0xde, the state asked for at 0xdf and whether one is at 0xe0.
static uint64_t pool_place(uint64_t shooter, uint32_t key, int at, uint32_t *places) {
    uint64_t table = shooter ? coop_get64(shooter + 0x20) : 0;
    uint32_t size = shooter ? coop_get32(shooter + 0x2c) : 0;
    if (!coop_object(table) || !key || at < 0 || !size || size > 4096) return 0;
    for (uint32_t n = 0, i = key % size; n < size; n++, i = (i + 1) % size) {
        uint64_t entry = table + 0x38 * (uint64_t)i;
        uint32_t its = coop_get32(entry);
        if (its != key && its) continue;
        uint64_t row = its ? coop_get64(entry + 0x10) : 0;
        if (places) *places = its ? coop_get32(entry + 8) : 0;
        return coop_object(row) ? row + 0xf8 * (uint64_t)at : 0;
    }
    return 0;
}
static int place_ready(uint64_t place) {   // as the game asks: what it will be counts, else what it is
    uint8_t s[3];
    return place && coop_get(place + 0xde, s, 3) && (s[2] ? s[1] : s[0]) == READY;
}
// The gear of a figure loses its arrow in the next frame, but the arrow stays ready, and while one is the game gives it no other.
void coop_shots_string(uint64_t figure) {
    uint64_t gear = coop_actor_part(figure, COOP_PART_WORN);
    uint32_t n = 0;
    if (!gear || (int32_t)coop_get32(gear + ON_STRING) >= 0) return;
    uint64_t row = pool_place(coop_actor_part(figure, PART_SHOOTER), coop_get32(gear + ARROW_POOL), 0, &n);
    for (int32_t i = 0; row && i < (int32_t)n && i < 64; i++)
        if (place_ready(row + 0xf8 * (uint64_t)i)) { coop_put(gear + ON_STRING, &i, 4); return; }
}
// Shoots what its player shot at once: up to most arrows, each on its own way. How many flew, in arrow[]; its bow may have more on the
// string than were shot (his held other arrows), and those go back.
int coop_shots_fire(Cpu *c, int player, const CoopShot *shot, int most, uint64_t arrow[COOP_VOLLEY]) {
    uint64_t figure = coop_figure_of(player), gear = coop_actor_part(figure, COOP_PART_WORN);
    if (!gear || most < 1) return 0;
    if ((int32_t)coop_get32(gear + ON_STRING) < 0) coop_figure_nock(c, figure);
    uint64_t place = pool_place(coop_actor_part(figure, PART_SHOOTER), coop_get32(gear + ARROW_POOL), (int32_t)coop_get32(gear + ON_STRING), NULL);
    uint8_t state[3];
    if (!place_ready(place)) {   // it was shot, or put away: another next time
        coop_put(gear + ON_STRING, &(int32_t){-1}, 4);
        return 0;
    }
    uint64_t first = coop_linked(place + 0x20);
    memset(&theirs, 0, sizeof theirs);
    theirs.figure = figure, theirs.shot = shot, theirs.most = most;
    int open = coop_links_open(), n = 0;
    rt_call(c, SHOOT, 1, gear);
    coop_links_close(open);
    theirs.figure = 0;
    for (int i = 0; i < theirs.n; i++)
        if (!theirs.arrow[i]) continue;
        else if (n < most) arrow[n++] = theirs.arrow[i];
        else coop_shots_sleep(c, theirs.arrow[i]);
    if (!n && coop_get(place + 0xde, state, 3) && state[2] && state[1] == FLYING) arrow[n++] = first;   // it goes with the next step
    if (n) coop_put(gear + ON_STRING, &(int32_t){-1}, 4);   // or the game would put it to sleep with the next one
    static int logged;
    if (n && (theirs.n > 1 || most > 1) && logged < 20) logged++, rt_log("shots: player %d shot %d at once, the figure's bow %d", player, most, theirs.n);
    return n;
}
// The arrow or ball ended in its owner's world, there. An arrow of ours that ended by itself has had its end.
void coop_shots_end_copy(Cpu *c, uint64_t actor, int arrow, const float at[3], int why) {
    enum { HIT = 3 };   // and up: it hit something; else it went too far or took too long
    CoopSpot s = {.q = {0, 0, 0, 1}};
    CoopSpot now;
    if (arrow && arrow_state(actor) != FLYING) return;
    if (coop_body_spot(coop_body(actor), &now)) s = now;
    memcpy(s.p, at, 12), coop_thing_put(c, actor, &s);
    if (arrow) { coop_shots_sleep(c, actor); return; }
    static uint64_t key, handle;
    const char *name = why >= HIT ? "Explode" : "RodBall_Disappear";
    uint64_t play = coop_actor_part(actor, PART_EFFECTS), element = coop_actor_part(actor, COOP_PART_ELEMENT);
    for (int sound = 0; play && sound < 2; sound++) {
        uint64_t by = coop_get64(play + 0x70 + 8 * (uint64_t)sound);
        if (!coop_object(by)) continue;
        key = handle = 0;
        rt_call(c, EFFECT_KEY, 3, by, (uint64_t)(uintptr_t)&key, (uint64_t)(uintptr_t)name);
        rt_call(c, sound ? PLAY_SOUND : PLAY_EFFECT, 3, by, (uint64_t)(uintptr_t)&key, (uint64_t)(uintptr_t)&handle);
    }
    static const uint64_t kNoElement[] = {MAIN + 0xb2b804, MAIN + 0x1b2fcfc, MAIN + 0x1b2ff18};   // (element part, 0, all): fire, ice, lightning out
    for (int i = 0; element && i < 3; i++) rt_call(c, kNoElement[i], 3, element, (uint64_t)0, (uint64_t)0xffffffff);
}
void coop_shots_harmless(Cpu *c, uint64_t ball) {   // its element stays; its blow is its owner's to deal
    enum { BULLET = 18 };
    uint64_t p = coop_actor_part(ball, PART_BLOWS);
    if (p) rt_call(c, NO_BLOWS, 2, p, (uint64_t)BULLET);
}

// ---- what is fused goes off

static int no_effect(int reason) { return reason == 7 || reason == 12 || reason == 13; }   // picked up, taken off, lost
int coop_shots_died(uint64_t actor, int reason) {
    char name[48];
    float at[3] = {0};
    uint64_t link = game_player_actor(), arrow = 0;
    if (!coop_items_on() || coop_self() < 0) return 0;
    for (int shield = 0; link && shield < 2; shield++)
        if (!no_effect(reason) && coop_fused_to(coop_worn(link, shield ? 4 : 0)) == actor) {
            if (!coop_actor_name(actor, name)) strcpy(name, "?");
            coop_items_say("i f %d %x %s %d\n", coop_self(), shield, name, reason);
            return 0;
        }
    plat_mutex_lock(&lock);
    for (int i = 0; i < 16; i++) if (on_arrow[i].thing == actor) arrow = on_arrow[i].arrow, memset(&on_arrow[i], 0, sizeof on_arrow[i]);
    plat_mutex_unlock(&lock);
    if (!arrow) {   // or the thing itself knows its arrow
        uint64_t p = coop_actor_part(actor, COOP_PART_ATTACH), on = p && coop_get32(p + 0x428) & 2 ? coop_linked(p + 0x2f0) : 0;
        if (on && coop_item_ours(on) == ITEM_ARROW) arrow = on;
    }
    if (!arrow) return 0;
    if (!no_effect(reason) && coop_actor_place(actor, at))
        coop_items_say("i e %d %llx %.3f %.3f %.3f %d\n", coop_self(), (unsigned long long)arrow, at[0], at[1], at[2], reason);
    return 1;
}

// ---- hits

// A copy hits nothing in this world but its player: its owner's world has that same hit. What a copy makes (the fire or the blast it
// goes off with) counts as the copy. Asked for every hit on job threads: no lock.
static uint64_t made[64];
static unsigned made_n;
static int made_by_copy(uint64_t actor) {
    for (int i = 0; i < 64; i++) if (__atomic_load_n(&made[i], __ATOMIC_RELAXED) == actor) return 1;
    return 0;
}
static int harmless(uint64_t actor) { return actor && (coop_item_is_copy(actor) || (__atomic_load_n(&made_n, __ATOMIC_RELAXED) && made_by_copy(actor))); }
void coop_shots_made(uint64_t actor, uint64_t maker) {
    if (harmless(maker)) __atomic_store_n(&made[__atomic_fetch_add(&made_n, 1, __ATOMIC_RELAXED) % 64], actor, __ATOMIC_RELAXED);
    else if (__atomic_load_n(&made_n, __ATOMIC_RELAXED))   // a new actor at an old one's address
        for (int i = 0; i < 64; i++) if (__atomic_load_n(&made[i], __ATOMIC_RELAXED) == actor) __atomic_store_n(&made[i], 0, __ATOMIC_RELAXED);
}
int coop_hit_refused(uint64_t from, uint64_t target, uint64_t sensor) { (void)target, (void)sensor; return harmless(from); }

// An arrow of ours hit another player's figure: the blow is theirs, once. The game's record of it as filled in: 0x1c0 bytes.
void coop_shots_line(char kind, int player, unsigned which, const char *rest) {
    char name[48];
    int reason;
    if (kind == 'f') {
        if (sscanf(rest, "%47s %d", name, &reason) == 2) coop_figure_burst(player, which != 0, reason, name);
        return;
    }
    CoopHit h = {0};
    unsigned long long attr;
    if ((int)which != coop_self() || !cfg_bool("TOTK_COOP_DUEL")) return;
    if (sscanf(rest, "%d %d %d %d %f %f %llx %x %f %f %f %f %f %f", &h.type, &h.intensity, &h.knock, &h.power, &h.factor, &h.impulse, &attr, &h.elem, &h.from[0], &h.from[1],
               &h.from[2], &h.vel[0], &h.vel[1], &h.vel[2]) != 14) return;
    if (coop_team_mate(player)) { rt_log("shots: player %d is a team mate: their arrow does no harm", player); return; }
    h.attr = attr, h.spare = h.fixed = 1;
    rt_log("shots: player %d's arrow hit us (%d x %.2f): %s", player, h.power, h.factor, coop_strike_as(&h) ? "felt" : "not felt, the game's damage is not ours here");
}
// The game's own business after Link has shot is not a figure's (coop_hooks.c).
int coop_figure_eu(uint64_t gear) { return gear && coop_figure_player(coop_get64(gear + 0x18)) >= 0; }
