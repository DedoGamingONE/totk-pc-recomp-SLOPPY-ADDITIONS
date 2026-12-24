// Where the game's own steps call the co-op (patch sets coop and hithook of recomp/patches-v143.txt, game version 1.4.3). Nothing is
// decided here: a hook fetches what its module needs from the registers, asks it, and does what the replaced instruction did.
//
// There are three kinds of site. In place of a call: the hook goes on into the called function (go_on, which returns to the site as
// the game's own call would), makes the call itself where the module comes after it (as_was), or leaves it out. In place of any other
// instruction: the hook does that instruction, and every register it does not write must be as before (KEPT). They run on whichever
// of the game's threads is there.
//
// The file is compiled for each install: the hooks are addresses on the game version's patch page.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "char_model.h"
#include "cfg.h"
#include "coop_actors.h"
#include "coop_clock.h"
#include "coop_death.h"
#include "coop_devices.h"
#include "coop_effects.h"
#include "coop_figures.h"
#include "coop_game.h"
#include "coop_glue.h"
#include "coop_hooked.h"
#include "coop_known.h"
#include "coop_menus.h"
#include "coop_pins.h"
#include "coop_rewards.h"
#include "coop_target.h"
#include "coop_travelers.h"
#include "coop_triggers.h"
#include "coop_weather.h"
#include "cpu.h"
#include "host.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define X(n) (c->x[n])
#define GAME(at) (0x7000000000ull + (at))   // a function of the game, by its place in main

static void go_on(Cpu *c, uint64_t at) { c->pc = GAME(at), rt_dispatch(CPUB(c)); }
static uint64_t as_was(Cpu *c, uint64_t at) { return rt_call(c, GAME(at), 8, X(0), X(1), X(2), X(3), X(4), X(5), X(6), X(7)); }
typedef struct { uint64_t x[31], sp, nzcv; __uint128_t v[32]; } Registers;   // v too: what a module calls in the game uses them
static Registers registers(const Cpu *c) {
    Registers r = {.sp = c->sp, .nzcv = c->nzcv};
    memcpy(r.x, c->x, sizeof r.x), memcpy(r.v, c->v, sizeof r.v);
    return r;
}
static void put_back(Cpu *c, const Registers *r) {
    memcpy(c->x, r->x, sizeof r->x), memcpy(c->v, r->v, sizeof r->v);
    c->sp = r->sp, c->nzcv = r->nzcv;
}
#define KEPT(...) do { Registers kept_ = registers(c); __VA_ARGS__; put_back(c, &kept_); } while (0)

static uint64_t node_actor(uint64_t node) {   // whose behaviour a node of an AI or animation graph belongs to
    return node ? coop_get64(coop_get64(coop_get64(node + 8) + 8) + 0x1f8) : 0;
}

// ---- whom enemies see, and where
static void target_refreshed(Cpu *c) {
    uint64_t record = X(0);
    coop_target_before_refresh(record);
    as_was(c, 0x461500);
    coop_target_after_refresh(record);
}
static void actor_place_asked(Cpu *c) {   // x0: the link to an actor, x1: where its place goes
    static __thread float unused[4];
    X(20) = X(0);
    if (coop_target_actor_pos(LD64(X(0)), X(1))) X(1) = (uint64_t)(uintptr_t)unused;   // answered: the game's answer goes nowhere
}
static void thing_looked_at(Cpu *c) {
    uint64_t thing = X(0), point = X(8);
    as_was(c, 0x92ac0c);
    coop_target_look(thing, point);
}
static void thing_perceived(Cpu *c) {
    uint64_t thing = LD64(X(0) + 0x30);
    X(22) = thing ? coop_target_perceived(LD64(X(19) + 0xb0), thing) : 0;
}
static void sensors_done(Cpu *c) {
    coop_target_sensed(c);
    X(8) = (uint64_t)(int64_t)(int32_t)LD32(X(19) + 0x60);
}

