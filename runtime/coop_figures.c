// The other players themselves: each is a real actor in this game, CoopPeer_link or CoopPeer_<character> (tools/coop/
// build_mod.py makes them), a puppet (coop_puppet.h) that wears, holds and does what its player does. Around each the
// world is kept alive as around this game's own Link. All on the game's thread unless said.
#include "coop_figures.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_ground.h"
#include "coop_hooked.h"
#include "coop_items.h"
#include "coop_math.h"
#include "coop_puppet.h"
#include "host.h"
#include "coop_core.h"
#include "mods.h"

#define MAIN 0x7000000000ull

// The game's own calls on what an actor wears and holds (its EquipmentUser). Clothes and the like sit in fixed places, 0x18
// bytes each from 0xe0; what is held in others from 0x20: 0 the weapon, 3 the bow, 4 the shield.
#define WEAR 0x7000c48ac0ull          // (gear, slot, &name, colour, 0, 1): a piece by its actor's name
#define TAKE_OFF 0x7001b7c028ull      // (gear, place, 0)
#define HOLD 0x7000af100cull          // (gear, slot, &name, state, life, extra life, &fused, 1; on the stack 0, 0, 0, extra life, 0, ..)
#define LET_GO 0x7001b70a04ull        // (gear, held place, 0, 0, 0, 0, 1)
#define SET_STATE 0x70004f59ecull     // (gear, held place, 1 drawn / 2 put away)
#define ARROW_ON 0x7001b75888ull      // (gear)
#define ARROW_OFF 0x70006c54d0ull
#define DEVICE_ON 0x7001b6f608ull     // (gear, &on, held place)
#define DEVICE_OFF 0x7001b6f674ull    // (gear, held place)
#define SHOW 0x7001b87b50ull          // (model component, visible)
#define OVERLAPS 0x700049d82cull      // (gear): hides what one worn piece says of another; only with bit 22 of gear + 0x4600
enum { HELD_STATES = 0x3ec4, HELD_ARROW = 0x3efc, HELD_CHARGE = 0x3f00, PLACE_BATTERY = 11, PLACE_HAIR = 7, SLOT_BATTERY = 18, SLOT_ARM = 19, SLOT_HAIR = 15, SLOT_CLOTHES = 9 };
enum { DRAWN = 1, AWAY = 2 };
// What a player does not want seen on them (plugins_pose_options).
enum { HIDE_BATTERY = 1, HIDE_HAIR = 2, HIDE_WEAPON = 4, HIDE_BOW = 8, HIDE_SHIELD = 16, HIDE_SHEATHS = 32, VANILLA_PLACES = 64 };

// The three things held: as they come in the line (weapon | shield | bow), their place, the slot HOLD wants, their option.
static const struct { const char *what; int place, slot; unsigned hide; } kHeld[3] = {{"weapon", 0, 0, HIDE_WEAPON}, {"shield", 4, 8, HIDE_SHIELD}, {"bow", 3, 7, HIDE_BOW}};

typedef struct {
    char who[32];                   // the character it is, "" Link
    int as_link;                    // that character is not in this install (an older Setup, an older merge): drawn as Link
    int dressed;                    // the layers under the clothes are on
    char worn[3][48];
    uint8_t dye[3];
    CoopRef cloth[3];              // their actors
    uint64_t fitted[3];             // the clothes OVERLAPS last saw, since when, and when it last ran
    double fitted_at, fitted_last;
    char held[3][64];               // "<name>[+<fused>]"
    int state[3];                   // as last asked for
    double state_at[3];
    CoopRef before[3];             // what a new piece replaced: deleted once the new one is there
    double before_at[3];
    int arrow, no_shooter, device[2], battery;
    unsigned options;
    uint8_t zgw[10];
    CoopRef sheath[4];
    int sheaths, sheaths_hidden;
    double sheaths_at;
    int mapped;                     // map and stretch are its model's
    int16_t map[LINK_BONES];
    float stretch;
} Figure;
static Figure g_figure[SLOTS];
uint64_t figure_actor(int slot) { return puppet_actor(PUPPET_FIGURE, slot); }   // any thread

// ---- whose is this?

