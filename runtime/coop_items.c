#include "coop_items.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_body.h"
#include "coop_figures.h"
#include "coop_game.h"
#include "coop_hooked.h"
#include "coop_math.h"
#include "coop_pins.h"
#include "coop_places.h"
#include "coop_player.h"
#include "coop_solo.h"
#include "host.h"

#define MAIN 0x7000000000ull
#define PICK_UP_CHECKED (MAIN + 0x1bd9f24)   // (item part, 0): the button's way, with the game's checks (room in the pouch)
#define PICK_UP (MAIN + 0x1bd80b8)           // (item part, 0)
#define FUSE_WITH (MAIN + 0x1b23ed0)         // (attach part, link to who fuses it)
#define WIELDER (MAIN + 0x2fb468)            // (piece part): who has it
enum { STATE_LIVE = 4, ASKED_AT = 0x28, ASKED_DELETE = 0x20000 };   // of an actor

// Lines, all of the owner's number for it (its actor's address there):
//   i o|w <owner> <id> <name> <place> <turn 3x3> [ @<fused>| !p| !a| !as] [ ~<speed>]   here it is; w: gear, ball or arrow
//   i x <owner> <id>                       gone
//   i c|g|t|k <owner> <id> <player>        player asks for it; it is theirs; it was another's already; they have it
//   i e <owner> <id> <place> <reason>      it went off, as the game counts deaths
//   i p <owner> <id> <place> <why>         a shot's end
//   i s <owner> <id> <from> <way> <fused>  an arrow left Link's bow
//   i h, i f                               coop_shots.c
//   i y                                    coop_ambush.c
//   i b <owner> <id> <name> <place> <turn 3x3>   a Bright Bloom seed's light
enum { MOST = 64, LIGHTS = 128, LIGHT_TRIES = 6 };
#define AGAIN_S 1.0            // a thing that rests is told again this often: whoever came in late learns of it
#define SEND_S (1 / 31.0)      // one that moves, not more often than this
#define GRANT_S 5.0            // whoever was given it and has not taken it by then does not get it
#define STALE_S 4.0            // not told of for so long: its owner is gone
#define LIGHT_M 150.0f         // a light is made once this player is so near
#define REACH_M 250.0f         // no copy farther than the world is loaded
#define AHEAD_S 0.06           // how far a moving copy runs ahead of the last line
#define MAKING_S 5.0
#define TAKING_S 2.0           // the game picks it up within this, or not at all: the pouch is full

enum { NOBODY = -1, TAKEN = -2 };
typedef struct {
    CoopRef ref;               // a free place while id is 0
    uint64_t id;
    char name[48], fused[48];
    int kind, claimed;
    float pos[3], turn[9];     // as last sent
    double sent, granted, over;   // over: when it ended here, 0 not yet
} Mine;
enum { SHOWN, CLAIMED, GRANTED, TAKING, LOST };
typedef struct {
    int owner;
    uint64_t id;
    double seen;               // the last line about it; a free place at 0
    char name[48], fused[48];
    CoopSpot spot;
    float speed[3];
    double at, changed;        // when that place came, and the last that differed
    CoopRef ref;               // the copy
    uint64_t order;            // or the game's ticket for it (the game thread's alone, as the next)
    double ordered;
    int state, way;            // how it was to be taken: 0 the button, 1 the game's own reach, 2 fused
    double asked;
    uint8_t fuser[0x18];
    int gone, burst, ended;    // burst: the reason it went off for; ended: why its flight ended
    float end[3];
    int ball, arrow, stuck, shoot, led;   // led: this arrow no longer flies by itself
    float aim[3];
    double shot, flew;         // when it was told, and when the figure here shot it
} Copy;
static PlatMutex lock = PLAT_MUTEX_INIT;   // never held over a call into the game: its hooks come back here
static Mine mine[MOST];
static Copy copies[MOST];
static uint64_t shown[MOST], arrows[MOST];   // atomic, for the hits

static struct { CoopRef ref; int kind; char fused[48]; } let_go[16];
static int let_go_n;
static struct { char name[48]; CoopSpot spot; uint64_t order; double ordered; int wanted; } light[LIGHTS];   // wanted: how many tries are left
static CoopRef unwanted[8];
static struct { uint64_t actor; uint32_t id; } copied[256];

int coop_items_on(void) {
    static int on = -1;
    if (on < 0) { const char *v = cfg_get("TOTK_COOP_ITEMS"); on = !(v && *v == '0'); }
    return on;
}
void coop_items_say(const char *fmt, ...) {
    char line[320];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n > 0 && n < (int)sizeof line) coop_say(line);
}
static int said(int most) { static int n; return n < most && ++n; }

// ---- what an actor is

static int shot_log(void) {   // TOTK_COOP_SHOT_LOG=1: where every arrow is, in its own game and in the others
    static int on = -1;
    if (on < 0) { const char *v = cfg_get("TOTK_COOP_SHOT_LOG"); on = v && *v == '1'; }
    return on;
}
static uint64_t item_part(uint64_t actor) { return coop_actor_part(actor, COOP_PART_ITEM); }
static int may_change_hands(uint64_t actor) {   // not what belongs to the story or to the player: key items, abilities
    enum { KEY_ITEM = 8, ABILITY = 11 };
    uint64_t item = item_part(actor);
    uint32_t kind = item ? coop_get32(item + 0x64) : KEY_ITEM;
    return kind != KEY_ITEM && kind != ABILITY;
}
static int in_hand(uint64_t piece) {   // worn again: 1 drawn, 2 put away
    uint64_t p = coop_actor_part(piece, COOP_PART_PIECE);
    uint32_t state = p ? coop_get32(p + 0x3d4) : 0;
    return state == 1 || state == 2;
}
static Mine *mine_of(uint64_t actor) {
    for (int k = 0; actor && k < MOST; k++) if (mine[k].id == actor) return &mine[k];
    return NULL;
}
static Copy *copy_of(uint64_t actor) {
    for (int k = 0; actor && k < MOST; k++) if (copies[k].seen > 0 && copies[k].ref.actor == actor) return &copies[k];
    return NULL;
}
static int among(const uint64_t *list, uint64_t actor) {
    for (int k = 0; actor && k < MOST; k++) if (__atomic_load_n(&list[k], __ATOMIC_RELAXED) == actor) return 1;
    return 0;
}
int coop_item_is_copy(uint64_t actor) { return among(shown, actor); }
int coop_item_is_our_arrow(uint64_t actor) { return among(arrows, actor); }

