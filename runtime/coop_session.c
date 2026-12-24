// The session. A hosting game runs the room itself (coop_relay.c) and is player 0; a joining game has one connection, to a hosting
// game or a server, and gets its number from there. Either way what this game has to say is collected by the parts of the co-op,
// put together here sixty times a second (own_lines) and sent; and what comes from the others is handed to the part it is for
// (coop_line, coop.c), on this thread. The lines: docs/online-protocol.md.
//
// One game leads the clock, the weather and the Blood Moons: the hosting one, or on a server the player the "c" line names.
#include "coop_session.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "coop_net.h"
#include "coop_outq.h"

#include "cfg.h"
#include "coop_actors.h"
#include "coop_breaks.h"
#include "coop_chat.h"
#include "coop_clock.h"
#include "coop_foes.h"
#include "coop_game.h"
#include "coop_link.h"
#include "coop_places.h"
#include "coop_player.h"
#include "coop_relay.h"
#include "coop_target.h"
#include "coop_travelers.h"
#include "coop_weather.h"
#include "host.h"
#include "mods.h"

enum { SEND_MS = 16, SILENT_MS = 15000, AGAIN_MS = 1000, GUESTS = COOP_MAX_PLAYERS - 1, LINES = 1 << 17 };

static int role;                               // coop_role
static volatile int listening;                 // hosting: the room is open
static volatile int joined, number = -1;       // joining: connected; the number it was given, -1 not yet
static volatile int leader = -1, count;        // the "c" line's: who leads, how many play
static volatile int trying;                    // no connection yet
static const char *volatile refused;           // for the menu: why the room does not want this game; it does not ask again

int coop_role(void) { return role; }
int coop_self(void) { return role == 1 ? 0 : role == 2 && joined ? number : -1; }
static int leads(void) { return role == 1 || (coop_self() > 0 && leader == number); }
int coop_world_role(void) { return leads() ? 1 : role == 2 && joined ? 2 : 0; }
const char *coop_join_error(void) { return refused; }
int coop_retrying(void) { return trying; }
int coop_net_state(int *players) {
    *players = 0;
    if (!role) return COOP_NET_NONE;
    if (role == 1) {
        if (!listening) return COOP_NET_CONNECTING;
        *players = relay_players();
        return COOP_NET_ONLINE;
    }
    if (refused || !joined) return COOP_NET_OFFLINE;
    if (number < 0) return COOP_NET_CONNECTING;
    *players = count;
    return COOP_NET_ONLINE;
}

// ---- the mods: a room takes only games with its own set

static uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
static const ModInfo *mod_in_use(int i) {
    const ModInfo *m = mods_at(i);
    return m && m->enabled && m->problem == MOD_OK ? m : NULL;
}
void coop_mods_hash_str(char out[16]) {   // of their names in order, but for texture packs, which only their own player sees; every version of the co-op has the same
    uint32_t h = 2166136261u;
    int any = 0;
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mod_in_use(i);
        if (!m || m->textures_only) continue;
        if (any++) h = mix(h, '|');
        for (const char *p = m->name; *p; p++) h = mix(h, (unsigned char)*p);
    }
    snprintf(out, 16, "%08x", any ? h : 0u);
}
uint32_t coop_patch_signature(void) {   // of what they change in the game; only told, not asked for
    uint32_t h = 2166136261u;
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mod_in_use(i);
        if (!m) continue;
        for (int k = 0; k < m->nplugins && k < 4; k++) h = mix(h, m->plugin_contents[k]);
        for (int k = 0; k < m->nsets && k < 16; k++) h = mix(h, m->sets[k]);
        for (int k = 0; k < m->ndata && k < 16; k++) h = mix(h, m->data[k]);
    }
    return h;
}

// ---- what this game says

static size_t own_lines(char *out, size_t cap, int id) {
    size_t n = coop_player_lines(out, cap, id);
    n += coop_places_say(out + n, cap - n, id);
    n += coop_foes_lines(out + n, cap - n);
    n += coop_thrown_lines(out + n, cap - n);
    n += coop_say_take(out + n, cap - n);
    n += coop_progress_lines(out + n, cap - n);
    return n + coop_chat_take(out + n, cap - n, id);
}
static size_t world_lines(char *out, size_t cap, int all) {   // the leading game's, once a second: what changed, or everything
    size_t n = coop_clock_say(out, cap);
    n += coop_weather_lines(out + n, cap - n, all);
    return n + coop_travelers_lines(out + n, cap - n, all);
}
static size_t told_once(char *out, size_t cap, int *beaten, int *broken, int ours) {   // what lasts, in as many parts as it takes; -1: all said
    size_t n = *beaten >= 0 ? coop_beaten_list(out, cap, beaten, ours) : 0;
    return n + (*broken >= 0 && *beaten < 0 ? coop_breaks_list(out + n, cap - n, broken, ours) : 0);
}