int coop_figure_player(uint64_t actor) {
    for (int s = 0; actor && s < SLOTS; s++)
        if (figure_actor(s) == actor) return id_of(s);
    return -1;
}
uint64_t coop_figure_of(int player) { int s = slot_of(player); return s >= 0 ? figure_actor(s) : 0; }
static int is_figure(uint64_t actor) { return coop_figure_player(actor) >= 0; }
static uint64_t held_piece(uint64_t gear, int place) { return gear ? coop_linked(gear + 0x20 + 0x18 * (uint64_t)place) : 0; }
static uint64_t piece_owner(uint64_t a) {   // who holds this piece of equipment
    uint64_t p = coop_actor_part(a, COOP_PART_PIECE);
    return p ? coop_linked(p + 0x20) : 0;
}
// Every piece a figure ever held and what is fused to it: after a swap or with the figure gone nothing else says so any more, and
// it is still no loot for this player. The hooks only read.
static CoopRef g_theirs[128];
static void theirs_note(uint64_t a) {
    static int next;
    int most = sizeof g_theirs / sizeof *g_theirs;
    if (!a) return;
    for (int i = 0; i < most; i++)
        if (g_theirs[i].actor == a && coop_ref(&g_theirs[i])) return;
    coop_ref_set(&g_theirs[next], a), next = (next + 1) % most;
}
int coop_figure_holds(uint64_t a) {   // the piece, or what is fused to it, belongs to another player's figure
    if (!a) return 0;
    for (size_t i = 0; i < sizeof g_theirs / sizeof *g_theirs; i++)
        if (g_theirs[i].actor == a && coop_ref(&g_theirs[i])) return 1;
    uint64_t part = coop_thing_fused(a) ? coop_actor_part(a, COOP_PART_ATTACH) : 0, on = part ? coop_linked(part + 0x2f0) : 0;
    if (is_figure(piece_owner(a)) || (on && is_figure(piece_owner(on)))) return 1;
    for (int s = 0; s < SLOTS; s++) {
        uint64_t eu = actor_eu(figure_actor(s));
        for (int k = 0; eu && k < 3; k++) {
            uint64_t piece = held_piece(eu, kHeld[k].place);
            if (piece && (piece == a || piece == on || coop_fused_to(piece) == a)) return 1;
        }
    }
    return 0;
}
static uint64_t worn_actor(uint64_t gear, int place) { return coop_linked(gear + 0xe0 + 0x18 * (uint64_t)place); }
static uint64_t worn_named(uint64_t eu, const char *name) {
    char nm[48];
    for (int i = 0; *name && i < 32; i++) {
        uint64_t a = worn_actor(eu, i);
        if (a && coop_actor_name(a, nm) && !strcmp(nm, name)) return a;
    }
    return 0;
}

// ---- ZGW on a figure (coop_hooks.c, plugins.c): its player's own choices instead of this player's