static void remember(uint64_t actor) {
    unsigned k = (unsigned)(actor >> 4) % 256;
    copied[k].id = coop_get32(actor + 0x10), copied[k].actor = actor;
}
int coop_items_copied(uint64_t actor) {
    unsigned k = (unsigned)(actor >> 4) % 256;
    return actor && copied[k].actor == actor && copied[k].id == coop_get32(actor + 0x10);
}

// ---- this player's: let go, dropped, thrown

void coop_item_share(uint64_t actor, int kind, const char *fused) {
    if (!actor || !coop_items_on() || coop_self() < 0) return;
    plat_mutex_lock(&lock);
    int k = 0;
    while (k < let_go_n && let_go[k].ref.actor != actor) k++;
    if (k < (int)(sizeof let_go / sizeof *let_go)) {
        coop_ref_set(&let_go[k].ref, actor), let_go[k].kind = kind;
        snprintf(let_go[k].fused, sizeof let_go[k].fused, "%s", fused ? fused : "");
        if (k == let_go_n) let_go_n++;
    }
    plat_mutex_unlock(&lock);
}
// Whatever Link carries or is about to throw hangs from two actors of his own. Everything that leaves a container passes here:
// an enemy's and a dispenser's too.
void coop_item_released(uint64_t container, uint64_t slot, uint64_t item) {
    char holder[48];
    (void)slot;
    if (!container || !item || !coop_actor_name(coop_get64(container + 0x18), holder)) return;
    if ((strcmp(holder, "CarryBox") && strcmp(holder, "ThrowBox")) || !may_change_hands(item)) return;
    coop_item_share(item, ITEM_THING, NULL);
}
static void share_piece(uint64_t piece, int kind) {
    char fused[48] = "";
    uint64_t part = coop_fused_to(piece);
    if (part) coop_actor_name(part, fused);
    coop_item_share(piece, kind, fused);
}
void coop_item_dropped(uint64_t actor) { if (may_change_hands(actor)) share_piece(actor, ITEM_THING); }   // out of the pouch; made, but not live yet

static uint64_t piece_of_link(Cpu *c, uint64_t part) {   // the piece this is a part of, 0 unless it is Link's
    if (!part || !coop_items_on() || coop_self() < 0) return 0;
    uint64_t piece = coop_get64(part + 0x18), link = game_player_actor();
    return link && item_part(piece) && rt_call(c, WIELDER, 1, part) == link ? piece : 0;
}
// He puts down what he wears: the same actor. It left his hand in this call if its flag was not up before, or it is in none now.
void coop_gear_dropped(Cpu *c, uint64_t part, int was_down) {
    uint8_t down = 0;
    uint64_t piece = piece_of_link(c, part);
    if (piece && coop_get(part + 0x516, &down, 1) && down == 1 && !(was_down == 1 && in_hand(piece))) share_piece(piece, ITEM_THING);
}
void coop_weapon_thrown(Cpu *c, uint64_t part) {
    uint64_t piece = piece_of_link(c, part);
    char worn[5][64];
    if (!piece) return;
    if (game_player_equip(worn) && *worn[3]) coop_item_share(piece, ITEM_THROWN, worn[3]);   // the pouch still says what is fused to it
    else share_piece(piece, ITEM_THROWN);
}
int coop_item_ours(uint64_t actor) {
    plat_mutex_lock(&lock);
    const Mine *m = mine_of(actor);
    int kind = m && !m->over ? m->kind : -1;
    plat_mutex_unlock(&lock);
    return kind;
}
int coop_item_wielder(uint64_t part) {
    int yes = 0;
    plat_mutex_lock(&lock);
    for (int k = 0; part && k < MOST && !yes; k++) yes = mine[k].id && mine[k].kind == ITEM_THROWN && coop_fused_to(mine[k].id) == part;
    plat_mutex_unlock(&lock);
    return yes;
}
void coop_item_ended(uint64_t actor, int why) {
    float at[3];
    plat_mutex_lock(&lock);
    Mine *m = mine_of(actor);
    if (m && !m->over && (m->kind == ITEM_BALL || m->kind == ITEM_ARROW)) {
        if (!coop_actor_place(actor, at)) memcpy(at, m->pos, sizeof at);
        coop_items_say("i p %d %llx %.3f %.3f %.3f %d\n", coop_self(), (unsigned long long)m->id, at[0], at[1], at[2], why);
        m->over = coop_now();
    }
    plat_mutex_unlock(&lock);
}
// The game picks it up. Its owner loses it once it is really gone from here, not before: with a full pouch it stays.
static void taken(Copy *o) {   // under the lock
    coop_items_say("i k %d %llx %d\n", o->owner, (unsigned long long)o->id, coop_self());
    rt_log("items: player %d's %s is ours now", o->owner, o->name);
    __atomic_store_n(&shown[o - copies], 0, __ATOMIC_RELAXED), o->seen = 0;
}
// A death that is an effect: exploded, burned, shocked, its life over, crushed; whatever ends a ball but being eaten, picked up or lost.
void coop_items_died(uint64_t actor, int reason) {
    enum { PICKED_UP = 7, EFFECT = 1 << 8 | 1 << 9 | 1 << 11 | 1 << 16 | 1 << 19, NO_EFFECT = 1 << 6 | 1 << 7 | 1 << 13 };
    if (reason < 0 || reason > 31) return;
    plat_mutex_lock(&lock);
    Copy *o = copy_of(actor);
    if (o && o->state == TAKING && reason == PICKED_UP) taken(o);
    Mine *m = mine_of(actor);
    if (m && !m->over && ((unsigned)EFFECT >> reason & 1 || (m->kind == ITEM_BALL && !((unsigned)NO_EFFECT >> reason & 1)))) {
        coop_actor_place(actor, m->pos);
        coop_items_say("i e %d %llx %.3f %.3f %.3f %d\n", coop_self(), (unsigned long long)m->id, m->pos[0], m->pos[1], m->pos[2], reason);
        m->over = coop_now();
        if (said(200)) rt_log("items: our %s went off (%d)", m->name, reason);
    }
    plat_mutex_unlock(&lock);
}

