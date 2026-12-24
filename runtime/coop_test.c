// Test switches, each once at a time in the world, in seconds:
//   TOTK_COOP_TP=<x>,<y>,<z>@<s>[~<hold s>]        puts Link there, and holds him while the ground loads
//   TOTK_COOP_FACE=<metres>@<s>[/<side>][,..]      puts Link that far in front of the first other player, for a duel; and so far
//                                                  to the left, where an archer's camera looks over his shoulder
//   TOTK_COOP_EVENT=<event>@<s>                    starts that event here, for a minute's worth of tries
//   TOTK_COOP_WEATHER=<0-8>@<s>                    the leading game's weather where Link is; s@<s>: a sun shower
//   TOTK_COOP_SPAWN=<actor>@<s>[~<metres>]         makes one ahead of Link; @g<s>: so long after the first other player was seen;
//                                                  ~p<metres>: that far east of that player. TOTK_COOP_SPAWN2: another
//   TOTK_COOP_DELETE=<actor>@<s>                   takes the nearest of that name away
//   TOTK_COOP_GHOST=<metres>@<s>[^<metres up>]     enemies take that place ahead of Link for another player's (coop_target.c)
//   TOTK_COOP_GIVE=<item>[*<n>]@<s>                puts one into the pouch, as shared progress does, or n, a second apart, while
//                                                  there is room; chest:<n>: opens the n-th chest with a Sage's Will
//                                                  (coop_lists.h) in the save
//   TOTK_COOP_VISIT=<ask|yes|no>@<s>[,..]          asks the first other player for a visit, or answers whoever asks
//   TOTK_COOP_QUEST=<quest, 8 hex digits>@<s>     finishes that quest as the world's logic does (shared progress and its rewards)
//   TOTK_COOP_KILL_SELF=@<s>[,<s>..]               strikes Link by the game's own damage, until he falls
//   TOTK_COOP_EMOTE_TEST=<1-5>@<s>, TOTK_COOP_TRADE_TEST=<offer|accept|confirm|decline>@<s>[,..]
//   TOTK_COOP_CHAT_TEST=<open|local|private|team|quick|text>@<s>[,..]   presses that chat key, or sends the text to whoever is spoken to
//   TOTK_COOP_LINKS_TEST=<microseconds>            holds the way from references to actors open that long every frame (coop_actors.c)
//   TOTK_COOP_TEXT_LOG=<flag>                      logs a text of the game's saved state whenever it changes
//   TOTK_COOP_HANDS_LOG=1                          logs what Link holds, and how, whenever it changes
//   TOTK_FLAGS (game_flags.c), TOTK_FLAG_SET_AT=<s> after the save was read, 20 without it
#include "coop_test.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_actors.h"
#include "coop_chat.h"
#include "coop_death.h"
#include "coop_foes.h"
#include "coop_game.h"
#include "coop_made.h"
#include "coop_moves.h"
#include "coop_places.h"
#include "coop_rewards.h"
#include "coop_player.h"
#include "coop_strike.h"
#include "coop_target.h"
#include "coop_weather.h"
#include "game_flags.h"
#include "host.h"
#include "platform/platform.h"

#define REQUEST_EVENT 0x7002b231ccull   // (Link's part for events, {name, 0, 0})
enum { EVENT_PART = 0x90, EVENT_TRIES = 60, STRIKES = 3 };

// "<what>@<when>.."; the part before the @ into what, NULL when it is not set.
static const char *when(const char *name, char *what, size_t cap) {
    const char *s = cfg_get(name), *at = s ? strchr(s, '@') : NULL;
    if (!at) return NULL;
    if (what) snprintf(what, cap, "%.*s", (int)(at - s), s);
    return at + 1;
}
static int due(double *at, double t) { return *at > 0 && t >= *at ? (*at = 0, 1) : 0; }
static int ahead(float out[3], float metres) {
    float at[3], yaw;
    if (!game_player_pose(at, &yaw)) return 0;
    out[0] = at[0] + metres * sinf(yaw), out[1] = at[1], out[2] = at[2] + metres * cosf(yaw);
    return 1;
}
static int friend_at(float out[3]) {
    CoopTag tag[COOP_PLAYERS];
    if (!coop_player_tags(tag, COOP_PLAYERS)) return 0;
    memcpy(out, tag[0].feet, 12);
    return 1;
}