// Asked for every value ZGW animates on any actor, so the actor is looked at first: which figure's, and which part of it
// (0 head, 1 upper, 2 lower, 3 the body); -1 nobody's.
int coop_figure_part(uint64_t actor) {
    for (int s = 0; actor && s < SLOTS; s++) {
        uint64_t figure = figure_actor(s);
        if (!figure) continue;
        if (figure == actor) return 4 * s + 3;
        for (int k = 0; k < 3; k++)
            if (g_figure[s].cloth[k].actor == actor) return 4 * s + k;
    }
    return -1;
}
int coop_figure_zgw(int part, const char *key, float *out) {
    static const struct { const char *key; int kind; } kKey[] = {{"ZGW_Skin", 0}, {"ZGW_Skin_Frame", 0}, {"ZGW_Hair", 1}, {"ZGW_Eye", 2}, {"ZGW_Eye_Frame", 2},
                                                                 {"ZGW_Nail", 3}, {"ZGW_Pubes", 4}};
    static const int8_t kWhere[4][5] = {{0, 1, 2, -1, -1}, {3, 4, -1, 5, -1}, {6, 7, -1, 8, 9}, {0, -1, 2, -1, -1}};   // in CoopLooks.zgw
    for (size_t i = 0; i < sizeof kKey / sizeof *kKey; i++)
        if (!strcmp(key, kKey[i].key)) {
            int at = kWhere[part & 3][kKey[i].kind];
            if (at < 0) return 0;
            *out = g_figure[part >> 2].zgw[at];
            static int debug = -1, said;
            if (debug < 0) debug = getenv("TOTK_COOP_ZGW_DEBUG") != NULL;
            if (debug && said++ < 48) rt_log("peer: player %d's %s on part %d: %.0f", id_of(part >> 2), key, part & 3, *out);
            return 1;
        }
    return 0;
}
// Where a figure's weapon sits: ZGW's table of 116, sorted by name, 0x38 bytes each: the name, ZGW's place at 0x08 and the game's
// at 0x14, the same for the rotation at 0x20.
int coop_peer_placement_vector(uint64_t object, uint64_t owner, int rotation, float out[3], int *slot) {
    enum { PLACES = 116, PLACE = 0x38 };
    uint64_t table = 0;
    int s = 0;
    for (; owner && s < SLOTS; s++) {
        uint64_t a = figure_actor(s), eu = a ? actor_eu(a) : 0;
        if (a && (a == owner || piece_owner(owner) == a || (eu && (held_piece(eu, 0) == owner || held_piece(eu, 3) == owner || held_piece(eu, 4) == owner)))) break;
    }
    char name[64] = "", other[64] = "";
    if (!owner || s == SLOTS || !(table = plugins_zgw_placement_table()) || !coop_get(coop_get64(coop_get64(object + 0x18) + 0x18), name, 63)) return 0;
    for (int low = 0, high = PLACES; low < high;) {
        int at = (low + high) / 2;
        uint64_t row = table + (uint64_t)at * PLACE;
        if (!coop_get(coop_get64(row), other, 63)) return 0;
        int way = strcmp(name, other);
        if (way < 0) high = at;
        else if (way > 0) low = at + 1;
        else {
            if (!coop_get(row + (rotation ? 0x20 : 0x08) + (g_figure[s].options & VANILLA_PLACES ? 0x0c : 0), out, 12)) return 0;
            if (slot) *slot = s;
            return 1;
        }
    }
    return 0;
}

// ---- the battery

// Every battery shows the energy of the game it is in. Where one is drawn (coop_hooks.c; the energy left in s8, the most in s9)
// Link's is noted for the others, and a figure's is given its player's.
static struct { volatile float left, most; volatile double at; } g_own_battery;
static struct { volatile uint64_t actor; volatile float left, most; } g_their_battery[SLOTS];
void coop_battery_values(Cpu *c) {
    uint64_t actor = STEPS(c->x[19], 8, 8, 0x1f8), eu = actor_eu(game_player_actor());
    if (!actor) return;
    if (eu && worn_actor(eu, PLACE_BATTERY) == actor) {
        float left, most;
        memcpy(&left, &c->v[8], 4), memcpy(&most, &c->v[9], 4);
        g_own_battery.left = left, g_own_battery.most = most, g_own_battery.at = coop_now();
        return;
    }
    for (int s = 0; s < SLOTS; s++) {
        if (g_their_battery[s].actor != actor || !(g_their_battery[s].most > 0)) continue;
        float v[2] = {g_their_battery[s].left, g_their_battery[s].most};
        uint32_t bits[2];
        memcpy(bits, v, sizeof bits);
        c->v[8] = bits[0], c->v[9] = bits[1];
        return;
    }
}
int coop_battery_own(float out[2]) {   // any thread; 0: he has none, or it was not drawn lately
    if (coop_now() - g_own_battery.at > 2) return 0;
    out[0] = g_own_battery.left, out[1] = g_own_battery.most;
    return out[1] > 0;
}

// ---- the world around them