static void take_in(void) {   // under the lock: what was let go and is live now
    int left = 0;
    for (int i = 0; i < let_go_n; i++) {
        uint64_t actor = coop_ref(&let_go[i].ref);
        if (!actor) continue;                                   // it went before it came
        if (coop_thing_state(actor) < STATE_LIVE) { let_go[left++] = let_go[i]; continue; }
        Mine *m = mine_of(actor);
        for (int k = 0; !m && k < MOST; k++) if (!mine[k].id) m = &mine[k];
        if (!m) break;
        memset(m, 0, sizeof *m);
        m->ref = let_go[i].ref, m->id = actor, m->kind = let_go[i].kind, m->claimed = NOBODY, m->sent = -10;
        snprintf(m->fused, sizeof m->fused, "%s", let_go[i].fused);
        coop_actor_name(actor, m->name);
        if (said(200)) rt_log("items: our %s%s%s is everyone's now", m->name, *m->fused ? " with " : "", m->fused);
    }
    let_go_n = left;
}
static const char *over_why(const Mine *m, uint64_t actor) {   // is it still a thing of the world? NULL: it is
    if (!actor || coop_thing_state(actor) != STATE_LIVE || coop_get32(actor + ASKED_AT) & ASKED_DELETE) return "gone";
    if (m->kind == ITEM_BALL || m->kind == ITEM_ARROW) return NULL;
    return !item_part(actor) ? "no item any more" : coop_thing_fused(actor) ? "fused" : in_hand(actor) ? "back in his hands" : NULL;
}
static void tell(Mine *m, uint64_t actor, double t) {
    float pos[3], r[9], v[3], far = 0, turned = 0;
    char tail[96] = "";
    int n = 0;
    if (!coop_actor_place(actor, pos) || !coop_actor_turn(actor, r)) return;
    int place = coop_solo_at(pos);
    if (place >= 0) {
        rt_log("items: our %s is in %s, where everyone plays alone: ours only", m->name, coop_solo_name(place));
        m->over = t;
        return;
    }
    for (int i = 0; i < 3; i++) far = fmaxf(far, fabsf(pos[i] - m->pos[i]));
    for (int i = 0; i < 9; i++) turned = fmaxf(turned, fabsf(r[i] - m->turn[i]));
    if (t - m->sent < (far > 0.006f || turned > 0.01f ? SEND_S : AGAIN_S)) return;
    if (m->kind == ITEM_ARROW) n = snprintf(tail, sizeof tail, coop_shots_stuck(actor) ? " !as" : " !a");
    else if (m->kind == ITEM_BALL) n = snprintf(tail, sizeof tail, " !p");
    else if (*m->fused) n = snprintf(tail, sizeof tail, " @%s", m->fused);
    int known = coop_body_velocity(coop_body(actor), v);
    if (m->kind == ITEM_ARROW && (known = t - m->sent < 0.25))   // its body names thousands of metres a second when it strikes something
        for (int i = 0; i < 3; i++) v[i] = (pos[i] - m->pos[i]) / (float)fmax(t - m->sent, 0.001);
    if (known && fabsf(v[0]) + fabsf(v[1]) + fabsf(v[2]) > 0.1f)
        snprintf(tail + n, sizeof tail - (size_t)n, " ~%.2f,%.2f,%.2f", v[0], v[1], v[2]);
    coop_items_say("i %c %d %llx %s %.3f %.3f %.3f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f%s\n", m->kind == ITEM_THING ? 'o' : 'w', coop_self(),
                   (unsigned long long)m->id, m->name, pos[0], pos[1], pos[2], r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], tail);
    if (m->kind == ITEM_ARROW && shot_log()) rt_log("items: arrow %llx at %.3f: %.2f %.2f %.2f%s", (unsigned long long)m->id & 0xffffff, t, pos[0], pos[1], pos[2], tail);
    m->sent = t, memcpy(m->pos, pos, sizeof pos), memcpy(m->turn, r, sizeof r);
}
static void ours(Cpu *c, double t) {
    struct { uint64_t actor; int kind; } away[MOST];
    int n = 0;
    plat_mutex_lock(&lock);
    if (let_go_n) take_in();
    for (int k = 0; k < MOST; k++) {
        Mine *m = &mine[k];
        if (!m->id) continue;
        uint64_t actor = coop_ref(&m->ref);
        const char *why = m->over ? NULL : over_why(m, actor);
        if (why) {
            m->over = t;
            if (said(200)) rt_log("items: our %s: %s", m->name, why);
        }
        if (!m->over) {
            if (m->claimed >= 0 && t - m->granted > GRANT_S) rt_log("items: player %d never took our %s: free again", m->claimed, m->name), m->claimed = NOBODY;
            if (m->claimed == NOBODY) tell(m, actor, t);
        }
        // Gone: told once. A shot's end shows for a moment first.
        if (m->over && t - m->over >= (m->kind == ITEM_BALL || m->kind == ITEM_ARROW ? 0.3 : 0)) {
            coop_items_say("i x %d %llx\n", coop_self(), (unsigned long long)m->id);
            if (m->claimed == TAKEN && actor) away[n].actor = actor, away[n++].kind = m->kind;
            memset(m, 0, sizeof *m);
        }
        __atomic_store_n(&arrows[k], m->id && !m->over && m->kind == ITEM_ARROW ? m->id : 0, __ATOMIC_RELAXED);
    }
    plat_mutex_unlock(&lock);
    for (int i = 0; i < n; i++)
        if (away[i].kind == ITEM_ARROW) coop_shots_sleep(c, away[i].actor);
        else coop_thing_remove(c, away[i].actor);
}

