// The state of the world around Link, read from the game's world manager (world_state.h).
//
// The world manager is the singleton world_env.c sets the time and the weather through. What is read here:
//   +0x98  the time manager; its +0x28 is the time of day in seconds since midnight (float)
//   +0xd0  the weather manager: rates at +0xf4 (sky), +0xf8 (Depths) and +0xfc (cave), a weather object for each layer
//          at +0x240 (sky), +0x248 (ground), +0x250 (Depths) and +0x258 (cave), the weather's type at the object's
//          +0x44. The game's own "is it raining" query (1.2.1 main+0x287D984, 1.4.3 main+0x232BE4) picks the layer in
//          the order used below.
// The read happens on the game's thread, once per pad read, and is copied out under a lock.
//
// Paused: a menu that stops the world stops the day's clock. The clock also stands still with the hour held
// (world_time) and in some events, so it alone proves nothing: the game counts as paused when the clock has not moved
// for PAUSE_MS and one of the game's menus has the focus or covers the screen. A conversation keeps the world moving
// and is no pause. With the hour held the focus alone decides.
#include "world_state.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "cpu.h"
#include "platform/platform.h"

#define PAUSE_MS 100

static struct {
    PlatMutex lock;
    WorldState s;
    unsigned polls;
    float day;          // the day's clock at the last poll
    uint64_t moved_ns;  // when it last moved
    int trace;          // TOTK_WORLD_STATE_LOG: a line per change
    char seen[96];      // the last screens logged
    int seen_w, seen_p, seen_c, seen_h;
    unsigned seen_o;
} S = {.lock = PLAT_MUTEX_INIT, .trace = -1, .seen_w = -2, .seen_p = -1, .seen_c = -1};

static uint64_t world_slot(void) { return rt_game_version == 121 ? 0x46CDF78 : rt_game_version == 143 ? 0x3A83968 : 0; }

static int valid(uint64_t p, uint64_t n) {
    return p >= 0x1000000 && p < 0x8000000000ull && !(p & 3) && mem_guest_readable(p, n);
}
static float rdf(uint64_t a) {
    float f;
    memcpy(&f, (const void *)(uintptr_t)a, 4);
    return isfinite(f) ? f : 0.0f;
}

static int weather_of(uint64_t w, float *cave) {
    *cave = 0.0f;
    if (!valid(w, 0x260)) return WS_WEATHER_UNKNOWN;
    float sky = rdf(w + 0xf4), deep = rdf(w + 0xf8), cv = rdf(w + 0xfc);
    *cave = cv < 0.0f ? 0.0f : cv > 1.0f ? 1.0f : cv;
    uint64_t o = LD64(w + (cv > 0.1f ? 0x258 : deep > 0.5f ? 0x250 : sky > 0.5f ? 0x240 : 0x248));
    if (!valid(o, 0x48)) return WS_WEATHER_UNKNOWN;
    int t = (int)LD32(o + 0x44);
    return t >= WS_CLEAR && t <= WS_SUPER_HEAVY_SNOW ? t : WS_WEATHER_UNKNOWN;
}

void world_state_poll(void) {
    uint64_t slot = world_slot();
    if (!slot) return;
    WorldState n = {.weather = WS_WEATHER_UNKNOWN};
    uint64_t now = plat_now_ns();
    float day = -1.0f;
    char scr[48] = "";
    unsigned open = 0;
    static const char *const cover[] = {"AppMenuBG_00", "AppMap_00", "LoadingFade_00", "EventFade_00"};
    uint64_t w = LD64(MOD_MAIN_BASE + slot);
    if (frame_step_world_us() >= 0 && valid(w, 0xd8) && frame_step_player_pos(n.player)) {
        uint64_t tm = LD64(w + 0x98);
        if (valid(tm, 0x2c)) day = rdf(tm + 0x28);
        n.ok = day >= 0.0f && day < 86400.0f;
        n.hour = day / 3600.0f;
        n.weather = weather_of(LD64(w + 0xd0), &n.cave);
    }
    int focus = 0;
    if (n.ok) {
        uint64_t node;
        focus = menu_ui_focus(scr, sizeof scr, &node) != 0;
        open = menu_ui_open_mask(cover, 4);
    }
    n.covered = (open & 5) != 0;   // the menus' background or a loading fade (the minimap is AppMap_00 as well)
    plat_mutex_lock(&S.lock);
    if (day != S.day) S.day = day, S.moved_ns = now;
    int still = now - S.moved_ns > PAUSE_MS * 1000000ull;
    n.paused = n.ok && still && (open & 1 || (focus && !menu_cursor_dialogue()));
    n.covered |= focus && !strncmp(scr, "Pouch", 5);   // 1.2.1 keeps the background closed over the inventory
    S.s = n;
    if (S.trace < 0) S.trace = rt_knob("WORLD_STATE_LOG", "0") != 0;
    if (S.trace && n.ok) {
        int c = (int)(n.cave * 10.0f + 0.5f);
        if (strcmp(scr, S.seen) || n.weather != S.seen_w || n.paused != S.seen_p || c != S.seen_c ||
            (int)n.hour != S.seen_h || open != S.seen_o) {
            strcpy(S.seen, scr), S.seen_w = n.weather, S.seen_p = n.paused, S.seen_c = c;
            S.seen_h = (int)n.hour, S.seen_o = open;
            uint64_t wm = LD64(w + 0xd0);
            rt_log("world state: %.2f h, weather %d (sky %.2f, Depths %.2f, cave %.2f), clock %s, focus '%s', covers %x, "
                   "dialogue %d%s, Link %.0f %.0f %.0f", (double)n.hour, n.weather, (double)rdf(wm + 0xf4),
                   (double)rdf(wm + 0xf8), (double)rdf(wm + 0xfc), still ? "still" : "runs", scr, open,
                   menu_cursor_dialogue(), n.paused ? ", paused" : "", (double)n.player[0], (double)n.player[1],
                   (double)n.player[2]);
        }
    }
    plat_mutex_unlock(&S.lock);
}

int world_state_get(WorldState *out) {
    plat_mutex_lock(&S.lock);
    *out = S.s;
    plat_mutex_unlock(&S.lock);
    return out->ok;
}