// ---- dying
static void life_taken(Cpu *c) { X(13) = (uint32_t)coop_life_step(X(9), (int32_t)X(10), (int32_t)X(8)); }
static void event_asked(Cpu *c) {   // Link's update; of the events it asks for only the Game Over counts (its descriptor)
    if (X(1) == GAME(0x36788a8)) coop_game_over(X(19));
    as_was(c, 0x2b231cc);
}
static void event_result(Cpu *c) {   // Sequence_EventResult: which button of the Game Over screen
    static const char *const nothing = "";
    const char *result = X(1) ? (const char *)(uintptr_t)LD64(X(1)) : NULL;
    if ((uint32_t)X(2) == 0x6000f875 && result && coop_retry(result)) X(1) = (uint64_t)(uintptr_t)&nothing;
    as_was(c, 0xd3e670);
}
static void pause_kind(Cpu *c) {
    if ((uint32_t)as_was(c, 0x7d4310) == 0xb5b0a658 && coop_retry_pause()) X(0) = 0;   // GameOverPause; 0 is no pause at all
}
static void dead_hands_open(Cpu *c) { if (!coop_death_keeps_gear((int)X(2))) as_was(c, 0x1b738e4); }

// ---- things: picked up, let go, made, gone
static void picked_up(Cpu *c) { if (!coop_item_pickup(c, X(0), 0)) go_on(c, 0x1bd9f24); }
static void collected(Cpu *c) { if (!coop_item_pickup(c, X(0), 1)) go_on(c, 0x1bd80b8); }
static void let_go(Cpu *c) {
    KEPT(coop_item_released(X(0), X(1), X(2)));
    go_on(c, 0x1b599ac);
}
static void out_of_pouch(Cpu *c) {
    KEPT(coop_item_dropped(X(0)));
    go_on(c, 0x2098590);
}
static void gear_dropped(Cpu *c) {
    uint64_t part = X(0);
    uint8_t before = 0;
    coop_get(part + 0x516, &before, 1);   // it is on the ground
    as_was(c, 0x1b694d4);
    coop_gear_dropped(c, part, before);
}
static void gear_thrown(Cpu *c) {
    KEPT(coop_weapon_thrown(c, X(19)));
    go_on(c, 0x567750);
}
static void bloom_opens(Cpu *c) {
    X(1) = c->sp + 0x50;
    coop_item_bloom(X(19) ? LD64(X(19) + 0x10) : 0, X(1), X(0));
}
static void died(Cpu *c) {
    coop_item_died(X(19), (int)X(1));
    go_on(c, 0x1b4fb9c);
}
static void actor_made(Cpu *c) {   // of any kind: x8 is that kind's function
    coop_actor_created(X(0), X(2), (int)X(1));
    c->pc = X(8), rt_dispatch(CPUB(c));
}
static void fuse_asked(Cpu *c) { if (!coop_fuse_request(X(0), X(1))) go_on(c, 0x1b23ed0); }
static void fused(Cpu *c) {
    uint64_t attach = X(0), weapon = X(1);
    as_was(c, 0x4fd1bc);
    coop_fuse_commit(c, attach, weapon);
}
static void boulder_lets_go(Cpu *c) {   // x0: inside one of the places for drops made ahead, 8 behind whose they are
    uint32_t whose = X(0) ? LD32(X(0) - 8) : 0;
    as_was(c, 0x1c777b8);
    coop_ore_released(whose);
}
static void body_placed(Cpu *c) {   // asked for nearly every actor in the world
    uint64_t actor = X(0), place = X(1);
    if (!coop_pose_pinned(actor)) { go_on(c, 0x257310); return; }
    as_was(c, 0x257310);
    coop_pose_override(actor, place);
}

// ---- shots and hits
static void shot(Cpu *c) {
    uint64_t part = X(0), what = X(1);
    float from[3] = {0}, way[3] = {0};
    coop_shot_before(part, X(3), X(5));
    coop_get(X(3), from, sizeof from), coop_get(X(5), way, sizeof way);
    as_was(c, 0x1bfbc44);
    KEPT(coop_shot(part, what, from, way));
}
static void shot_over(Cpu *c) {
    coop_shot_end(coop_get64(X(0) + 0x18));
    go_on(c, 0x7307e8);
}
static void shot_reason(Cpu *c) {   // the game writes a line for its log here, each reason its own
    uint64_t actor = node_actor(X(19));
    int why = X(3) == GAME(0x2c9aead) ? SHOT_TIMED_OUT : X(3) == GAME(0x2cdd462) ? SHOT_TOO_FAR
              : X(3) == GAME(0x2c1636d) ? SHOT_HIT_WALL : X(3) == GAME(0x2c7164b) ? SHOT_HIT_FOE : 0;
    if (actor && why) coop_shot_why(actor, why);
    go_on(c, 0x408590);
}
static void arrow_counted(Cpu *c) { if (!coop_figure_eu(X(0))) go_on(c, 0x1b78bb0); }   // this player's arrows, not of a figure's shot
static void hit_asked(Cpu *c) {
    uint64_t from = coop_get64(X(2)), target = coop_get64(X(5));
    if (coop_hit_refused(from, target, X(3))) { X(0) = 0; return; }
    go_on(c, 0x1a52548);
}
static void link_is_hit(Cpu *c) {
    KEPT(coop_strike_step(c));
    go_on(c, 0x315dd4);
}