// ---- the others': what comes

static Copy *copy_named(int owner, uint64_t id) {
    for (int k = 0; k < MOST; k++) if (copies[k].seen > 0 && copies[k].owner == owner && copies[k].id == id) return &copies[k];
    return NULL;
}
static Copy *copy_new(int owner, uint64_t id, const char *name, double t) {
    for (int k = 0; k < MOST; k++) {
        Copy *o = &copies[k];
        if (o->seen > 0 || o->order) continue;
        memset(o, 0, sizeof *o);
        o->owner = owner, o->id = id, o->seen = t, o->spot.q[3] = 1, o->ordered = -MAKING_S;
        snprintf(o->name, sizeof o->name, "%s", name);
        return o;
    }
    return NULL;
}
static int spot_read(const char *text, char name[48], CoopSpot *s) {   // <name> <place> <turn>
    float r[9];
    int n = 0;
    return sscanf(text, "%47s %f %f %f %f %f %f %f %f %f %f %f %f%n", name, &s->p[0], &s->p[1], &s->p[2], &r[0], &r[1], &r[2], &r[3], &r[4], &r[5], &r[6], &r[7],
                  &r[8], &n) == 13 && isfinite(s->p[0] + s->p[1] + s->p[2]) && quat_from_matrix(r, s->q) ? n : 0;
}
static void line_where(int owner, uint64_t id, const char *rest, double t) {
    char name[48];
    CoopSpot s;
    float v[3];
    int n = spot_read(rest, name, &s);
    if (!n) return;
    const char *fused = strstr(rest + n, " @"), *speed = strstr(rest + n, " ~");
    Copy *o = copy_named(owner, id);
    if (!o && coop_solo_at(s.p) >= 0) return;
    if (!o && !(o = copy_new(owner, id, name, t))) return;
    float moved = 0;
    for (int i = 0; i < 3; i++) moved = fmaxf(moved, fabsf(s.p[i] - o->spot.p[i]));
    double since = t - o->at;
    if (speed && sscanf(speed, " ~%f,%f,%f", &v[0], &v[1], &v[2]) == 3) memcpy(o->speed, v, sizeof v);
    else if (since > 0.5 || moved < 0.002f) memset(o->speed, 0, sizeof o->speed);
    else if (since > 0.008) for (int i = 0; i < 3; i++) o->speed[i] = (s.p[i] - o->spot.p[i]) / (float)since;   // an older build says none
    if (moved > 0.002f || speed || memcmp(s.q, o->spot.q, sizeof s.q)) o->changed = t;
    o->spot = s, o->at = o->seen = t;
    if (strstr(rest + n, " !p")) o->ball = 1;
    if (strstr(rest + n, " !a")) o->arrow = 1, o->stuck = strstr(rest + n, " !as") != NULL;
    if (fused && !*o->fused) sscanf(fused + 2, "%47s", o->fused);
}
static void line_shot(int owner, uint64_t id, const char *rest, double t) {
    float from[3], way[3];
    char fused[48] = "";
    if (sscanf(rest, "%f %f %f %f %f %f %47s", &from[0], &from[1], &from[2], &way[0], &way[1], &way[2], fused) < 6) return;
    Copy *o = copy_named(owner, id);
    if (o && o->ref.actor) o->id = 1, o->gone = 1, o = NULL;   // the last shot of an arrow that is used again
    if (!o) o = copy_new(owner, id, "NormalArrow", t);
    if (!o || o->shoot) return;
    snprintf(o->fused, sizeof o->fused, "%s", strcmp(fused, "-") ? fused : "");
    o->arrow = o->shoot = 1, o->seen = o->shot = t, memcpy(o->spot.p, from, sizeof from), memcpy(o->aim, way, sizeof way);
}
static void line_burst(int owner, uint64_t id, const char *rest, double t) {
    float at[3];
    int reason = 0;
    Copy *o = copy_named(owner, id);
    if (!o || o->burst || sscanf(rest, "%f %f %f %d", &at[0], &at[1], &at[2], &reason) < 3) return;
    if (reason <= 0 || reason > 31) reason = 16;
    if (o->arrow) {   // the arrow goes, and what was fused to it is made there to go off: no actor ever has an odd number
        o->gone = 1;
        if (!*o->fused || !(o = copy_new(owner, id + 1, o->fused, t))) return;
    }
    memcpy(o->spot.p, at, sizeof at), o->burst = reason;
}
static void line_claim(char kind, int owner, uint64_t id, int who, double t) {
    int me = coop_self();
    Copy *o = owner == me ? NULL : copy_named(owner, id);
    if (owner == me && kind == 'c') {
        Mine *m = mine_of(id);
        int yes = m && !m->over && (m->claimed == NOBODY || m->claimed == who || (m->claimed >= 0 && t - m->granted > GRANT_S));
        if (yes) m->claimed = who, m->granted = t;
        coop_items_say("i %c %d %llx %d\n", yes ? 'g' : 't', me, (unsigned long long)id, who);
        rt_log("items: player %d asks for our %s: %s", who, m ? m->name : "item that is gone", yes ? "theirs" : "no");
    } else if (owner == me && kind == 'k') {
        Mine *m = mine_of(id);
        if (m && !m->over && m->claimed == who) m->claimed = TAKEN, m->over = t, rt_log("items: player %d has our %s", who, m->name);
    } else if (o && who == me && o->state == CLAIMED && (kind == 'g' || kind == 't')) {
        static int drop = -1;   // TOTK_COOP_ITEM_DROPGRANT=1, a test: the first grant is not heard, as if this game had closed
        if (drop < 0) { const char *v = cfg_get("TOTK_COOP_ITEM_DROPGRANT"); drop = v && *v == '1'; }
        if (kind == 'g' && drop == 1) drop = 2, rt_log("items: test: a grant not heard");
        else o->state = kind == 'g' ? GRANTED : LOST;
    } else if (o && who != me && (kind == 'g' || kind == 'k')) o->gone = 1;
}
static void line_light(int owner, const char *rest) {
    if (!coop_same_place(owner)) return;   // in a shrine this one is not in: the same numbers are somewhere else here
    for (size_t k = 0; k < LIGHTS; k++)
        if (!light[k].wanted) {
            int ok = spot_read(rest, light[k].name, &light[k].spot) > 0;
            light[k].order = 0, light[k].ordered = 0;
            __atomic_store_n(&light[k].wanted, ok ? LIGHT_TRIES : 0, __ATOMIC_RELEASE);   // the last: the game thread looks at it
            return;
        }
    if (said(200)) rt_log("items: too many Bright Blooms wait for this player to come near");
}
void coop_items_line(const char *line) {
    char kind = 0;
    int owner = -1, n = 0, me = coop_self(), who = -1;
    unsigned long long id = 0;
    if (!coop_items_on() || sscanf(line, "i %c %d %llx%n", &kind, &owner, &id, &n) < 3 || owner < 0 || owner >= COOP_PLAYERS || me < 0) return;
    const char *rest = line + n;
    double t = coop_now();
    if (kind == 'y') { if (owner != me) coop_ambush_line(owner, (unsigned)id, rest); return; }
    if (kind == 'h' || kind == 'f') {   // here "id" is a player, or which of their hands
        if (owner != me) coop_shots_line(kind, owner, (unsigned)id, rest);
        return;
    }
    if (t <= 0) return;   // no world yet
    plat_mutex_lock(&lock);
    Copy *o = owner == me ? NULL : copy_named(owner, id);
    if (strchr("cgtk", kind)) { if (sscanf(rest, "%d", &who) == 1) line_claim(kind, owner, id, who, t); }
    else if (owner == me) {}
    else if (kind == 'o' || kind == 'w') line_where(owner, id, rest, t);
    else if (kind == 's') line_shot(owner, id, rest, t);
    else if (kind == 'e') line_burst(owner, id, rest, t);
    else if (kind == 'b') line_light(owner, rest);
    else if (kind == 'x' && o) o->gone = 1;
    else if (kind == 'p' && o && sscanf(rest, "%f %f %f %d", &o->end[0], &o->end[1], &o->end[2], &who) == 4) o->ended = who > 0 ? who : 9;
    plat_mutex_unlock(&lock);
}