static void place(double t) {
    static float to[3];
    static double at = -1, hold;
    if (at < 0) {
        char s[64];
        const char *w = when("TOTK_COOP_TP", s, sizeof s), *h = w ? strchr(w, '~') : NULL;
        at = w && sscanf(s, "%f,%f,%f", &to[0], &to[1], &to[2]) == 3 ? atof(w) : 0, hold = h ? atof(h + 1) : 1;
    }
    if (due(&at, t)) coop_teleport_to(to, hold);
}
static void face(double t) {
    static const char *next;
    static int begun;
    CoopTag tag[COOP_PLAYERS];
    char name[COOP_NAME], anim[64];
    float at[3], q[4], frame, far, side = 0;
    double when_s;
    if (!begun++) next = cfg_get("TOTK_COOP_FACE");
    if (!next || sscanf(next, "%f@%lf/%f", &far, &when_s, &side) < 2 || t < when_s) return;
    next = strchr(next, ','), next += next != NULL;
    int ok = coop_player_tags(tag, COOP_PLAYERS) && coop_player_peer(tag[0].id, name, at, q, anim, &frame);
    float x = ok ? 2 * (q[0] * q[2] + q[3] * q[1]) : 0, z = ok ? 1 - 2 * (q[0] * q[0] + q[1] * q[1]) : 0;
    if (ok) coop_teleport_to((float[3]){at[0] + far * x + side * z, at[1] + 0.1f, at[2] + far * z - side * x}, 0.3);
    rt_log("test: %.1f m in front of player %d: %s", far, ok ? tag[0].id : -1, ok ? "put there" : "nobody");
}
static void event(Cpu *c, double t) {
    static struct { char name[96]; uint64_t request[3]; } e;   // the game reads it after this call too
    static double at = -1;
    static int tries;
    if (at < 0) {
        const char *w = when("TOTK_COOP_EVENT", e.name, sizeof e.name);
        at = w ? atof(w) : 0;
    }
    uint64_t part = coop_actor_part(game_player_actor(), EVENT_PART);
    if (!part || !due(&at, t)) return;
    e.request[0] = (uint64_t)(uintptr_t)e.name;
    int ok = rt_call(c, REQUEST_EVENT, 2, part, (uint64_t)(uintptr_t)e.request) & 1;
    rt_log("test: event %s: %s", e.name, ok ? "accepted" : "refused");
    if (!ok && ++tries < EVENT_TRIES) at = t + 1;
}
static void weather(double t) {
    static double at = -1;
    static char what[8];
    if (at < 0) {
        const char *w = when("TOTK_COOP_WEATHER", what, sizeof what);
        at = w ? atof(w) : 0;
    }
    if (coop_world_role() == 1 && due(&at, t)) coop_weather_test(*what == 's' ? -1 : atoi(what));
}
static void make(Cpu *c, double t) {
    static struct { char name[64]; double at; float metres; int after, beside; } s[2];
    static int read;
    static double first = -1;
    float p[3];
    for (int i = 0; !read && i < 2; i++) {
        const char *w = when(i ? "TOTK_COOP_SPAWN2" : "TOTK_COOP_SPAWN", s[i].name, sizeof s[i].name), *m = w ? strchr(w, '~') : NULL;
        if (!w) continue;
        s[i].after = *w == 'g', s[i].at = atof(w + s[i].after), s[i].beside = m && m[1] == 'p', s[i].metres = m ? (float)atof(m + 1 + s[i].beside) : 3;
    }
    read = 1;
    if (first < 0 && (s[0].after || s[1].after) && friend_at(p)) first = t;
    for (int i = 0; i < 2; i++) {
        double at = s[i].after ? (first < 0 ? 1e30 : first + s[i].at) : s[i].at;
        if (!s[i].name[0] || t < at) continue;
        if (s[i].beside ? !friend_at(p) : !ahead(p, s[i].metres)) continue;
        if (s[i].beside) p[0] += s[i].metres;
        rt_log("test: %s asked for at %.1f %.1f %.1f", s[i].name, p[0], p[1], p[2]);
        coop_thing_make(c, s[i].name, &(CoopSpot){{p[0], p[1] + 0.5f, p[2]}, {0, 0, 0, 1}});
        s[i].name[0] = 0;
    }
}
static void take_away(Cpu *c, double t) {
    static char name[64];
    static double at = -1;
    if (at < 0) {
        const char *w = when("TOTK_COOP_DELETE", name, sizeof name);
        at = w ? atof(w) : 0;
    }
    if (due(&at, t)) rt_log("test: %s: %s", name, coop_thing_remove(c, coop_actor_near(name, 1, 1e6f)) ? "taken away" : "none here");
}
static void ghost(double t) {
    static double at = -1;
    static float metres, up;
    float p[3];
    if (at < 0) {
        char s[16];
        const char *w = when("TOTK_COOP_GHOST", s, sizeof s), *u = w ? strchr(w, '^') : NULL;
        at = w ? atof(w) : 0, metres = w ? (float)atof(s) : 0, up = u ? (float)atof(u + 1) : 0;
    }
    if (!at || t < at || !ahead(p, metres)) return;
    at = 0, p[1] += up;
    coop_target_test(p);
    rt_log("test: a player who is not there at %.1f %.1f %.1f", p[0], p[1], p[2]);
}
// A blow at full health leaves him a quarter: the game's own mercy. So it strikes again, until he is dead or down.
static void kill_self(double t) {
    static const char *next;
    static double at = -1;
    static int strikes;
    static unsigned before;
    if (at < 0) next = when("TOTK_COOP_KILL_SELF", NULL, 0), at = next ? atof(next) : 0;
    if (!at || t < at) return;
    int life = 0, most = 0, fell = strikes && (coop_deaths() != before || coop_down_token());
    float from[3];
    if (!strikes) before = coop_deaths();
    if (!fell && strikes < STRIKES && ahead(from, 1.5f) && game_player_life(&life, &most) && coop_strike(from, 4 * (most > life ? most : life))) {
        strikes++, at = t + 1.5;
        return;
    }
    rt_log("test: Link was struck %d times and %s", strikes, fell ? "fell" : "stands");
    next = strchr(next, ','), next += next != NULL, strikes = 0;
    if (next && *next == '@') next++;
    at = next ? atof(next) : 0;
}
static void trade(const char *what) {
    CoopTradeView v[TRADE_MAX];
    int n = coop_trade_views(v, TRADE_MAX), ok = 0, have = 0;
    char item[64] = "";
    if (!strncmp(what, "offer", 5)) ok = coop_trade_materials(0, item, &have) && have > 0 && coop_trade_offer(1, item, 1);
    for (int i = 0; i < n && !ok; i++) {
        if (v[i].state == TRADE_IN_OFFERED && *what == 'a') ok = coop_trade_action(v[i].txid, 'A');
        else if (v[i].state == TRADE_IN_OFFERED && *what == 'd') ok = coop_trade_action(v[i].txid, 'D');
        else if (v[i].state == TRADE_OUT_ACCEPTED && *what == 'c') ok = coop_trade_action(v[i].txid, 'C');
    }
    rt_log("test: trade %.8s %s: %s", what, item, ok ? "done" : "nothing to do");
}
static void social(double t) {
    static double emote_at = -1;
    static char emote[8];
    static const char *act;
    if (emote_at < 0) {
        const char *w = when("TOTK_COOP_EMOTE_TEST", emote, sizeof emote);
        emote_at = w ? atof(w) : 0, act = cfg_get("TOTK_COOP_TRADE_TEST");
    }
    if (due(&emote_at, t)) rt_log("test: emote %s: %s", emote, coop_emote_request(atoi(emote)) ? "asked for" : "no such");
    const char *at = act && *act ? strchr(act, '@') : NULL;
    if (!at || t < atof(at + 1)) return;
    trade(act);
    act = strchr(at, ','), act += act != NULL;
}
static void give(Cpu *c, double t) {
    static double at = -1;
    static char item[64];
    static int more;
    if (at < 0) {
        const char *w = when("TOTK_COOP_GIVE", item, sizeof item);
        at = w ? atof(w) : 0;
        char *n = strchr(item, '*');
        if (n) *n = 0, more = atoi(n + 1) - 1;
    }
    double now = at;
    if (!due(&at, t)) return;
    if (!strncmp(item, "chest:", 6)) { coop_progress_open_will(c, atoi(item + 6)); return; }
    int room = coop_rewards_pouch_room(c, item, 1);
    rt_log("test: %s: %s, %d to go", item, room ? "given" : "no room in the pouch", more);
    if (room) coop_progress_give(c, item, 1);
    if (room && more-- > 0) at = now + 1;
}
static void visiting(double t) {
    static const char *next;
    static double at = -1;
    char what[8];
    CoopTag tag[COOP_PLAYERS];
    if (at < 0) next = cfg_get("TOTK_COOP_VISIT"), at = 0;
    const char *w = next && *next ? strchr(next, '@') : NULL;
    if (!w || t < atof(w + 1)) return;
    snprintf(what, sizeof what, "%.*s", (int)(w - next), next);
    int id = -1, ok = 0;
    if (*what == 'a') id = coop_player_tags(tag, COOP_PLAYERS) ? tag[0].id : -1, ok = coop_request(id, 'R');
    else for (int i = 0; i < COOP_PLAYERS && !ok; i++) if (coop_requested(i)) id = i, ok = coop_request(i, *what == 'y' ? 'A' : 'D');
    rt_log("test: visit %s, player %d: %s", what, id, ok ? "done" : "nothing to do");
    next = strchr(w, ','), next += next != NULL;
}
static void chat(double t) {
    static const char *const kKey[CHAT_KEYS] = {"open", "local", "private", "team", "quick"};
    static const char *next;
    static int begun;
    char what[64];
    if (!begun++) next = cfg_get("TOTK_COOP_CHAT_TEST");
    const char *w = next && *next ? strchr(next, '@') : NULL;
    if (!w || t < atof(w + 1)) return;
    snprintf(what, sizeof what, "%.*s", (int)(w - next), next);
    int key = 0;
    while (key < CHAT_KEYS && strcmp(what, kKey[key])) key++;
    if (key < CHAT_KEYS) coop_chat_press(key);
    else coop_chat_send(what);
    rt_log("test: chat %s", what);
    next = strchr(w, ','), next += next != NULL;
}
static void quest(Cpu *c, double t) {
    static double at = -1;
    static char hash[16];
    if (at < 0) {
        const char *w = when("TOTK_COOP_QUEST", hash, sizeof hash);
        at = w ? atof(w) : 0;
    }
    if (due(&at, t)) coop_progress_finish(c, (uint32_t)strtoul(hash, NULL, 16));
}
static void flags(double t) {
    static double at = -1;
    if (at < 0 && coop_save_known()) {
        const char *s = cfg_get("TOTK_FLAG_SET_AT");
        at = t + (s && *s ? atof(s) : 20) + 1e-6;
    }
    if (due(&at, t)) game_flags_test();
}