// ---- figures of the other players, and how everybody looks
static void bones_done(Cpu *c, uint64_t at) {   // a model's bones are final: Link's are read, a figure's written
    game_player_pose_capture(X(0));
    coop_puppet_matrices(X(0));
    coop_horse_neck(X(0));
    go_on(c, at);
}
static void bones_1(Cpu *c) { bones_done(c, 0x451390); }
static void bones_2(Cpu *c) { bones_done(c, 0x24cc30); }
static void energy_shown(Cpu *c) {
    c->v[9] = (__uint128_t)LD32(c->sp + 0x30);
    coop_battery_values(c);
}
static void glider(Cpu *c, int open) {
    X(0) = node_actor(X(0));   // that is all the replaced call does
    coop_glide(X(0), open);
}
static void glider_opens(Cpu *c) { glider(c, 1); }
static void glider_closes(Cpu *c) { glider(c, 0); }
static void pouch_worn(Cpu *c) { if (coop_figure_player(node_actor(X(0))) < 0) go_on(c, 0x2791ee0); }   // a figure wears its own player's
// The animations of one actor come from up to 32 files, each with the skeleton it was made for where the bones are to be fitted. A
// cutscene's own animations have none: they are made for Link. When Link is drawn as somebody else, they get his other files' one.
static void animations_joined(Cpu *c) {
    uint64_t skeletons = X(4) + 0x18, links = 0;
    uint32_t n = (uint32_t)X(3);
    const char *drawn = char_model_drawn();
    if (drawn && *drawn && X(20) && X(1) && X(4) && n <= 32 && coop_get64(X(20) + 0x70) == game_player_actor() && game_player_actor()) {
        for (uint32_t i = 0; i < n && !links; i++) links = LD64(skeletons + 8 * i);
        for (uint32_t i = 0; links && i < n; i++) if (!LD64(skeletons + 8 * i)) ST64(skeletons + 8 * i, links);
        if (links && !LD64(X(4) + 0x10)) ST64(X(4) + 0x10, skeletons);
    }
    as_was(c, 0xa0a1f0);
}
// ZGW's animation nodes look at this player's save and settings. For another player's figure the value is that player's.
static int zgw_value(uint64_t node, uint64_t name_at, float *out) {
    char name[48] = "";
    int part = coop_figure_part(node_actor(node));
    uint64_t text = part >= 0 ? coop_get64(coop_get64(node + name_at) & ~3ull) : 0;
    if (!text || !coop_get(text, name, sizeof name - 1)) return 0;
    name[sizeof name - 1] = 0;
    return coop_figure_zgw(part, name, out);
}
static void zgw_value_for(Cpu *c, uint64_t name_at) {
    float v;
    uint32_t bits;
    if (!zgw_value(X(19), name_at, &v)) return;
    memcpy(&bits, &v, 4);
    c->v[0] = c->v[0] >> 32 << 32 | bits;
}
static void zgw_frame(Cpu *c) { zgw_value_for(c, 0x30), go_on(c, 0x67ba78); }
static void zgw_float(Cpu *c) { zgw_value_for(c, 0x20), c->pc = X(8), rt_dispatch(CPUB(c)); }
// ZGW's scripts on clothes also keep what this player wears on his head (his colours are looked up by it), and change his colours
// when he presses the buttons for it. On another player's figure they do neither: they write what he wears, and see no controller.
static uint64_t text_kept(uint64_t node) {   // the node's text: a word that holds where the characters are, with two bits of its own
    static __thread char own[3][48];
    static __thread const char *at;
    int part = coop_figure_part(node_actor(node));
    static int off = -1;   // TOTK_COOP_ZGW_KEPT=0: as it was, for a test
    if (off < 0) { const char *v = cfg_get("TOTK_COOP_ZGW_KEPT"); off = v && *v == '0'; }
    if (off || part < 0 || (part & 3) == 3 || !coop_clothes_of(game_player_actor(), own)) return LD64(node + 0x40);
    at = own[part & 3];
    return (uint64_t)(uintptr_t)&at;
}
static void text_kept_1(Cpu *c) { X(8) = text_kept(X(0)); }
static void text_kept_2(Cpu *c) { X(9) = text_kept(X(0)); }
static void controller_asked(Cpu *c) {
    if (coop_figure_part(node_actor(X(19))) >= 0) X(0) = 0;
    X(20) = (uint32_t)X(0);
}
static void item_known(Cpu *c) { X(0) = rt_call(c, GAME(0x1bd9dac), 1, X(0)) & 1 || coop_item_no_show(X(19)); }
static void sheathed(Cpu *c, uint64_t at, int turn) {   // where a weapon on a back sits: x0 the weapon's holder, x1 the answer
    uint64_t holder = X(0), out = X(1), wearer = 0;
    float v[3];
    int slot = -1;
    if (holder && coop_get32(holder + 0x38) == 1) wearer = rt_call(c, GAME(0x2fb468), 1, holder);
    rt_call(c, GAME(at), 2, holder, out);
    if (holder && out && coop_peer_placement_vector(holder, wearer, turn, v, &slot)) coop_put(out, v, sizeof v);
}
static void sheathed_place(Cpu *c) { sheathed(c, 0x60342c, 0); }
static void sheathed_turn(Cpu *c) { sheathed(c, 0x602318, 1); }