// ---- the others': taking them

// The game is about to pick it up, or to fuse it. A copy is asked for first; the game's own call follows when it is granted.
static int refused(uint64_t actor, int way, uint64_t fuser) {
    int no = 0;
    if (!actor || coop_self() < 0) return 0;
    if (!coop_items_on()) return coop_figure_holds(actor);
    plat_mutex_lock(&lock);
    Copy *o = copy_of(actor);
    const Mine *m = o ? NULL : mine_of(actor);
    double t = coop_now();
    if (o) {
        no = o->state != TAKING;
        if (o->state == SHOWN || (o->state == CLAIMED && t - o->asked > 1)) {
            o->state = CLAIMED, o->asked = t, o->way = way;
            if (!fuser || !coop_get(fuser, o->fuser, sizeof o->fuser)) memset(o->fuser, 0, sizeof o->fuser);
            coop_items_say("i c %d %llx %d\n", o->owner, (unsigned long long)o->id, coop_self());
            if (said(200)) rt_log("items: player %d is asked for their %s", o->owner, o->name);
        }
    } else if (m) no = m->claimed >= 0;   // another player's in a moment
    plat_mutex_unlock(&lock);
    return no || (!o && !m && coop_figure_holds(actor));
}
// The first of its kind that a player picks up is held up and shown while the world stands still, which only his does. In a session it
// goes into the pouch with the small notice, as every later one; what belongs to the story is still shown.
int coop_item_no_show(uint64_t part) {
    static int on = -1;   // TOTK_COOP_ITEM_SHOW=1: shown all the same
    if (on < 0) { const char *v = cfg_get("TOTK_COOP_ITEM_SHOW"); on = !(v && *v == '1'); }
    uint64_t actor = part ? coop_get64(part + 0x18) : 0;
    char name[48] = "?";
    if (!on || !actor || coop_self() < 0 || !may_change_hands(actor)) return 0;
    coop_actor_name(actor, name);
    if (said(200)) rt_log("items: the first %s is not held up: the others go on", name);
    return 1;
}
int coop_item_pickup(Cpu *c, uint64_t part, int way) { (void)c; return part ? refused(coop_get64(part + 0x18), way, 0) : 0; }
int coop_fuse_request(uint64_t attach, uint64_t fuser) { return attach ? refused(coop_get64(attach + 0x18), 2, fuser) : 0; }