// The game keeps the world alive around six places: 0 is Link, 1 its own, 2..5 it never uses. Each other player is one of
// those, while both of us are in the open: coordinates from a shrine or a cave are another map's.
static uint64_t centre_holder(void) {
    uint64_t h = STEPS(MAIN, 0x3ad7450, 0);
    return h && coop_get64(h + 8) == MAIN + 0x36cce88 ? h + 8 : 0;
}
static int in_the_open(int id) { return coop_ground_own() > COOP_GROUND_NONE && coop_ground_of(id) > COOP_GROUND_NONE; }
static void centre(Cpu *c, int slot, const float *pos) {   // NULL: none
    static int on[SLOTS];
    static float at[3];
    uint64_t h = pos || on[slot] ? centre_holder() : 0;
    if ((pos != NULL) != on[slot]) on[slot] = pos != NULL, rt_log("peer: the world around player %d is %s", id_of(slot), pos ? "kept alive" : "left to itself");
    coop_ground_area(slot, id_of(slot), h ? pos : NULL);
    if (!h) return;
    if (pos) memcpy(at, pos, sizeof at), rt_call(c, 0x7001f35ba0ull, 3, h, (uint64_t)(uintptr_t)at, (uint64_t)(2 + slot));
    else rt_call(c, 0x7001f35c28ull, 2, h, (uint64_t)(2 + slot));
}

// ---- dressing

int gear_wear(Cpu *c, uint64_t eu, int slot, const char *name, uint32_t colour) {
    static char text[64];
    static const char *ref = text;
    snprintf(text, sizeof text, "%s", name);
    return (int)(rt_call(c, WEAR, 6, eu, (uint64_t)slot, (uint64_t)(uintptr_t)&ref, (uint64_t)colour, (uint64_t)0, (uint64_t)1) & 1);
}
static int hair(Cpu *c, uint64_t eu, int on) {   // Link's two layers of it
    int ok = 0;
    for (int i = 0; i < 2; i++)
        if (on) ok += gear_wear(c, eu, SLOT_HAIR + i, i ? "Armor_Default_Extra_01" : "Armor_Default_Extra_00", (uint32_t)NO_COLOUR);
        else rt_call(c, TAKE_OFF, 3, eu, (uint64_t)(PLACE_HAIR + i), (uint64_t)0);
    return ok;
}
// Clothes name parts of other clothes that must not show with them (a coat's long skirt over a short one). ZGW lists hundreds of
// those and hides them itself, but only on gear of type 1, Link's; a figure's is type 2, the inventory Link's. So it is called as
// Link's gear once a piece is there, and for two seconds more: a piece's model can come after its actor.
static void figure_overlaps(Cpu *c, Figure *f, uint64_t eu, double t) {
    enum { PARAM = 0x1620, TYPE = 0x1f4, FLAGS = 0x4600, DUE = 1 << 22, LINKS = 1 };
    for (int k = 0; k < 3; k++)
        if (f->cloth[k].actor != f->fitted[k]) f->fitted[k] = f->cloth[k].actor, f->fitted_at = t, f->fitted_last = 0;
    if (t - f->fitted_at > 2 || t - f->fitted_last < 0.2) return;
    uint64_t param = coop_get64(eu + PARAM);
    uint32_t type = 0, flags = 0, as = LINKS;
    if (!coop_object(param) || !coop_get(param + TYPE, &type, 4) || !coop_get(eu + FLAGS, &flags, 4)) return;
    f->fitted_last = t;
    flags |= DUE;
    coop_put(eu + FLAGS, &flags, 4), coop_put(param + TYPE, &as, 4);
    rt_call(c, OVERLAPS, 1, eu);
    coop_put(param + TYPE, &type, 4);
}
static void figure_clothes(Cpu *c, Figure *f, int id, uint64_t eu, const CoopLooks *l) {
    // what the game itself puts on Link where nothing is worn: his hair, and what is under his clothes
    static const char *const kNone[3] = {"Armor_999_Head", "Armor_Default_Upper", "Armor_Default_Lower"};
    int show = !(l->options & HIDE_HAIR);
    if (!f->dressed) rt_log("peer: player %d: hair and arm: %d", id, gear_wear(c, eu, SLOT_ARM, "PlayerRaulHand", (uint32_t)NO_COLOUR) + (show ? hair(c, eu, 1) : 0));
    else if (show == !!(f->options & HIDE_HAIR)) hair(c, eu, show);
    f->dressed = 1;
    if (!*l->equip) return;   // the line that says what they wear is not here yet
    for (int k = 0; k < 3; k++) {
        const char *name = *l->worn[k] ? l->worn[k] : kNone[k];
        if (strcmp(name, f->worn[k]) || f->dye[k] != l->dye[k]) {
            int ok = gear_wear(c, eu, SLOT_CLOTHES + k, name, (uint32_t)(l->dye[k] - 1));
            rt_log("peer: player %d wears %s, dye %u: %d", id, name, l->dye[k], ok);
            snprintf(f->worn[k], sizeof f->worn[k], "%s", name), f->dye[k] = l->dye[k], f->cloth[k].actor = 0;
        }
        if (!coop_ref(&f->cloth[k])) coop_ref_set(&f->cloth[k], worn_named(eu, f->worn[k]));   // it comes some frames after it was put on
    }
    figure_overlaps(c, f, eu, coop_now());
}
static void figure_battery(Cpu *c, Figure *f, int slot, uint64_t eu, const CoopFigure *now) {
    int want = now->gear.battery[1] > 0 && !(now->looks.options & HIDE_BATTERY);
    if (want && !f->battery) f->battery = 1, rt_log("peer: player %d's battery: %d", id_of(slot), gear_wear(c, eu, SLOT_BATTERY, "Accessory_Battery", (uint32_t)NO_COLOUR));
    else if (!want && f->battery && now->gear.known) f->battery = 0, rt_call(c, TAKE_OFF, 3, eu, (uint64_t)PLACE_BATTERY, (uint64_t)0);
    g_their_battery[slot].left = now->gear.battery[0], g_their_battery[slot].most = now->gear.battery[1];
    g_their_battery[slot].actor = f->battery ? worn_actor(eu, PLACE_BATTERY) : 0;
}