static void effect_starts(Cpu *c) {   // x0: whose, x1: which
    KEPT(coop_effect_started(X(0), X(1)));
    X(8) = LD64(X(1));
}
static void hit_shown(Cpu *c) {   // x1: what the game knows of it
    KEPT(coop_hit_shown(X(1)));
    go_on(c, 0x7c5278);
}

// ---- glue and devices
static void joint_made(Cpu *c) { coop_glue_made(as_was(c, 0x1916830)); }
static void bond_measured(Cpu *c) {   // the two bodies, and where in each of them the bond is
    coop_glue_frames(X(1), X(2), X(3), X(4));
    go_on(c, 0x299daec);
}
static void autobuild_joint(Cpu *c) {
    coop_glue_frames(X(25), X(26), X(24) + 0x30, X(24) + 0x60);
    joint_made(c);
}
static void joint_removed(Cpu *c) {
    coop_glue_unbond(X(1), X(2) & 1);
    go_on(c, 0x1cf54d4);
}
static void physics_gone(Cpu *c) { X(20) = X(0), coop_glue_destroyed(X(0)); }
// Who pays for a running device: 1 the player with the battery, 2 nobody. One that another player switched on is not paid here.
static void energy_payer(Cpu *c) {
    if ((uint32_t)X(0) != 1 || !coop_dev_free(coop_get64(X(19) + 0x18))) return;
    X(0) = 2, ST32(X(19) + 0x28, 2);
}
static void device_payer(Cpu *c) { ST32(X(19) + 0x44, X(8)), energy_payer(c); }
static void build_payer(Cpu *c) { energy_payer(c), ST64(X(19) + 0x28, X(0)); }
static void device_told(Cpu *c) {   // the message: who sent it, then its kind
    uint64_t device = X(10);
    uint32_t kind = LD32(X(20) + 4), sender = LD32(X(20));
    X(10) = LD64(device + 0x228);
    if (kind == 0x6b510000 || kind == 0x6b510001 || kind == 0x6b510003) coop_dev_msg(device, kind, sender);   // on, off, the other
}
static void device_switched(Cpu *c) {   // whatever the cause; the flags say whether a message or a hit asked for it
    uint64_t node = X(0), actor = node_actor(node), gear = coop_get64(coop_get64(actor + 0x228) + 0x530);
    int asked = X(1) & 1;
    uint8_t message = 0, message2 = 0, by_hit = 0, on = 0;
    coop_get(node + 0x40, &message, 1), coop_get(node + 0x9c, &message2, 1), coop_get(gear + 0x8d, &by_hit, 1);
    as_was(c, 0x9fb82c);
    coop_get(node + 0x9a, &on, 1);
    coop_dev_switched(actor, asked, on & 1, message, message2, by_hit);
}