// It is part of a weapon or shield now. Ours is told gone by the tick; a copy that something here fused all the same is no copy any
// more; and what the map had placed is missing everywhere else too.
void coop_breaks_fused(uint64_t actor);   // coop.c
void coop_fuse_commit(Cpu *c, uint64_t attach, uint64_t weapon) {
    uint64_t actor = attach ? coop_get64(attach + 0x18) : 0, link = game_player_actor();
    (void)c;
    if (!actor || !coop_thing_fused(actor) || coop_self() < 0) return;
    plat_mutex_lock(&lock);
    Copy *o = copy_of(actor);
    if (o && o->state == TAKING) taken(o);
    else if (o) __atomic_store_n(&shown[o - copies], 0, __ATOMIC_RELAXED), o->seen = 0;
    plat_mutex_unlock(&lock);
    if (link && weapon && (coop_worn(link, 0) == weapon || coop_worn(link, 4) == weapon)) coop_breaks_fused(actor);
}
// A Bright Bloom seed is making its light. A copy's is not wanted: its owner's light comes as a line, where it really landed.
void coop_item_bloom(uint64_t seed, uint64_t where, uint64_t made) {
    float at[12];
    char name[48] = "";
    if (!seed || !coop_items_on() || coop_self() < 0) return;
    plat_mutex_lock(&lock);
    const uint64_t attach = coop_thing_fused(seed) ? coop_actor_part(seed, COOP_PART_ATTACH) : 0, on = attach ? coop_linked(attach + 0x2f0) : 0;   // the arrow it flew on
    char what[48] = "";
    coop_actor_name(seed, what);
    if (copy_of(seed) || copy_of(on) || coop_items_copied(seed) || coop_items_copied(on)) {
        if (made && coop_actor_name(made, name) && !strncmp(name, "LightBallBud_", 13))
            for (size_t i = 0; i < sizeof unwanted / sizeof *unwanted; i++) if (!coop_ref(&unwanted[i])) { coop_ref_set(&unwanted[i], made); break; }
    } else if (strstr(what, "LightBall_") && coop_get(where, at, sizeof at)) {
        snprintf(name, sizeof name, "LightBallBud_%.30s", strstr(what, "LightBall_") + 10);
        char *cut = strstr(name, "_NoReaction");
        if (cut) *cut = 0;
        coop_items_say("i b %d %llx %s %.3f %.3f %.3f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f\n", coop_self(), (unsigned long long)seed, name, at[0], at[1],
                       at[2], at[3], at[4], at[5], at[6], at[7], at[8], at[9], at[10], at[11]);
    }
    plat_mutex_unlock(&lock);
}

// ---- the others': their copies