// The sheaths of what is put away are actors of their own that hang from the figure; they are looked for twice a second.
typedef struct { uint64_t figure; Figure *f; } SheathSearch;
static int sheath_of(uint64_t a, const char *name, void *ctx) {
    SheathSearch *s = ctx;
    if (strncmp(name, "Weapon_Sheath_", 14) || s->f->sheaths == 4) return 0;
    uint64_t bind = actor_bind(a);
    if (bind && coop_linked(bind + 0x70) == s->figure) coop_ref_set(&s->f->sheath[s->f->sheaths++], a);
    return 0;
}
static void figure_sheaths(Cpu *c, Figure *f, int id, uint64_t figure, double t) {
    int hide = (f->options & HIDE_SHEATHS) != 0;
    if (!hide && !f->sheaths_hidden) return;
    if (hide && t >= f->sheaths_at) f->sheaths = 0, f->sheaths_at = t + 0.5, coop_actor_each(sheath_of, &(SheathSearch){figure, f});
    for (int i = 0; i < f->sheaths; i++) {
        uint64_t model = coop_ref(&f->sheath[i]) ? coop_actor_part(f->sheath[i].actor, 0x280) : 0;
        uint8_t seen;
        if (model && coop_get(model + 0x9c, &seen, 1) && !!seen == hide) rt_call(c, SHOW, 2, model, (uint64_t)!hide);
    }
    if (f->sheaths && hide != f->sheaths_hidden) rt_log("peer: player %d's sheaths %s", id, hide ? "hidden" : "shown");
    f->sheaths_hidden = hide && f->sheaths;
    if (!hide) f->sheaths = 0, f->sheaths_at = 0;
}

// ---- what they hold

