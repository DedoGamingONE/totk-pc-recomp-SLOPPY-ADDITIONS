// One weather for the whole session, on 1.4.3.
//
// The game keeps 52 climates (regions). Each has a forecast, three days of six 4-hour blocks, which every game rolls from its
// own random numbers. What the sky shows is decided from it once a frame per area by main+0x22fed8: the block's forecast,
// then the locks of time and place, the sun shower (an hourly 5 % lottery, again each game's own) and the Blood Moon's clear
// sky. Two games agree only if they share both, so the reference sends
//   K <climate> <hex>   that climate's three days as they lie in memory, when they change
//   K w <hex>           what every climate shows now (one signed byte each, -1: not known)
//   K e <hex>           the World menu's time and weather settings (world_env.c)
// and a follower writes the first into its own climates and answers the game's question with the second. The menu's forecast
// comes from the first, the sky from the second. The last two are sent on change and every REPEAT seconds, as a player
// whose game was not in the world yet has not used them.
//
// Memory: [[main+0x395dc20]] + 0xd0 -> the weather object; there +0x1f4 the climate Link is in, +0x220 -> the climates, each
// 0x178 bytes: +8 its own number, +0xc three days of 0x78 bytes (six ints of weather, then 24 random floats). The byte at
// climates + 0x4c6c is the sun shower. An area's sky object: +0x1c its climate, +0x2c the weather it comes from, +0x30 the
// weather it goes to, +0x34 how far (0..1).
#include "coop_weather.h"

#include <stdio.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "world_env.h"

int coop_world_role(void);   // coop.c: 1 the reference, 2 a follower, 0 neither

enum { CLIMATES = 52, DAYS = 3, BLOCKS = 6, WEATHERS = 16, SHOWN_MAX = 10, REPEAT = 5, SKIES = 8 };
typedef struct { int32_t weather[BLOCKS]; float roll[24]; } Day;
typedef struct { uint64_t params; int32_t number; Day day[DAYS]; int32_t rest; } Climate;
_Static_assert(sizeof(Climate) == 0x178 && offsetof(Climate, day) == 0xc, "the game's climate");
typedef struct { Day day[DAYS]; } Forecast;
typedef struct { int32_t from, to; float done; } Sky;
#define SUN_SHOWER 0x4c6c
#define SKY_CLIMATE 0x1c
#define SKY_STATE 0x2c

static PlatMutex lock = PLAT_MUTEX_INIT;   // everything below but `skies`
static struct {
    Forecast sent[CLIMATES], theirs[CLIMATES];
    uint8_t was_sent[CLIMATES], has_theirs[CLIMATES];
    int8_t mine[CLIMATES], shown[CLIMATES];   // what every climate shows: here, and at the reference
    int has_mine, has_shown;
    int8_t mine_sent[CLIMATES];
    int env_sent;
    uint64_t repeat_at;
    unsigned session;   // one more each time a reference is first heard: skies then change at once, without the blend
} W = {.env_sent = -1};
static struct { uint64_t at; unsigned session; } skies[SKIES];   // the skies already put right in a session (game thread)

static int get(uint64_t a, void *out, size_t n) { return a >= 0x10000 && plat_mem_read(a, out, n); }

static void put(uint64_t a, const void *v, size_t n) {
    mem_thaw(a, n);
    memcpy((void *)(uintptr_t)a, v, n);
}

// The climates' address, 0 outside the world; copies all of them when asked.
static uint64_t climates(Climate *copy, int *links) {
    uint64_t p = 0, at = 0;
    if (!get(0x7000000000ull + 0x395dc20, &p, 8) || !get(p, &p, 8) || !get(p + 0xd0, &p, 8) || !get(p + 0x220, &at, 8)) return 0;
    if (links && !get(p + 0x1f4, links, 4)) return 0;
    return !copy || get(at, copy, CLIMATES * sizeof *copy) ? at : 0;
}

static int forecast_ok(const Day *day) {
    for (int i = 0; i < DAYS * BLOCKS; i++)
        if ((uint32_t)day[i / BLOCKS].weather[i % BLOCKS] >= WEATHERS) return 0;
    return 1;
}

// ---- lines
static size_t put_hex(char *out, const void *data, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint8_t b = ((const uint8_t *)data)[i];
        out[2 * i] = "0123456789abcdef"[b >> 4], out[2 * i + 1] = "0123456789abcdef"[b & 15];
    }
    return 2 * n;
}