static int near_link(const float p[3]) {
    float me[3];
    return coop_actor_place(game_player_actor(), me) && hypotf(p[0] - me[0], p[2] - me[2]) < REACH_M;
}
static void bind(Cpu *c, int k, uint64_t actor) {   // nothing here kills it: that is for its owner to say
    Copy *o = &copies[k];
    coop_thing_mortal(actor, 0);
    if (o->ball) coop_shots_harmless(c, actor);
    remember(actor);
    plat_mutex_lock(&lock);
    coop_ref_set(&o->ref, actor);
    __atomic_store_n(&shown[k], actor, __ATOMIC_RELAXED);
    plat_mutex_unlock(&lock);
    if (said(200)) rt_log("items: player %d's %s is 0x%llx here", o->owner, o->name, (unsigned long long)actor);
}
static void make(Cpu *c, int k, const Copy *o, double t, int *orders) {
    Copy *to = &copies[k];
    if (to->order) {
        uint64_t actor = coop_order_ready(c, &to->order);
        if (actor && actor != COOP_ORDER_FAILED) bind(c, k, actor);
        else if (!actor && t - to->ordered > MAKING_S) coop_order_drop(c, &to->order);
    } else if (t - to->ordered > MAKING_S && *orders < 4 && near_link(o->spot.p)) {
        const CoopSetting fused = {"Equipment_Attachment", o->fused, 0};   // the game itself fuses it as it makes it
        to->ordered = t, ++*orders;
        coop_thing_order(c, o->name, &o->spot, &fused, *o->fused && !o->arrow, &to->order);
    }
}
static void follow(Cpu *c, const Copy *o, double t) {
    uint64_t actor = o->ref.actor, body;
    float here[3], turn[9], q[4], still[3] = {0};
    CoopSpot to = o->spot;
    int moving = t - o->changed < 0.25;
    float ahead = moving ? (float)fmin(fmax(t - o->at, 0), AHEAD_S) : 0;
    for (int i = 0; i < 3; i++) to.p[i] += o->speed[i] * ahead;
    if (!coop_actor_place(actor, here) || !coop_actor_turn(actor, turn)) return;
    if (!moving && quat_from_matrix(turn, q)) {   // it lies where it should: the game may put it to sleep
        float off = fmaxf(fmaxf(fabsf(here[0] - to.p[0]), fabsf(here[1] - to.p[1])), fabsf(here[2] - to.p[2]));
        if (off < 0.01f && fabsf(q[0] * to.q[0] + q[1] * to.q[1] + q[2] * to.q[2] + q[3] * to.q[3]) > 0.9998f) return;
    }
    quat_to_matrix(to.q, turn);
    if ((body = coop_body(actor))) coop_body_move(c, body, &to), coop_body_drive(c, body, moving ? o->speed : still, still);
    else coop_actor_write(actor, to.p, turn);
    coop_pin(actor, to.p, turn);   // the game takes the actor's place from the body after the body moved on
}
static void take(Cpu *c, const Copy *o) {
    uint64_t actor = o->ref.actor, part = coop_actor_part(actor, o->way == 2 ? COOP_PART_ATTACH : COOP_PART_ITEM);
    static uint8_t fuser[0x18];
    coop_thing_mortal(actor, 1);   // the pouch gets it by its death in the world
    if (!part) return;
    memcpy(fuser, o->fuser, sizeof fuser);
    if (o->way == 2) rt_call(c, FUSE_WITH, 2, part, (uint64_t)(uintptr_t)fuser);
    else rt_call(c, o->way ? PICK_UP : PICK_UP_CHECKED, 2, part, (uint64_t)0);
}
static void left_there(uint64_t actor, const Copy *o) {
    coop_thing_mortal(actor, 0);
    rt_log("items: player %d's %s stays: it was not picked up", o->owner, o->name);
}
static void burst(Cpu *c, const Copy *o) {
    uint64_t actor = o->ref.actor;
    CoopSpot s = o->spot;
    float turn[9];
    if (coop_actor_turn(actor, turn)) quat_from_matrix(turn, s.q);
    coop_thing_mortal(actor, 1), coop_thing_put(c, actor, &s);
    int ok = coop_thing_die(c, actor, o->burst);
    if (said(200)) rt_log("items: player %d's %s goes off here too (%d): %d", o->owner, o->name, o->burst, ok);
}
// A copied arrow flies by itself, which is smooth, as long as that is the way its owner's flies. One that turns after its prey, that
// was shot in slowed time or that hit something only this world has does not: from then on it is led like any other thing. Lines come
// unevenly, so along its way it may be STRAY_S ahead or behind.
#define STRAY_M 0.6f
#define STRAY_S 0.15f
#define SETS_OUT_S 0.1   // until then the game may still have it where its last flight ended
static int strays(Copy *o, double t) {
    float here[3], off[3], along = 0, whole = 0, aside = 0;
    if (o->led) {
        if (shot_log() && coop_actor_place(o->ref.actor, here)) rt_log("items: led arrow %llx at %.3f: %.2f %.2f %.2f, told %.3f: %.2f %.2f %.2f, at %.1f %.1f %.1f m/s", (unsigned long long)o->id & 0xffffff, t, here[0], here[1], here[2], o->at, o->spot.p[0], o->spot.p[1], o->spot.p[2], o->speed[0], o->speed[1], o->speed[2]);
        return 1;
    }
    if (!(o->at > o->shot) || t - o->flew < SETS_OUT_S || t - o->at > 0.25 || !coop_actor_place(o->ref.actor, here)) return 0;   // not told where yet
    for (int i = 0; i < 3; i++) off[i] = here[i] - (o->spot.p[i] + o->speed[i] * (float)(t - o->at)), whole += o->speed[i] * o->speed[i];
    float fast = sqrtf(whole);
    if (shot_log()) rt_log("items: copy of arrow %llx at %.3f: %.2f %.2f %.2f, told %.3f: %.2f %.2f %.2f", (unsigned long long)o->id & 0xffffff, t, here[0], here[1], here[2], o->at, o->spot.p[0], o->spot.p[1], o->spot.p[2]);
    if (fast <= 1) return 0;   // there it has not left the bow yet, or it has just struck and is about to be told stuck
    for (int i = 0; i < 3; i++) along += off[i] * o->speed[i] / fast;
    for (int i = 0; i < 3; i++) aside += powf(off[i] - along * o->speed[i] / fast, 2);
    aside = sqrtf(aside);
    if (coop_shots_flying(o->ref.actor) && aside < STRAY_M && fabsf(along) < STRAY_M + STRAY_S * fast) return 0;
    if (said(200)) rt_log("items: player %d's arrow is led from here: %.1f m aside, %.1f m along, at %.0f m/s", o->owner, aside, along, fast);
    return o->led = 1;
}
static void shoot(Cpu *c, int owner, double t) {   // all that this player has shot and nobody sees yet
    CoopShot shot[COOP_VOLLEY];
    uint64_t arrow[COOP_VOLLEY];
    int which[COOP_VOLLEY], n = 0;
    plat_mutex_lock(&lock);
    for (int k = 0; k < MOST && n < COOP_VOLLEY; k++) {
        const Copy *o = &copies[k];
        if (!(o->seen > 0) || !o->arrow || !o->shoot || o->owner != owner || o->ref.actor) continue;
        memcpy(shot[n].from, o->spot.p, 12), memcpy(shot[n].way, o->aim, 12), which[n++] = k;
    }
    plat_mutex_unlock(&lock);
    int flew = coop_shots_fire(c, owner, shot, n, arrow);
    for (int i = 0; i < n; i++) {
        Copy *o = &copies[which[i]];
        if (i < flew) o->shoot = 0, o->flew = t, bind(c, which[i], arrow[i]);
        else if (t - o->shot > 1) o->shoot = 0, rt_log("items: player %d's figure did not shoot", owner);   // else again next frame: it takes the bow a moment
    }
}
static void theirs(Cpu *c, int k, double t, int *orders) {
    enum { NOTHING, MAKE, FOLLOW, SHOOT, END, TAKE, LEAVE, FORGET, BURST };   // from FORGET on, the place is free again
    Copy *o = &copies[k], now;
    int act = NOTHING;
    if (!(o->seen > 0)) return;
    plat_mutex_lock(&lock);
    if (o->state == TAKING && !coop_ref(&o->ref)) taken(o);
    if (!(o->seen > 0)) { plat_mutex_unlock(&lock); return; }
    if (o->ref.actor && !coop_ref(&o->ref)) memset(&o->ref, 0, sizeof o->ref), __atomic_store_n(&shown[k], 0, __ATOMIC_RELAXED);
    int made = o->ref.actor != 0;
    if (o->state == CLAIMED && t - o->asked > GRANT_S) o->state = SHOWN;
    if (o->burst && made) act = BURST;
    else if (o->ended && made) act = END, o->ended = 0;
    else if (o->state == GRANTED) act = made ? TAKE : FORGET, o->state = TAKING, o->asked = t;
    else if (o->state == TAKING) { if (t - o->asked > TAKING_S) act = LEAVE, o->state = SHOWN, o->seen = t; }
    else if (o->gone || o->state == LOST || t - o->seen > STALE_S || t < o->seen || !coop_same_place(o->owner)) act = FORGET;
    else if (o->arrow && !made) act = o->shoot ? SHOOT : NOTHING;
    else if (!made) act = MAKE;
    else if (!o->arrow || o->stuck || strays(o, t)) act = FOLLOW;
    now = *o;
    if (act >= FORGET) o->seen = 0, o->order = 0, __atomic_store_n(&shown[k], act == BURST ? now.ref.actor : 0, __ATOMIC_RELAXED);
    plat_mutex_unlock(&lock);
    if (act >= FORGET && now.order) coop_order_drop(c, &now.order);
    if (act == MAKE) make(c, k, &now, t, orders);
    else if (act == FOLLOW) follow(c, &now, t);
    else if (act == END) coop_shots_end_copy(c, now.ref.actor, now.arrow, now.end, now.ended);
    else if (act == TAKE) take(c, &now);
    else if (act == LEAVE) left_there(now.ref.actor, &now);
    else if (act == BURST) burst(c, &now);
    else if (act == FORGET && made && now.arrow) coop_shots_sleep(c, now.ref.actor);
    else if (act == FORGET && made) coop_thing_remove(c, now.ref.actor);
    else if (act == SHOOT) shoot(c, now.owner, t);
}
// The others' lights: each is made once this player is near enough for the world there to be loaded, and tried again when that failed.
static void lights(Cpu *c, double t) {
    enum { AGAIN_AFTER_S = 2, AT_ONCE = 4 };
    float me[3];
    int here = coop_actor_place(game_player_actor(), me), busy = 0;
    for (size_t k = 0; k < LIGHTS; k++) busy += light[k].wanted && light[k].order;
    for (size_t k = 0; k < LIGHTS; k++) {
        if (!light[k].wanted) continue;
        if (!light[k].order) {
            const float *p = light[k].spot.p;
            if (!here || busy >= AT_ONCE || (light[k].ordered > 0 && t - light[k].ordered < AGAIN_AFTER_S && t >= light[k].ordered)) continue;
            if (hypotf(p[0] - me[0], p[2] - me[2]) > LIGHT_M || fabsf(p[1] - me[1]) > LIGHT_M) continue;
            light[k].ordered = t, busy++;
            if (!coop_thing_order(c, light[k].name, &light[k].spot, NULL, 0, &light[k].order)) light[k].order = 0, light[k].wanted--;
            continue;
        }
        uint64_t actor = coop_order_ready(c, &light[k].order);
        if (actor && actor != COOP_ORDER_FAILED) {
            remember(actor), light[k].wanted = 0;
            if (said(200)) rt_log("items: another player's %s opens here", light[k].name);
        } else if (actor) light[k].order = 0, light[k].wanted--;
        else if (t - light[k].ordered > MAKING_S) coop_order_drop(c, &light[k].order), light[k].order = 0, light[k].wanted--;
        if (!light[k].wanted && !(actor && actor != COOP_ORDER_FAILED)) rt_log("items: another player's %s could not be made here", light[k].name);
    }
    for (size_t i = 0; i < sizeof unwanted / sizeof *unwanted; i++) {
        if (!unwanted[i].actor) continue;
        uint64_t actor = coop_ref(&unwanted[i]);
        if (actor) coop_thing_remove(c, actor);
        unwanted[i].actor = 0;
    }
}
// TOTK_COOP_ITEM_GOTO=<s>[o], a test: then Link stands beside the first copy here (o: beside this game's own first item).
static void test(double t) {
    static double at = -2;
    static int own;
    if (at == -2) { const char *v = cfg_get("TOTK_COOP_ITEM_GOTO"); at = v && *v ? atof(v) : -1, own = v && strchr(v, 'o'); }
    if (at < 0 || t < at) return;
    for (int k = 0; k < MOST; k++) {
        const float *p = own ? (mine[k].id ? mine[k].pos : NULL) : copies[k].seen > 0 && copies[k].ref.actor ? copies[k].spot.p : NULL;
        if (!p) continue;
        coop_teleport_to((float[3]){p[0] + (own ? -0.7f : 0.7f), p[1] + 0.3f, p[2]}, 1);
        rt_log("items: test: beside %s at %.1f %.1f %.1f", own ? mine[k].name : copies[k].name, p[0], p[1], p[2]);
        at = -1;
        return;
    }
}
void coop_items_tick(Cpu *c, double t) {
    int orders = 0;
    if (!coop_items_on()) return;
    ours(c, t);
    for (int k = 0; k < MOST; k++) theirs(c, k, t, &orders);
    lights(c, t);
    coop_ambush_tick();
    test(t);
}