static int hold(Cpu *c, uint64_t eu, int slot, const char *spec, int state) {
    typedef struct { const char *text; uint32_t room; char buffer[68]; } Name;   // the game's string of up to 64
    static Name name, fused;
    int cut = (int)strcspn(spec, "+");
    snprintf(name.buffer, sizeof name.buffer, "%.*s", cut, spec), snprintf(fused.buffer, sizeof fused.buffer, "%s", spec[cut] ? spec + cut + 1 : "");
    name.text = name.buffer, fused.text = fused.buffer, name.room = fused.room = 0x40;
    uint32_t extra = *fused.buffer ? 0x17 : 0xffffffff;
    uint64_t sp = c->sp, stack[6] = {0, 0, 0, extra, 0, slot == 7 ? 0xffffffff : 0};
    c->sp = (sp - 128) & ~15ull;
    memcpy((void *)(uintptr_t)c->sp, stack, sizeof stack);
    uint64_t ok = rt_call(c, HOLD, 8, eu, (uint64_t)slot, (uint64_t)(uintptr_t)&name, (uint64_t)state, (uint64_t)0x18, (uint64_t)extra, (uint64_t)(uintptr_t)&fused, (uint64_t)1);
    c->sp = sp;
    return (int)(ok & 1);
}
static void figure_replaced(Cpu *c, Figure *f, int k, uint64_t piece, double t) {   // deleted before the new piece is there, both would go
    CoopRef *old = &f->before[k];
    if (!old->actor || (piece == old->actor && t - f->before_at[k] <= 5)) return;
    if (piece && piece != old->actor && coop_ref(old)) {
        uint64_t part = coop_fused_to(old->actor);
        if (part) coop_thing_remove(c, part);
        coop_thing_remove(c, old->actor);
    }
    memset(old, 0, sizeof *old);
}
static void figure_hold(Cpu *c, Figure *f, int id, uint64_t eu, int k, const char *spec, int state, double t) {
    static int said;
    int place = kHeld[k].place, say = said < 200;
    uint64_t piece = held_piece(eu, place), part = coop_fused_to(piece);
    if (piece) theirs_note(piece), theirs_note(part);
    figure_replaced(c, f, k, piece, t);
    if (*spec && strcmp(spec, f->held[k])) {
        if (piece && *f->held[k]) coop_ref_set(&f->before[k], piece), f->before_at[k] = t;
        f->state[k] = state == DRAWN ? DRAWN : AWAY;
        int ok = hold(c, eu, kHeld[k].slot, spec, f->state[k]);
        snprintf(f->held[k], sizeof f->held[k], "%s", spec);
        if (say) said++, rt_log("peer: player %d's %s is %s, %s: %d", id, kHeld[k].what, spec, f->state[k] == DRAWN ? "drawn" : "put away", ok);
    } else if (!*spec && *f->held[k]) {
        rt_call(c, LET_GO, 7, eu, (uint64_t)place, (uint64_t)0, (uint64_t)0, (uint64_t)0, (uint64_t)0, (uint64_t)1);
        if (part) coop_thing_remove(c, part);
        if (say) said++, rt_log("peer: player %d has no %s (%s) any more", id, kHeld[k].what, f->held[k]);
        f->held[k][0] = 0, f->state[k] = 0;
    } else if (*f->held[k] && (state == DRAWN || state == AWAY)) {   // the figure may change it by itself: compared with what it has, not what was asked
        uint32_t has = 0;
        coop_get(eu + HELD_STATES + 4 * (uint64_t)place, &has, 4);
        if (has == 4) has = AWAY;
        if ((has == DRAWN || has == AWAY) && (int)has != state && (state != f->state[k] || t - f->state_at[k] >= 0.5))
            rt_call(c, SET_STATE, 3, eu, (uint64_t)place, (uint64_t)state), f->state[k] = state, f->state_at[k] = t;
    }
}
static int figure_arrow(uint64_t eu) {   // is one on the string? The game's own field: a shot may have failed
    int32_t slot = -1;
    coop_get(eu + HELD_ARROW, &slot, 4);
    return slot >= 0;
}
// A figure's arrows are plain: what is fused to its player's comes with the shot (coop_shots.c). Left alone, the game would put on
// what its own pouch says: the text with this key among the actor's settings (a table of key and index, and the texts).
static void plain_arrows(uint64_t figure) {
    enum { ARROW_FUSED = 0xd43f7fbf };
    static const char none[1] = "";
    uint64_t all = STEPS(coop_actor_part(figure, 0), 0x10), table = STEPS(all, 0x60), text = STEPS(all, 0x18), empty = (uint64_t)(uintptr_t)none;
    uint32_t size = coop_get32(all + 0x6c), count = coop_get32(all + 0x10), at[2];
    if (!table || !text || !size || size > 4096) return;
    for (uint32_t n = 0, i = (uint32_t)ARROW_FUSED % size; n < size && coop_get(table + 8 * (uint64_t)i, at, 8) && at[0]; n++, i = (i + 1) % size)
        if (at[0] == (uint32_t)ARROW_FUSED) {
            uint64_t slot = text + 8 * (uint64_t)at[1];
            if (at[1] < count && coop_get64(slot) != empty) coop_put(slot, &empty, 8);
            return;
        }
}
void coop_figure_nock(Cpu *c, uint64_t figure) {
    plain_arrows(figure);
    int open = coop_links_open();
    rt_call(c, ARROW_ON, 1, actor_eu(figure));
    coop_links_close(open);
    coop_shots_string(figure);
}
static void figure_bow(Cpu *c, Figure *f, int id, uint64_t figure, uint64_t eu, const PoseGear *g) {
    float charge = g->bow == DRAWN ? g->charge : 0;
    int want = g->arrow && g->bow == DRAWN;
    coop_put(eu + HELD_CHARGE, &charge, 4);
    f->arrow = figure_arrow(eu);
    if (want == f->arrow) return;
    if (!coop_actor_part(figure, 0x448)) {
        if (!f->no_shooter++) rt_log("peer: player %d's figure cannot shoot: no arrow on its string", id);
        return;
    }
    if (want) coop_figure_nock(c, figure);
    else rt_call(c, ARROW_OFF, 1, eu);
    f->arrow = figure_arrow(eu);
}
static void figure_gear(Cpu *c, Figure *f, int id, uint64_t figure, uint64_t eu, const CoopFigure *now, double t) {
    const PoseGear *g = &now->gear;
    const int state[3] = {g->weapon, g->shield, g->bow};
    static uint8_t on = 1;
    const char *next = now->looks.equip;
    if (!*next) return;   // not said yet
    for (int k = 0; k < 3; k++) {
        char spec[64];
        size_t n = strcspn(next, "|");
        snprintf(spec, sizeof spec, "%.*s", (int)n, next), next += n + (next[n] == '|');
        if (now->looks.options & kHeld[k].hide && state[k] != DRAWN) spec[0] = 0;   // hidden while put away
        figure_hold(c, f, id, eu, k, spec, g->known ? state[k] : 0, t);
    }
    if (!g->known) return;
    if (*f->held[2]) figure_bow(c, f, id, figure, eu, g);
    for (int k = 0; k < 2; k++) {
        int run = g->zonai[k] != 0;
        if (!*f->held[k] || run == f->device[k]) continue;
        if (run) rt_call(c, DEVICE_ON, 3, eu, (uint64_t)(uintptr_t)&on, (uint64_t)kHeld[k].place);
        else rt_call(c, DEVICE_OFF, 2, eu, (uint64_t)kHeld[k].place);
        rt_log("peer: player %d's device on the %s %s", id, kHeld[k].what, run ? "runs" : "stops");
        f->device[k] = run;
    }
}
// What is fused to a player's weapon or shield went off in their game: so does the figure's, dying of the same reason.
static PlatMutex g_burst_lock = PLAT_MUTEX_INIT;
static struct { int who, shield, reason; char name[40]; } g_burst[8];
static int g_bursts;
void coop_figure_burst(int player, int shield, int reason, const char *name) {
    plat_mutex_lock(&g_burst_lock);
    if (g_bursts < 8) {
        g_burst[g_bursts].who = player, g_burst[g_bursts].shield = shield, g_burst[g_bursts].reason = reason;
        snprintf(g_burst[g_bursts++].name, sizeof g_burst[0].name, "%s", name);
    }
    plat_mutex_unlock(&g_burst_lock);
}
void figure_bursts(Cpu *c) {
    __typeof__(g_burst) q;
    if (!__atomic_load_n(&g_bursts, __ATOMIC_RELAXED)) return;
    plat_mutex_lock(&g_burst_lock);
    int n = g_bursts;
    memcpy(q, g_burst, sizeof q), g_bursts = 0;
    plat_mutex_unlock(&g_burst_lock);
    for (int i = 0; i < n; i++) {
        int s = slot_of(q[i].who);
        uint64_t part = s >= 0 ? coop_fused_to(coop_worn(figure_actor(s), q[i].shield ? 4 : 0)) : 0;
        coop_thing_mortal(part, 1);
        rt_log("peer: player %d's fused %s went off (reason %d)%s", q[i].who, q[i].name, q[i].reason, part && coop_thing_die(c, part, q[i].reason) >= 0 ? "" : ": the figure has none");
    }
}