// ---- the world: ground, logic, travelers, weather, the map
static void ground_loaded(Cpu *c) {
    uint64_t loader = X(0);
    as_was(c, 0x65b710);
    KEPT(coop_ground_tick(c, loader));
}
static void logic_made(Cpu *c) { coop_trg_group(as_was(c, 0x504d4), 1); }
static void logic_gone(Cpu *c) { coop_trg_group(X(0), 0), X(0) = LD64(X(0) + 0x20); }
static void travelers(Cpu *c) {
    KEPT(coop_travelers_frame(c, X(0)));
    X(8) = LD64(X(0) + 0x78);
}
static void dragons(Cpu *c) {
    KEPT(coop_dragons_frame(c, X(0)));
    X(8) = *(volatile uint8_t *)(uintptr_t)(X(0) + 0x41);
}
static void weather_chosen(Cpu *c) { coop_weather_asked(c, GAME(0x22fed8)); }
static void map_made(Cpu *c) {   // from the stack: the icons, what they are made in, the map's screen
    uint64_t icons = LD64(c->sp + 0x170);
    KEPT(coop_minimap_made(c, icons, LD64(c->sp + 0x168), LD64(c->sp + 0x800)));
    X(19) = icons;
}
static void map_shown(Cpu *c) {
    KEPT(coop_minimap_frame(c, X(0)));
    X(9) = LD64(X(0) + 0x1010);
}

// ---- what an event gives, and quests
// Some events hand out armour that every player gets for themselves: from a chest, which each of them opens, and in Koltin's shop.
static int in_own_event(Cpu *c) {   // the event's flows; which of them runs does not matter, as giving is a flow of its own
    uint64_t event = coop_get64(coop_get64(GAME(0x3ada558)) + 0x58), flows = coop_get64(event + 0xeb8);
    uint32_t n = coop_get32(event + 0xeb0);
    int own = 0;
    for (uint32_t i = 0; flows && n <= 64 && i < n && !own; i++) {
        uint64_t flow = coop_get64(flows + 8 * i), get_name = coop_get64(coop_get64(flow) + 0x40);
        char name[48] = "";
        if (!get_name || !coop_get(coop_get64(rt_call(c, get_name, 1, flow)), name, sizeof name - 1)) continue;
        own = !strncmp(name, "DmF_SY_Treasure", 15) || !strcmp(name, "Npc_NushiShop");
    }
    return own;
}
static void event_gives(Cpu *c) {
    enum { ARMOUR = 4 };
    int n = (int)X(4), kind = (int)X(3);
    char item[48] = "";
    if (X(1)) coop_get(coop_get64(X(1)), item, sizeof item - 1);
    if (as_was(c, 0x20986b0) & 1 && *item) KEPT(coop_rewards_pouch_add(item, n, kind, kind == ARMOUR && in_own_event(c)));
}
static void event_pays(Cpu *c) {
    int n = (int)X(0);
    as_was(c, 0x21960a0);
    coop_rewards_rupee_add(n);
}
static void quest_steps(Cpu *c, int in_event) {
    uint32_t quest = (uint32_t)X(1), step = (uint32_t)X(2);
    int took = as_was(c, 0x1a43d9c) & 1;
    coop_rewards_step(quest, step, in_event, took);
}
static void quest_step_event(Cpu *c) { quest_steps(c, 1); }
static void quest_step_logic(Cpu *c) { quest_steps(c, 0); }
static void quest_looked_up(Cpu *c) {   // before an event sets a step, which it leaves out when the quest is done; x19 has the step's name
    uint32_t quest = (uint32_t)X(2);
    uint64_t out = X(1), node = X(19);
    char step[16] = "";
    if (!(as_was(c, 0xd7405c) & 1) || coop_get32(coop_get64(out) + 0x10) != COMPLETE_STEP) return;
    if (coop_get(coop_get64(coop_get64(node + 0x30) & ~3ull), step, 9) && !strcmp(step, "Complete")) coop_rewards_attempt(quest);
}