static int digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static int get_hex(const char *s, void *data, size_t n) {   // stops at the line's end
    for (size_t i = 0; i < n; i++, s += 2) {
        int hi = digit(s[0]), lo = hi < 0 ? -1 : digit(s[1]);
        if (lo < 0) return 0;
        ((uint8_t *)data)[i] = (uint8_t)(hi << 4 | lo);
    }
    return 1;
}

size_t coop_weather_lines(char *out, size_t cap, int all) {
    static Climate now[CLIMATES];   // the network thread's
    int in_world = climates(now, NULL) != 0, env = world_env_settings();
    uint64_t ms = plat_now_ms();
    size_t n = 0;
    plat_mutex_lock(&lock);
    int again = all || ms >= W.repeat_at;
    if (again && !all) W.repeat_at = ms + REPEAT * 1000;
    if ((again || env != W.env_sent) && cap > 16) {
        n += (size_t)snprintf(out, cap, "K e %03x\n", (unsigned)env);
        if (!all) W.env_sent = env;
    }
    if (W.has_mine && (again || memcmp(W.mine, W.mine_sent, sizeof W.mine)) && n + 2 * CLIMATES + 5 < cap) {
        memcpy(out + n, "K w ", 4), n += 4;
        n += put_hex(out + n, W.mine, CLIMATES);
        out[n++] = '\n';
        if (!all) memcpy(W.mine_sent, W.mine, sizeof W.mine);
    }
    for (int i = 0; in_world && i < CLIMATES; i++) {
        const Climate *c = &now[i];
        if (c->number != i || !forecast_ok(c->day)) continue;
        if (!all && W.was_sent[i] && !memcmp(c->day, &W.sent[i], sizeof c->day)) continue;
        if (n + 2 * sizeof c->day + 16 > cap) break;   // the rest in a second
        n += (size_t)snprintf(out + n, cap - n, "K %d ", i);
        n += put_hex(out + n, c->day, sizeof c->day);
        out[n++] = '\n';
        // A joining player's lines go to that player alone: the others still need this change.
        if (!all) memcpy(&W.sent[i], c->day, sizeof c->day), W.was_sent[i] = 1;
    }
    plat_mutex_unlock(&lock);
    return n;
}

void coop_weather_line(const char *line) {
    if (strncmp(line, "K ", 2)) return;
    if (!strncmp(line, "K e ", 4)) {   // a digit pair of the Blood Moon's percent (and the clock's hold bit), one of the weather
        uint8_t two;
        int w = strlen(line) == 7 && get_hex(line + 4, &two, 1) ? digit(line[6]) : -1;
        if (w >= 0 && w <= 9 && (two & 0x7f) <= 100) world_env_follow(two << 4 | w);
        return;
    }
    if (!strncmp(line, "K w ", 4)) {
        int8_t shown[CLIMATES];
        if (!get_hex(line + 4, shown, sizeof shown)) return;
        for (int i = 0; i < CLIMATES; i++)
            if (shown[i] < -1 || shown[i] > SHOWN_MAX) return;
        plat_mutex_lock(&lock);
        int first = !W.has_shown;
        memcpy(W.shown, shown, sizeof shown);
        W.has_shown = 1, W.session += (unsigned)first;
        plat_mutex_unlock(&lock);
        if (first) rt_log("coop: weather: the sky follows the session's world");
        return;
    }
    int i = -1, at = 0;
    Forecast f;
    if (sscanf(line + 2, "%d %n", &i, &at) != 1 || !at || i < 0 || i >= CLIMATES || !get_hex(line + 2 + at, &f, sizeof f) ||
        !forecast_ok(f.day))
        return;
    plat_mutex_lock(&lock);
    W.theirs[i] = f, W.has_theirs[i] = 1;
    plat_mutex_unlock(&lock);
}

// ---- the game
void coop_weather_tick(double t) {
    static double next;
    static Climate now[CLIMATES];
    if (t < next) return;
    next = t + 1;
    uint64_t at = climates(now, NULL);
    if (!at) return;
    int changed = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < CLIMATES; i++) {
        if (!W.has_theirs[i] || now[i].number != i || !forecast_ok(now[i].day) || !memcmp(now[i].day, &W.theirs[i], sizeof(Forecast)))
            continue;
        put(at + (uint64_t)i * sizeof(Climate) + offsetof(Climate, day), &W.theirs[i], sizeof(Forecast));
        changed++;
    }
    plat_mutex_unlock(&lock);
    if (changed) rt_log("coop: weather: the session's forecast for %d climates", changed);
}