// ---- each frame

// Where Link's bones are in the figure's model, by name. A character keeps their own size: their hip stands as high as their own
// (Link's at 0.977 m), and moves that much more or less.
static void figure_map(Figure *f, int id, uint64_t model) {
    Bones b;
    float hip = 0;
    if (!model_bones(model, &b)) return;
    int found = game_skeleton_map(b.skeleton, f->map);
    if (f->map[1] >= 0) coop_get(b.bone + (uint64_t)f->map[1] * BONE_SIZE + 0x54, &hip, 4);
    f->stretch = !*f->who ? 0 : hip > 0.2f && hip < 3 ? hip / 0.977f : 1;
    f->mapped = 1;
    rt_log("peer: player %d's figure (%s): %d of Link's %d bones in its %d", id, *f->who ? f->who : "Link", found, LINK_BONES, b.n);
}
// The model is taken only when it is the same kind of object as Link's.
static uint64_t figure_model(uint64_t figure) {
    uint64_t m = actor_body(figure), link = STEPS(game_player_actor(), 0x238, 0x3e0);
    return m && link && coop_get64(m) == coop_get64(link) ? m : 0;
}
static void figure_drop(Cpu *c, int slot, const char *why) {
    puppet_drop(c, PUPPET_FIGURE, slot, why);
    g_their_battery[slot].actor = 0;
    memset(&g_figure[slot], 0, sizeof g_figure[slot]);
}
void figures_away(Cpu *c, int slot) { centre(c, slot, NULL); }
void figures_tick(Cpu *c, int slot, const float me[3], double t) {
    static CoopFigure now;
    Puppet *p = &g_puppet[PUPPET_FIGURE][slot];
    Figure *f = &g_figure[slot];
    int id = id_of(slot), have = coop_player_figure(id, &now);
    const char *centres = cfg_get("TOTK_PEER_CENTRES");
    centre(c, slot, have && in_the_open(id) && !(centres && *centres == '0') ? now.body.pos : NULL);
    if (puppet_gone(PUPPET_FIGURE, slot)) figure_drop(c, slot, "the game took it");
    if (!have || !near_enough(now.body.pos, me) || strcmp(f->who, now.looks.character)) {
        if (p->actor || p->watch) figure_drop(c, slot, !have ? "gone" : strcmp(f->who, now.looks.character) ? "someone else now" : "far away");
        if (!have || !near_enough(now.body.pos, me)) return;
        snprintf(f->who, sizeof f->who, "%s", now.looks.character);
    }
    memcpy(f->zgw, now.looks.zgw, sizeof f->zgw);
    char name[48], pack[96];
    snprintf(pack, sizeof pack, "Pack/Actor/CoopPeer_%s.pack.zs", f->who);
    if (*f->who && !f->as_link && !romfs_mod_file(pack)) f->as_link = 1;
    snprintf(name, sizeof name, "CoopPeer_%s", *f->who && !f->as_link ? f->who : "link");
    if (!puppet_stands(c, PUPPET_FIGURE, slot, name, &now.body, t, NULL, 0)) {
        if (*f->who && !f->as_link && p->asked == t && !p->watch) {   // the game knows no such actor
            f->as_link = 1, p->asked = 0;
            rt_log("peer: player %d's character %s is not in this install's actor list: drawn as Link (run Setup again)", id, f->who);
        }
        return;
    }
    if (!horse_carries(slot)) puppet_place(c, PUPPET_FIGURE, slot, &now.body);
    uint64_t eu = actor_eu(p->actor);
    if (eu) {
        if (now.looks.options != f->options) rt_log("peer: player %d's options are %02x", id, now.looks.options);
        if (!*f->who || f->as_link) figure_clothes(c, f, id, eu, &now.looks);   // a character has their own
        f->options = now.looks.options;
        figure_gear(c, f, id, p->actor, eu, &now, t);
        figure_battery(c, f, slot, eu, &now);
    }
    figure_sheaths(c, f, id, p->actor, t);
    if (!p->model) p->model = figure_model(p->actor);
    if (p->model && !f->mapped) figure_map(f, id, p->model);
    if (f->mapped) puppet_pose(PUPPET_FIGURE, slot, &now.body, f->map, f->stretch);
}