static void awaited_actors(Cpu *c) {   // coop_actors.c coop_links_open
    if (!coop_links_shut(1)) return;
    as_was(c, 0x753590);
    coop_links_shut(0);
}

// ---- weapon pictures (coop_icons.c)
static void hand_to_slot(Cpu *c) {
    uint64_t data = X(0), entry = X(1), gear = X(27);
    int slot = (int)X(4);
    int there = as_was(c, 0x282ed8) & 1, leave = 0;
    if (there) KEPT(leave = coop_icons_changing(c, gear, (unsigned)X(28), slot, X(21), data, entry));
    if (leave) X(0) = 0;   // as without such a slot
}
static void picture_kept(Cpu *c) {
    uint64_t photo = LD64(c->sp + 0x1b0), manager = LD64(c->sp + 0x1b8), entry = c->sp + 0x290;
    int outdated;
    KEPT(uint64_t model = rt_call(c, GAME(0x1b0950), 2, manager + 0x1fd20, (uint64_t)1);
         outdated = coop_icons_outdated(c, manager, model, photo ? coop_get64(photo + 0xb0) : 0, kept_.x[0], entry, kept_.x[2]));
    if (outdated) X(0) = 0; else go_on(c, 0x923d20);
}

static const struct { uint16_t at; void (*hook)(Cpu *c); } kHooks[] = {   // on the patch page, as the sites have it
    {0x1400, thing_looked_at}, {0x1410, actor_place_asked}, {0x1420, sensors_done}, {0x1430, life_taken}, {0x1440, event_asked},
    {0x1470, body_placed}, {0x1490, picked_up}, {0x14a0, collected}, {0x14b0, let_go}, {0x14c0, bloom_opens}, {0x14d0, died},
    {0x14e0, bones_1}, {0x14f0, bones_2}, {0x1500, gear_thrown}, {0x1510, actor_made}, {0x1520, shot}, {0x1530, shot_over},
    {0x1540, shot_reason}, {0x1550, energy_shown}, {0x1560, autobuild_joint}, {0x1570, animations_joined}, {0x1580, joint_made},
    {0x1590, bond_measured}, {0x15a0, joint_removed}, {0x15b0, physics_gone}, {0x15c0, device_payer}, {0x15d0, build_payer},
    {0x15f0, device_told}, {0x1600, device_switched}, {0x1610, ground_loaded}, {0x1620, map_made}, {0x1630, map_shown},
    {0x1640, coop_clock_set}, {0x1650, coop_clock_step}, {0x1660, event_gives}, {0x1670, event_pays}, {0x1680, quest_step_event},
    {0x1690, quest_step_logic}, {0x16a0, quest_looked_up}, {0x16b0, hand_to_slot}, {0x16c0, picture_kept}, {0x16d0, out_of_pouch},
    {0x16e0, gear_dropped}, {0x16f0, pouch_worn}, {0x1700, fuse_asked}, {0x1710, fused}, {0x1720, weather_chosen},
    {0x1730, coop_menus_held}, {0x1740, boulder_lets_go}, {0x1750, event_result}, {0x1760, pause_kind}, {0x1770, coop_menus_throw},
    {0x1780, coop_menus_box}, {0x1790, coop_menus_picked}, {0x17a0, hit_asked}, {0x17c0, arrow_counted},
    {0x17d0, dead_hands_open}, {0x17e0, logic_made}, {0x17f0, logic_gone}, {0x1800, glider_opens}, {0x1810, glider_closes},
    {0x1820, travelers}, {0x1830, dragons}, {0x1850, link_is_hit}, {0x1860, zgw_frame}, {0x1870, zgw_float}, {0x1880, sheathed_place},
    {0x1890, sheathed_turn}, {0x18a0, effect_starts}, {0x18b0, hit_shown}, {0x18c0, awaited_actors}, {0x18d0, text_kept_1}, {0x18e0, text_kept_2},
    {0x18f0, controller_asked}, {0x1900, item_known}, {0x1da0, target_refreshed}, {0x1db0, thing_perceived},
};
__attribute__((constructor)) static void coop_hooks(void) {
    for (size_t i = 0; i < sizeof kHooks / sizeof *kHooks; i++) rt_register_host(RT_PATCH_PAGE + kHooks[i].at, kHooks[i].hook);
}

#endif