// A joining player should not watch a storm clear for half a minute: the first time a sky is asked for in a session, it is put
// at the reference's weather with the blend done, as the game does after a load. Later changes blend.
static void sky_at_once(uint64_t sky, int climate, int weather, unsigned session) {
    int slot = -1;
    for (int i = 0; i < SKIES; i++) {
        if (skies[i].at == sky && skies[i].session == session) return;
        if (slot < 0 && (skies[i].at == sky || skies[i].session != session)) slot = i;
    }
    if (slot < 0) slot = (int)(sky >> 6) % SKIES;
    int32_t of = -1;
    Sky s;
    if (!get(sky + SKY_CLIMATE, &of, 4) || !get(sky + SKY_STATE, &s, sizeof s)) return;
    if (of != climate) return;   // it is moving to another climate: at its next question
    skies[slot].at = sky, skies[slot].session = session;
    if (s.to == weather) return;
    rt_log("coop: weather: climate %d shows the session's %d (was %d)", climate, weather, s.to);
    s = (Sky){weather, weather, 1};
    put(sky + SKY_STATE, &s, sizeof s);
}

// The question is asked with x0 the climate, x1 and w2 its switches, s0 the time and s1 the Blood Moon's strength, by the
// update of the sky in x19. It changes nothing, so the reference may ask it for the other climates too.
void coop_weather_asked(Cpu *c, uint64_t fn) {
    static uint64_t next;
    uint64_t climate = c->x[0], x1 = c->x[1], x2 = c->x[2], sky = c->x[19], now = plat_now_ms();
    __uint128_t time = c->v[0], moon = c->v[1];
    int weather = (int32_t)rt_call(c, fn, 3, climate, x1, x2), role = coop_world_role();
    if (role == 1 && now >= next) {
        int8_t mine[CLIMATES];
        uint64_t at = climates(NULL, NULL);
        next = now + 500;
        for (int i = 0; at && i < CLIMATES; i++) {
            uint64_t one = at + (uint64_t)i * sizeof(Climate);
            c->v[0] = time, c->v[1] = moon;
            mine[i] = ((const Climate *)(uintptr_t)one)->number == i ? (int8_t)rt_call(c, fn, 3, one, x1, x2) : -1;
        }
        if (at) {
            plat_mutex_lock(&lock);
            memcpy(W.mine, mine, sizeof mine), W.has_mine = 1;
            plat_mutex_unlock(&lock);
        }
    } else if (role == 2) {
        uint32_t i = (uint32_t)((const Climate *)(uintptr_t)climate)->number;   // the game's own function just read it
        plat_mutex_lock(&lock);
        int theirs = W.has_shown && i < CLIMATES ? W.shown[i] : -1;
        unsigned session = W.session;
        plat_mutex_unlock(&lock);
        if (theirs >= 0) weather = theirs, sky_at_once(sky, (int)i, theirs, session);
    }
    c->x[0] = (uint32_t)weather;
}

// ---- the session
static void forget(void) {
    world_env_follow(-1);
    plat_mutex_lock(&lock);
    W.has_mine = W.has_shown = 0, W.env_sent = -1, W.repeat_at = 0;
    memset(W.was_sent, 0, sizeof W.was_sent);
    memset(W.has_theirs, 0, sizeof W.has_theirs);
    plat_mutex_unlock(&lock);
}

void coop_weather_role(int reference) {
    forget();
    rt_log("coop: weather: %s", reference ? "the session follows this game's" : "this game follows the session's");
}

void coop_weather_left(void) { forget(); }

void coop_weather_test(int value) {
    int link = -1;
    static Climate now[CLIMATES];
    uint64_t at = climates(now, &link);
    if (!at || (uint32_t)link >= CLIMATES || now[link].number != link) return;
    if (value < 0) put(at + SUN_SHOWER, &(uint8_t){1}, 1);
    else {
        for (int i = 0; i < DAYS * BLOCKS; i++) now[link].day[i / BLOCKS].weather[i % BLOCKS] = value;
        put(at + (uint64_t)link * sizeof(Climate), &now[link], offsetof(Climate, rest));
    }
    rt_log("coop: test weather %d in climate %d", value, link);
}