static void links(double t) {
    static int us = -1, frames, open_n;
    if (us < 0) us = cfg_get("TOTK_COOP_LINKS_TEST") ? atoi(cfg_get("TOTK_COOP_LINKS_TEST")) : 0;
    if (!us || t < 5) return;
    int open = coop_links_open();
    uint64_t until = plat_now_ns() + (uint64_t)us * 1000;
    while (open && plat_now_ns() < until) plat_pause();
    coop_links_close(open);
    open_n += open;
    if (!(++frames % 300)) rt_log("test: links open in %d of %d frames", open_n, frames);
}
static void text_logged(double t) {
    static const char *flag;
    static int read;
    static char was[64];
    char now[64] = "";
    if (!read++) flag = cfg_get("TOTK_COOP_TEXT_LOG");
    if (!flag || !*flag || !game_str64_get(game_flag_hash(flag), now) || !strcmp(now, was)) return;
    rt_log("test: %s is '%s' at %.2f", flag, now, t);
    memcpy(was, now, sizeof was);
}

typedef struct { float me[3], far; uint64_t actor; } Stone;
static int stone(uint64_t actor, const char *name, void *ctx) {
    Stone *s = ctx;
    float p[3];
    if (strncmp(name, "Obj_LiftRock", 12) || !coop_actor_place(actor, p)) return 0;
    float d = hypotf(hypotf(p[0] - s->me[0], p[1] - s->me[1]), p[2] - s->me[2]);
    if (d < s->far) s->far = d, s->actor = actor;
    return 0;
}
static void stone_logged(uint64_t box, double t) {   // the nearest stone to lift, whenever something about it changes
    static uint64_t was[4];
    static char anim_was[64];
    Stone s = {.far = 4};
    char layer[3][64] = {""};
    float p[3] = {0}, b[3] = {0};
    if (!coop_actor_place(game_player_actor(), s.me)) return;
    coop_actor_each(stone, &s);
    if (!s.actor || !coop_actor_place(s.actor, p) || !coop_actor_place(box, b)) return;
    uint64_t body = coop_body(s.actor), grip = coop_actor_part(s.actor, COOP_PART_GRIP), boxed = coop_body(box);
    uint64_t is[4] = {coop_get64(body + 0x68), grip ? coop_get64(grip + 0x20) : 0, boxed ? coop_get64(boxed + 0x68) : 0, (uint64_t)coop_thing_state(s.actor)};
    game_player_anim_layers(layer, 3);
    if (!memcmp(is, was, sizeof is) && !strcmp(layer[0], anim_was)) return;
    memcpy(was, is, sizeof was), memcpy(anim_was, layer[0], sizeof anim_was);
    rt_log("test: stone at %.2f: body %016llx grip %016llx box %016llx, box off by %.2f %.2f %.2f, stone from Link %.2f %.2f %.2f, he does %s %s %s, theirs %d", t, (unsigned long long)is[0], (unsigned long long)is[1],
           (unsigned long long)is[2], b[0] - p[0], b[1] - p[1], b[2] - p[2], p[0] - s.me[0], p[1] - s.me[1], p[2] - s.me[2], layer[0], layer[1], layer[2], coop_moves_theirs(coop_key(s.actor)));
}
static void hands_logged(double t) {
    static int on = -1, had;
    static uint64_t was[16];
    uint64_t has[16];
    if (on < 0) on = cfg_get("TOTK_COOP_HANDS_LOG") != NULL;
    int n = on ? coop_hands_of(game_player_actor(), has, 16) : 0;
    for (int i = 0; i < n; i++) {
        char box[48];
        if (coop_actor_name(has[i], box) && !strcmp(box, "CarryBox")) stone_logged(has[i], t);
    }
    static int inner_was;
    int inner = 0;
    for (int i = 0; i < n; i++) { uint64_t in[4]; inner = inner * 5 + coop_hands_of(has[i], in, 4); }
    if (!on || (n == had && inner == inner_was && !memcmp(has, was, (size_t)n * sizeof *has))) return;
    inner_was = inner;
    rt_log("test: Link holds %d things at %.2f", n, t);
    for (int i = 0; i < n; i++) {
        char name[48] = "?";
        uint64_t body = coop_body(has[i]);
        coop_actor_name(has[i], name);
        rt_log("test:   %s, key %016llx, steered %d, held %d", name, (unsigned long long)coop_key(has[i]), body ? coop_body_steered(body) : -1, coop_thing_held(has[i]));
        uint64_t in[4];
        for (int k = 0, m = coop_hands_of(has[i], in, 4); k < m; k++)
            if (coop_actor_name(in[k], name)) rt_log("test:     which holds %s, key %016llx", name, (unsigned long long)coop_key(in[k]));
    }
    memcpy(was, has, sizeof was), had = n;
}

void coop_test(Cpu *c, double t) {
    hands_logged(t);
    text_logged(t);
    links(t);
    place(t), face(t), event(c, t), weather(t), make(c, t), take_away(c, t), ghost(t), kill_self(t), social(t), chat(t), visiting(t), give(c, t), quest(c, t), flags(t);
}