// ---- hosting

static volatile int newcomer[COOP_PLAYERS];

static void came(int id) {
    coop_link_start(id);
    __atomic_store_n(&newcomer[id], 1, __ATOMIC_RELEASE);
    coop_player_connected(), coop_progress_connected();
}
static void went(int id, int remaining) {
    coop_forget(id), coop_places_left(id);
    if (!remaining) coop_target_off();
}
static void guest_said(int id, char *line, size_t len) {
    (void)len;
    uint64_t since = plat_now_ms();
    if (*line == '=') coop_link_reply(id, line);
    else if (*line != 'C' && *line != 'K') coop_line(line);   // the clock and the weather are this game's
    coop_link_held(since);
}
static void room_log(const char *fmt, ...) {
    char s[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    rt_log("%s", s);
}
static void welcome(int id, char *buf, size_t cap) {
    int beaten = 0, broken = 0;
    relay_to(id, buf, coop_weather_lines(buf, cap, 1));
    while (beaten >= 0 || broken >= 0) relay_to(id, buf, told_once(buf, cap, &beaten, &broken, 0));
}
static void send_loop(void *arg) {
    (void)arg;
    static char buf[LINES];
    uint64_t second = 0;
    plat_thread_priority(PLAT_PRIO_ABOVE_NORMAL);
    for (;;) {
        uint64_t since = plat_now_ms();
        if (!relay_count()) { plat_sleep_ms(COOP_SEND_MS); continue; }
        for (int id = 1; id < COOP_PLAYERS; id++)
            if (relay_live(id) && __atomic_exchange_n(&newcomer[id], 0, __ATOMIC_ACQ_REL)) welcome(id, buf, sizeof buf - 1);
        if (since - second >= 1000) {
            second = since;
            coop_link_second();
            relay_broadcast(buf, world_lines(buf, sizeof buf - 1, 0), -1);
            for (int id = 1; id < COOP_PLAYERS; id++)
                if (relay_live(id)) relay_to(id, buf, (size_t)coop_link_probe(id, buf));
        }
        relay_say(buf, own_lines(buf, sizeof buf - 1, 0));
        coop_link_held(since);
        uint64_t took = plat_now_ms() - since;
        if (took < SEND_MS) plat_sleep_ms((uint32_t)(SEND_MS - took));
    }
}
static void host(int port, const char *own_mods) {
    const char *mods = cfg_get("TOTK_COOP_MODS_HASH"), *areas = cfg_get("TOTK_COOP_SOLO_FILE"), *local = cfg_get("TOTK_COOP_LOCAL_ONLY"),
               *password = cfg_get("TOTK_COOP_PASSWORD");
    if (!plat_thread_spawn(send_loop, NULL, "coop send", 0)) { rt_log("session: no thread to send from"); return; }
    if (!mods || !*mods) mods = own_mods;
    rt_log("session: hosting on port %d, up to %d guests, mods %s, %s password", port, GUESTS, mods, password && *password ? "with a" : "no");
    listening = 1;
    relay_run(&(RelayOptions){.hooks = {.log = room_log, .joined = came, .left = went, .line = guest_said}, .port = port,
                              .local_only = local && !strcmp(local, "1"), .first_id = 1, .players = GUESTS, .hosted = 1,
                              .most_damage = COOP_LIFE_MOST, .password = password, .mods = mods, .areas = areas && *areas ? areas : "coop-solo-areas.txt"});
    listening = 0;
    rt_log("session: cannot listen on port %d", port);
}

// ---- joined

static PlatMutex lock = PLAT_MUTEX_INIT;   // flow
static CoopFlow flow;
static struct { coop_sock fd; CoopOutq wait; char part[COOP_OUTQ_TAKE]; size_t at, n; } up;   // part: taken out of wait, being sent
static int whole_weather;   // it leads, and somebody came
static int beaten, broken;  // how much of what lasts this room was told (told_once)
static uint64_t second;     // when the last whole second of saying was

int coop_session_flow(CoopFlow *out) {
    if (!joined) return 0;
    plat_mutex_lock(&lock);
    *out = flow;
    plat_mutex_unlock(&lock);
    return 1;
}
static int queue(const char *s, size_t n) {
    if (!n || coop_outq_put(&up.wait, s, n)) return 1;
    rt_log("session: %zu KB wait for this slow connection; joining again to catch up", coop_outq_waiting(&up.wait) / 1024);
    return 0;
}
static int push(void) {   // as much as the connection takes now
    size_t sent = 0;
    int ok;
    do {
        if (up.at == up.n) up.at = 0, up.n = coop_outq_take(&up.wait, up.part);
        size_t was = up.at;
        ok = coop_send_some(up.fd, up.part, up.n, &up.at);
        sent += up.at - was;
    } while (ok && up.n && up.at == up.n);
    plat_mutex_lock(&lock);
    flow.sent += sent, flow.waiting = (unsigned)(coop_outq_waiting(&up.wait) + up.n - up.at);
    flow.replaced = up.wait.replaced, flow.voice = up.wait.voice;
    plat_mutex_unlock(&lock);
    return ok;
}

static void turn_away(const char *why, const char *more) {
    rt_log("session: not joined: %s%s", why, more);
    refused = why;
}
#define VERSIONS "Co-op versions differ. Update the game and server to matching builds."
static void room_said(const char *line) {   // I, X, c and the world
    int id = -1, v = -1, moons, rests, players;
    unsigned world;
    char more[80] = "";
    if (*line == 'I') {
        sscanf(line, "I %d %*s v%d", &id, &v);
        if (v != COOP_PROTO) {
            snprintf(more, sizeof more, " (the room %d, this game %d)", v, COOP_PROTO);
            turn_away(VERSIONS, more);
        } else if (id > 0 && id < COOP_PLAYERS) {
            rt_log("session: this game is player %d", id);
            number = id;
            coop_player_connected();
        }
    } else if (*line == 'X') {
        snprintf(more, sizeof more, " (%.70s)", line + 1);
        if (!strncmp(line, "X version", 9)) turn_away(VERSIONS, more);
        else if (!strncmp(line, "X password", 10)) turn_away("Room password rejected. Check the password and restart.", "");
        else if (!strncmp(line, "X mods", 6)) turn_away("Mods differ. Match the host's enabled mods and load order, then restart.", more);
        else rt_log("session: the room is full");
    } else if (*line == '~') {
        if (sscanf(line, COOP_WORLD_LINE "%x", &world) == 1) coop_rewards_world(world);
    } else if (sscanf(line, "c %d %d %d %d", &id, &moons, &rests, &players) == 4) {
        int was = leader;
        count = players, leader = id;
        int now = leads();
        whole_weather |= now;   // said whenever somebody comes or goes
        if (id == was) return;
        if (now) coop_clock_lead(moons, rests);
        else coop_clock_follow();
        coop_weather_role(now);
        rt_log("session: %s leads the clock and the weather (player %d)", now ? "this game" : "another game", id);
    }
}
static void take(char *line) {
    char c = *line;
    if (c == 'I' || c == 'X' || c == 'c' || c == '~') room_said(line);
    else if ((c == 'P' || c == 'W') && atoi(line + 1) == number) return;   // its own from before it had this number
    else if (c == 'K' && leads()) return;
    else coop_line(line);
}

static int say(uint64_t now) {   // 0: the connection will not do any more
    static char buf[LINES];
    if (number > 0) {
        size_t n = told_once(buf, sizeof buf / 2, &beaten, &broken, 1);
        n += own_lines(buf + n, sizeof buf - 1 - n, number);
        if (!queue(buf, n)) return 0;
        int all = whole_weather, due = now - second >= 1000;
        whole_weather = 0;
        if (leads() && (due || all) && !queue(buf, world_lines(buf, sizeof buf - 1, all))) return 0;
        if (due) {
            second = now;
            if (!queue(buf, (size_t)coop_link_probe(0, buf))) return 0;
            CoopTcp tcp = {0};
            coop_tcp_info(up.fd, &tcp);
            plat_mutex_lock(&lock);
            flow.tcp = tcp;
            plat_mutex_unlock(&lock);
            coop_link_second();
        }
    }
    int ok = push();
    coop_link_held(now);
    return ok;
}
static int hear(char *buf, size_t cap, size_t *have) {
    coop_ssize got = coop_recv(up.fd, buf + *have, cap - 1 - *have);
    if (got <= 0) return got < 0 && coop_would_block() ? 1 : 0;
    plat_mutex_lock(&lock);
    flow.received += (uint64_t)got;
    plat_mutex_unlock(&lock);
    buf[*have += (size_t)got] = 0;
    char probe[COOP_PROBES][16];
    int n = coop_take_probes(buf, have, probe), back = 0;   // before the lines that may wait for the game
    for (int i = 0; i < n; i++) {
        if (*probe[i] == '=') { coop_link_reply(0, probe[i]); continue; }
        *probe[i] = '=', probe[i][9] = '\n', back = 1;
        if (!queue(probe[i], 10)) return 0;
    }
    if (back && !push()) return 0;
    uint64_t since = plat_now_ms();
    char *s = buf, *end;
    for (; !refused && (end = strchr(s, '\n')); s = end + 1) *end = 0, take(s);
    coop_link_held(since);
    *have = (size_t)(buf + *have - s);
    memmove(buf, s, *have);
    if (*have == cap - 1) *have = 0;   // no line is that long
    return !refused;
}
static void talk(void) {   // until the connection ends
    static char buf[1 << 16];
    size_t have = 0;
    uint64_t next = 0, heard = plat_now_ms();
    for (;;) {
        uint64_t now = plat_now_ms();
        if (now - heard > SILENT_MS) return;
        if (now >= next) {
            if (!say(now)) return;
            next = now + SEND_MS;
            now = plat_now_ms();
        }
        // It reads after every sending, also when that took longer than until the next: a slow game would else never hear anything.
        int ready = coop_poll_rw(up.fd, up.at < up.n, now < next ? (int)(next - now) : 0);
        if ((ready & 2) && !push()) return;
        if (!(ready & 1)) continue;
        if (!hear(buf, sizeof buf, &have)) return;
        heard = plat_now_ms();
    }
}
static int introduce(const char *mods) {
    char line[96];
    size_t n = (size_t)snprintf(line, sizeof line, COOP_PROTO_LINE "%d m=%s p=%016llx\n", COOP_PROTO, mods, (unsigned long long)coop_password_hash(cfg_get("TOTK_COOP_PASSWORD")));
    return queue(line, n);
}
static void left(void) {
    int led = leads();
    joined = 0, number = leader = -1, count = 0;
    coop_chat_reset();
    coop_clock_follow();
    if (led) coop_weather_role(0);
    coop_weather_left(), coop_foes_left(), coop_target_off();
}
static void join(const char *address, const char *mods) {
    char where[128];
    int hopeless;
    snprintf(where, sizeof where, "%s", address);
    char *port = strrchr(where, ':');
    if (!port) { rt_log("session: TOTK_COOP=join:<address>:<port>"); return; }
    *port++ = 0;
    while (!refused) {
        trying = 1;
        up.fd = coop_connect_tcp(where, atoi(port), &hopeless);
        if (hopeless) { trying = 0, rt_log("session: no such address: %s", where); return; }
        if (!coop_sock_ok(up.fd)) { plat_sleep_ms(AGAIN_MS); continue; }
        rt_log("session: connected to %s:%s, mods %s", where, port, mods);
        coop_sockopt_int(up.fd, IPPROTO_TCP, TCP_NODELAY, 1);
        coop_sock_session(up.fd);
        plat_mutex_lock(&lock);
        flow = (CoopFlow){0};
        plat_mutex_unlock(&lock);
        up.at = up.n = 0, second = 0, beaten = broken = 0;
        if (!coop_outq_init(&up.wait) || !introduce(mods)) { rt_log("session: no memory for the connection"); coop_sock_close(up.fd); return; }
        coop_link_start(0);
        coop_player_connected(), coop_progress_connected();
        joined = 1, trying = 0;
        talk();
        left();
        coop_sock_close(up.fd);
        if (!refused) rt_log("session: the connection is lost; trying again"), plat_sleep_ms(AGAIN_MS);
    }
}

static void run(void *arg) {
    (void)arg;
    const char *what = cfg_get("TOTK_COOP");
    char mods[16];
    while (coop_now() < 5) plat_sleep_ms(500);   // first a world to talk about
    coop_mods_hash_str(mods);
    plat_thread_priority(PLAT_PRIO_ABOVE_NORMAL);
    if (!coop_net_init()) rt_log("session: no network");
    else if (role == 1) host(atoi(what + 5), mods);
    else join(what + 5, mods);
}
void coop_session_start(int as) {
    role = as;
    if (!plat_thread_spawn(run, NULL, "coop net", 0)) rt_log("session: no thread for the connection");
}
