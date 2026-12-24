// The co-op: where its parts (coop_*.c) are called from. Every frame's work, what the game makes and lets die, and the lines
// that come from the other players. Off, and none of it runs, without TOTK_COOP:
//   TOTK_COOP=host:<port>              this game is the room, up to three others join it
//   TOTK_COOP=join:<address>:<port>    it joins one, or a server (server/totk_coop_server.c)
// 1.4.3 only. How the games agree on things: docs/online-protocol.md.
#include <string.h>

#include "cfg.h"
#include "coop_actors.h"
#include "coop_breaks.h"
#include "coop_chat.h"
#include "coop_clock.h"
#include "coop_death.h"
#include "coop_devices.h"
#include "coop_effects.h"
#include "coop_figures.h"
#include "coop_foes.h"
#include "coop_game.h"
#include "coop_glue.h"
#include "coop_hooked.h"
#include "coop_items.h"
#include "coop_keys.h"
#include "coop_load.h"
#include "coop_made.h"
#include "coop_menus.h"
#include "coop_moves.h"
#include "coop_pins.h"
#include "coop_places.h"
#include "coop_player.h"
#include "coop_rescue.h"
#include "coop_session.h"
#include "coop_solo.h"
#include "coop_strike.h"
#include "coop_target.h"
#include "coop_test.h"
#include "coop_things_test.h"
#include "coop_travelers.h"
#include "coop_triggers.h"
#include "coop_weather.h"
#include "host.h"

// ---- the network: a line from another player

void coop_line(char *line) {
    char c = *line;
    if (c == '!' || c == '@' || c == '%') { coop_chat_receive(line); return; }
    coop_load_heard(c);
    switch (c) {
    case 'P': case 'W': coop_player_line(line); break;
    case 'E': case 'H': coop_foes_line(line); break;
    case 'F': coop_thrown_line(line); break;
    case 'D': coop_beaten_line(line); break;
    case 'i': coop_items_line(line); break;
    case 'b': coop_breaks_line(line); break;
    case 'y': case 'z': coop_moves_line(line); break;
    case 'w': coop_made_line(line); break;
    case 'g': coop_glue_line(line); break;
    case 'v': coop_devices_line(line); break;
    case 'T': coop_trg_line(line); break;
    case 'a': coop_solo_line(line); break;
    case 'f': coop_places_line(line); break;
    case 'x': case 'h': coop_effects_line(line); break;
    case 'C': case 'r': coop_clock_line(line); break;
    case 'K': if (!coop_travelers_line(line)) coop_weather_line(line); break;
    case 'G': case 'S': case 'A': case 'M': case 'Q': case 'N': case 'q': coop_progress_line(line); break;
    }
}

// ---- the game's threads

void coop_actor_created(uint64_t actor, uint64_t from, int ok) {   // from: what it was made of, with who made it and what asked for it
    char name[48] = "";
    if (!coop_role() || ok != 1 || !actor || !from) return;
    uint64_t maker = coop_get64(from + 0x70);
    if (coop_actor_name(actor, name)) coop_load_made(name);
    if (coop_things_test_made(name)) maker = game_player_actor();
    coop_shots_made(actor, maker);
    coop_breaks_made(actor, maker);
    coop_moves_made(actor);
    coop_made_note(actor, maker, coop_get64(from + 0x78));
}
void coop_item_died(uint64_t life, int reason) {   // any actor's death, once; its part for the life
    uint64_t actor = coop_role() && life ? coop_get64(life + 0x18) : 0;
    if (!actor || reason < 0 || reason > 31) return;
    coop_made_died(actor);
    coop_breaks_died(actor, reason);
    coop_moves_died(actor, reason);
    coop_thrown_died(actor, reason);
    if (!coop_shots_died(actor, reason)) coop_items_died(actor, reason);
}

// ---- the game thread, once a frame, between two of them

static void where(double t) {   // for the log of somebody who needs help
    static double next;
    float p[3];
    int life = -1;
    if ((t < next && next - t < 10) || !game_player_pos(p)) return;
    next = t + 5;
    game_player_life(&life, NULL);
    rt_log("coop: Link at %.1f %.1f %.1f, life %d", p[0], p[1], p[2], life);
}
static void frame(Cpu *c) {
    double t = coop_now(), wall = (double)plat_now_ns() / 1e9;   // the world's clock, below 0 without a world; and ours
    uint64_t link = game_player_actor();
    // these also run behind a loading screen
    coop_player_present();
    coop_rescue_tick(t >= 0);
    coop_emote_tick();
    game_player_pose_note();
    COOP_LOAD(LOAD_PLAYERS, coop_figures_tick(c, t));
    coop_effects_tick(c, t);
    coop_menus_frame();
    coop_pins_tick();
    if (t < 0) return;
    coop_places_tick(c, t);
    coop_death_tick();
    coop_solo_tick();   // whose areas are taken, before what depends on it
    COOP_LOAD(LOAD_PROGRESS, coop_progress_tick(c));
    COOP_LOAD(LOAD_ENEMIES, coop_foes_tick(c, t));
    coop_duel_tick(coop_self());
    coop_shots_tick(t);
    COOP_LOAD(LOAD_ITEMS, coop_items_tick(c, t));
    COOP_LOAD(LOAD_BREAKS, coop_breaks_tick(c, t));
    COOP_LOAD(LOAD_MOVES, (coop_moves_tick(c, wall), coop_made_tick(c, wall), coop_glue_tick(c, wall)));
    COOP_LOAD(LOAD_DEVICES, coop_devices_tick(c, wall));
    COOP_LOAD(LOAD_TRIGGERS, coop_trg_tick());
    coop_trade_tick(c);
    coop_clock_tick(t);
    coop_keys_tick(c);
    if (coop_self() >= 0) coop_target_tick(link, coop_self());
    if (coop_world_role() != 1) coop_weather_tick(t);
    coop_test(c, t);
    coop_things_test(c, t);
    where(t);
}
void coop_tick(Cpu *c) {
    if (!coop_role()) return;
    uint64_t began = plat_now_ns();
    frame(c);
    coop_load_frame(plat_now_ns() - began);
}

static void start(void *arg) {
    (void)arg;
    while (coop_now() < 1) plat_sleep_ms(500);   // the settings are read, and a save runs
    const char *what = cfg_get("TOTK_COOP");
    int role = !what || !*what ? 0 : !strncmp(what, "host:", 5) ? 1 : !strncmp(what, "join:", 5) ? 2 : -1;
    if (!role) return;
    if (role < 0 || !RT_V143) { rt_log("coop: %s", RT_V143 ? "TOTK_COOP is host:<port> or join:<address>:<port>" : "it needs the game's version 1.4.3"); return; }
    coop_player_start();
    coop_progress_start(role == 1);
    coop_beaten_start();
    coop_session_start(role);
}
// Before the guest starts. Where online co-op is not offered its places in the game run the game's own code.
void coop_patches_start(void) {
    if (cfg_online() || cfg_get("TOTK_COOP")) return;
    static const char *const sets[] = {"coop", "coopdrop"};
    for (size_t i = 0; i < sizeof sets / sizeof *sets; i++) {
        int set = rt_patch_set(sets[i]);
        if (rt_patch_enabled(set)) rt_patch_disable(set);
    }
}

__attribute__((constructor)) static void coop_start(void) {
    if (!plat_thread_spawn(start, NULL, "coop start", 0)) rt_log("coop: no thread");
}
