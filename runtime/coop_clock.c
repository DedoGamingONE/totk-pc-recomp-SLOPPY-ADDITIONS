// The session's time. One game is the reference (coop_world_role 1): its clock is everyone's, its Blood Moons are the
// session's, and it takes the rests of all. Every second it says
//     C <seconds of the day> <three-hour block> <seconds into it> <flags, hex> <Blood Moons so far> <rests so far>
// The others put their own clock right when it is more than half a minute of game time off, which is half a second.
//
// A rest moves the clock where it was taken at once. The player's game tells the reference,
//     r <new time of day> <time before> <rests it knew of> <player>
// which takes the same rest with the game's own function, so midnight, the weather and the day count follow the game's rules.
// A rest that crossed another one is dropped by its count: the time has moved on already.
#include "coop_clock.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_actors.h"
#include "coop_game.h"
#include "game_flags.h"
#include "host.h"

// The clock object is [[[main+0x395dc20]]+0x98]. The time of day is a float; the game moves the block fields on by itself, so
// only the time is ever written. The flags are the Blood Moon's: it comes at the next midnight, plays now, or was put off
// because something was going on at midnight.
#define CLOCK_ROOT 0x700395dc20ull
#define SET_TIME 0x7000b6bff8ull     // setTime(clock, 1: forward, day or -1, s0 the time)
#define CLOCK_STEP 0x700068c098ull   // the clock's own update (clock, context, commands)
enum { AT_FLAGS = 0x08, AT_TIME = 0x28, AT_BLOCK = 0x40, AT_IN_BLOCK = 0x44 };
enum { MOON_NOW = 0x200, MOON_LATE = 0x400, MOON_TONIGHT = 0x800 };
#define DAY 86400.0
#define RATE 60.0          // seconds of game time in a second
#define SLACK 30.0         // game seconds this clock may be off
#define STANDS_S 1.5       // a clock with the same time for so long stands still: a held hour, a game over, a cutscene
#define BEFORE_MIDNIGHT 6.0
#define REST_ANSWER_S 6.0  // the reference takes a rest within a second or two; after this long it did not

typedef struct { float time, in_block; int32_t block; uint32_t flags; } Now;

static PlatMutex lock = PLAT_MUTEX_INIT;
static Now said;                 // the reference's last line
static double said_at = -1;      // when it came, -1 none yet
static double said_still = -1;   // since when its time stands still, -1 it moves
static int moons, rests;         // of the session so far
static int moon_owed;            // a Blood Moon of the session that this game has not had yet
static int moon_counted;         // the reference: its next one was counted by the reference before it
static double rest_told = -1;    // when this game's own rest went out; the reference's time is not taken until it took it
static uint64_t rest_event;      // the event of that rest: beds and inns set the time twice
static struct { int on, from; float time; } rest_asked;   // the reference: another player's rest, for the clock's thread

static double real_s(void) { return (double)plat_now_ms() / 1000; }

static void put32(uint64_t at, const void *v) {
    mem_thaw(at, 4);
    memcpy((void *)(uintptr_t)at, v, 4);
}

static uint64_t clock_object(void) {
    uint64_t o = coop_get64(coop_get64(coop_get64(CLOCK_ROOT)) + 0x98);
    return coop_object(o) ? o : 0;
}

static int clock_now(uint64_t o, Now *n) {
    uint8_t b[AT_IN_BLOCK + 4];
    if (!o || !coop_get(o, b, sizeof b)) return 0;
    memcpy(&n->flags, b + AT_FLAGS, 4), memcpy(&n->time, b + AT_TIME, 4);
    memcpy(&n->block, b + AT_BLOCK, 4), memcpy(&n->in_block, b + AT_IN_BLOCK, 4);
    return n->time >= 0 && n->time <= DAY && n->in_block >= 0 && n->in_block <= DAY / 8;
}

// A Blood Moon begins with the clock's flag; what the game brings back for it, it does while its own state for events says so. It
// has a second such state, for a Blood Moon of its own making when memory runs short.
#define EVENT_STATE 0x8c1bbe2fu
#define BLOODY_MOON 0xc48d003eu
#define MEMORY_MOON 0x25d4866bu
static unsigned moons_seen;
static int moon_plays;
int coop_moon_playing(void) { return moon_plays; }
unsigned coop_moons_seen(void) { return moons_seen; }
static void moon_watch(int flag) {
    static uint64_t at;
    static int flag_was;
    if (!at) at = game_flag_value_at(EVENT_STATE, 'E');
    uint32_t state = at ? coop_get32(at) : 0;
    int plays = state == BLOODY_MOON || state == MEMORY_MOON;
    if ((flag && !flag_was) || (moon_plays && !plays)) moons_seen++;   // at its start, and when all of it is back
    if (plays != moon_plays) rt_log("co-op clock: the Blood Moon %s", plays ? state == MEMORY_MOON ? "plays (memory ran short)" : "plays" : "is over");
    flag_was = flag, moon_plays = plays;
}

// ---- the lines

size_t coop_clock_say(char *out, size_t cap) {
    Now n;
    int m = moons, r = rests;   // before the time: a rest taken in between shows with the next line
    if (!clock_now(clock_object(), &n)) return 0;
    int len = snprintf(out, cap, "C %.3f %d %.3f %x %d %d\n", n.time, n.block, n.in_block, n.flags, m, r);
    return len > 0 && (size_t)len < cap ? (size_t)len : 0;
}

static void heard_time(const char *line) {
    Now n = {0};
    int m = 0, r = 0;
    if (sscanf(line, "C %f %d %f %x %d %d", &n.time, &n.block, &n.in_block, &n.flags, &m, &r) != 6 || !(n.time >= 0 && n.time <= DAY)) return;
    double t = real_s();
    plat_mutex_lock(&lock);
    // The first line of a session: a Blood Moon that plays now is this game's too, an earlier one is not.
    int owed = said_at < 0 ? n.flags & MOON_NOW : m > moons;
    if (owed && !moon_owed) rt_log("co-op clock: a Blood Moon in the session: this game has it at its next midnight");
    if (owed) moon_owed = 1;
    if (rest_told >= 0 && r != rests) rest_told = -1;
    said_still = said_at < 0 || n.time != said.time ? -1 : said_still < 0 ? said_at : said_still;
    said = n, said_at = t, moons = m, rests = r;
    plat_mutex_unlock(&lock);
}

static void heard_rest(const char *line) {
    float to, before;
    int r, from;
    if (sscanf(line, "r %f %f %d %d", &to, &before, &r, &from) != 4 || !(to >= 0 && to < DAY)) return;
    plat_mutex_lock(&lock);
    int take = r == rests && !rest_asked.on;
    if (take) rest_asked.on = 1, rest_asked.from = from, rest_asked.time = to;
    plat_mutex_unlock(&lock);
    rt_log("co-op clock: player %d rested from %.1f h to %.1f h%s", from, before / 3600, to / 3600, take ? "" : ": another rest came first");
}

void coop_clock_line(const char *line) {
    if (*line == 'C' && coop_world_role() != 1) heard_time(line);
    else if (*line == 'r' && coop_world_role() == 1) heard_rest(line);
}

// This game's clock is the last reference's, followed until now, so nobody's clock jumps when it takes over. A Blood Moon it
// still owes is one of the last reference's.
void coop_clock_lead(int moons_so_far, int rests_so_far) {
    plat_mutex_lock(&lock);
    moons = moons_so_far, rests = rests_so_far, moon_counted = moon_owed;
    rest_told = -1, rest_asked.on = 0;
    plat_mutex_unlock(&lock);
}

void coop_clock_follow(void) {
    plat_mutex_lock(&lock);
    said_at = said_still = rest_told = -1, rest_asked.on = 0;
    plat_mutex_unlock(&lock);
}

// ---- each frame

// A follower's game must not have a Blood Moon of its own: its save counts its own days towards one. For one of the session
// the game's own midnight is used, moved up to now: it starts the Blood Moon there, or puts it off as it would alone. 1 while
// that midnight is still to come, and the clock is not to be touched.
static int moon_kept(uint64_t o, const Now *n, int reference) {
    if (n->flags & MOON_NOW) return moon_owed = 0, 1;
    uint32_t f = n->flags;
    if (!moon_owed) {
        f &= ~(uint32_t)(MOON_TONIGHT | MOON_LATE);
        if (!reference && f != n->flags) put32(o + AT_FLAGS, &f);
        return 0;
    }
    if (f & MOON_LATE) return 0;
    f |= MOON_TONIGHT;
    if (f != n->flags) put32(o + AT_FLAGS, &f);
    float to = (float)(DAY - BEFORE_MIDNIGHT);
    if (n->time < to) put32(o + AT_TIME, &to);
    return 1;
}

static void time_kept(uint64_t o, const Now *n, double t) {
    static float last;
    static double still = -1;
    still = n->time != last ? -1 : still < 0 ? t : still;
    last = n->time;
    if (said_at < 0 || rest_told >= 0 || said.flags & MOON_NOW) return;
    if (still >= 0 && t - still >= STANDS_S) return;   // a set would only be undone
    int stands = said_still >= 0 && t - said_still >= STANDS_S;
    double want = fmod(said.time + (stands ? 0 : t - said_at) * RATE, DAY), off = fabs(n->time - want);
    if (fmin(off, DAY - off) <= SLACK) return;
    float to = last = (float)want;
    put32(o + AT_TIME, &to);
    if (fmin(off, DAY - off) > 600) rt_log("co-op clock: %.2f h, was %.2f h", want / 3600, n->time / 3600);
}

// Tests, in the reference's game: TOTK_COOP_BLOOD=@<s> makes tonight's midnight a Blood Moon and comes 20 minutes before it;
// TOTK_COOP_SHIFT=<game seconds>@<s> moves the clock on.
static void tests(uint64_t o, const Now *n, double now) {
    static double moon_at = -2, shift_at, shift;
    if (moon_at == -2) {
        const char *m = cfg_get("TOTK_COOP_BLOOD"), *s = cfg_get("TOTK_COOP_SHIFT"), *at = s ? strchr(s, '@') : NULL;
        moon_at = m && *m == '@' ? atof(m + 1) : -1;
        shift = at ? atof(s) : 0, shift_at = at ? atof(at + 1) : 0;
    }
    if (moon_at >= 0 && now >= moon_at) {
        uint32_t f = n->flags | MOON_TONIGHT;
        float to = (float)(DAY - 1200);
        put32(o + AT_FLAGS, &f), put32(o + AT_TIME, &to), moon_at = -1;
    } else if (shift != 0 && now >= shift_at) {
        float to = (float)fmod(n->time + shift, DAY);
        put32(o + AT_TIME, &to), shift = 0;
    }
}

void coop_clock_tick(double now) {
    static int moon_was;
    Now n;
    uint64_t o = clock_object();
    int role = coop_world_role();
    int known = clock_now(o, &n);
    if (role) moon_watch(known && n.flags & MOON_NOW);
    if (!role || !known) return;
    double t = real_s();
    uint64_t ev = rest_event ? coop_event_running() : 0;
    int moon = !!(n.flags & MOON_NOW), rises = moon && !moon_was;
    moon_was = moon;
    plat_mutex_lock(&lock);
    if (rest_event != ev) rest_event = 0;
    if (rest_told >= 0 && t - rest_told > REST_ANSWER_S) rest_told = -1;
    if (rises && role == 1) {
        if (!moon_counted) moons++;
        moon_counted = 0;
        rt_log("co-op clock: a Blood Moon, number %d of the session", moons);
    }
    if (rises && role == 2) rt_log("co-op clock: the session's Blood Moon plays here");
    if (role == 2 || moon_owed) {
        if (!moon_kept(o, &n, role == 1) && role == 2) time_kept(o, &n, t);
    }
    if (role == 1) tests(o, &n, now);
    plat_mutex_unlock(&lock);
}

// ---- rests

uint64_t coop_event_running(void) {
    return coop_get64(coop_get64(coop_get64(0x700395dff8ull)) + 0x58);
}

// A name in an event file: its length, then its letters.
static int event_text(uint64_t at, char *out, size_t cap) {
    uint16_t n = 0;
    if (!coop_get(at, &n, 2) || n >= cap || !coop_get(at + 2, out, n)) return 0;
    out[n] = 0;
    return 1;
}

// Which event file sets the time. A running event is a stack of players; one that plays an event file has a list of the
// places it is at. Each has the file, the number of the event in it and how far that is. The one looked for is at an action
// (type 0) named EventTrigger_SetTime. The innkeeper's talk runs the inn's sleep as a file inside its own, so the name on the
// stack would not do.
static void setter_file(uint64_t ev, char *out, size_t cap) {
    enum { PLAYS_FILE = 0x394cde8 };
    struct { uint64_t file; uint8_t pad[12]; uint16_t event; uint8_t pad2[4]; uint8_t state, pad3[5]; } at[64];
    struct { uint8_t pad[8]; uint8_t type, pad2[3]; uint16_t actor, action; } e;
    _Static_assert(sizeof at[0] == 0x20 && offsetof(typeof(at[0]), state) == 0x1a && offsetof(typeof(e), actor) == 12, "");
    char action[24];
    snprintf(out, cap, "?");
    int32_t depth = (int32_t)coop_get32(ev + 0xeb0);
    uint32_t top = coop_get32(ev + 0xf18);
    uint64_t player = depth > 0 && top < (uint32_t)depth ? coop_get64(coop_get64(ev + 0xeb8) + 8ull * top) : 0;
    if (coop_get64(player) != 0x7000000000ull + PLAYS_FILE) return;
    uint32_t n = coop_get32(player + 0x418);
    if (n > 64) n = 64;
    if (!n || !coop_get(coop_get64(player + 0x410), at, n * sizeof *at)) return;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t file = at[i].state >= 2 && at[i].state <= 4 ? coop_get64(at[i].file) : 0;
        if (!file || !coop_get(coop_get64(file + 0x30) + 0x28ull * at[i].event, &e, sizeof e) || e.type) continue;
        uint64_t names = coop_get64(coop_get64(file + 0x28) + 0x38ull * e.actor + 0x18);
        if (event_text(coop_get64(names + 8ull * e.action), action, sizeof action) && !strcmp(action, "EventTrigger_SetTime")) {
            event_text(coop_get64(file + 0x20), out, cap);
            return;
        }
    }
}

// main+0x21cd7a0, `b setTime`: what an event does to set the time. A campfire, a bed and an inn are rests; the story sets the
// time too, for this player only. The site is a jump, so the return address is already the caller's.
void coop_clock_set(struct Cpu *c) {
    static const char *const RESTS[] = {"DmF_SY_Camp", "DmF_SY_SleepBed", "DmF_SY_SleepHotel"};
    char file[64];
    float to, before = 0;
    uint32_t bits = (uint32_t)c->v[0];
    uint64_t o = c->x[0], ev = coop_event_running();
    int role = coop_world_role(), rest = 0;
    memcpy(&to, &bits, 4);
    coop_get(o + AT_TIME, &before, 4);
    if (role) setter_file(ev, file, sizeof file);
    rt_call(c, SET_TIME, 3, c->x[0], c->x[1], c->x[2]);
    if (!role) return;
    for (size_t i = 0; i < sizeof RESTS / sizeof *RESTS; i++) rest |= !strcmp(file, RESTS[i]);
    if (!rest) {
        rt_log("co-op clock: %s sets the time here to %.1f h; not a rest, so for this player only", file, to / 3600);
        return;
    }
    char line[80] = "";
    plat_mutex_lock(&lock);
    if (!ev || ev != rest_event) {
        rest_event = ev;
        if (role == 1) rests++;
        else {
            // The rest went over midnight here, where this save may have been due a Blood Moon; the rest would play it now.
            Now n;
            if (!moon_owed && clock_now(o, &n)) moon_kept(o, &n, 0);
            snprintf(line, sizeof line, "r %.3f %.3f %d %d\n", to, before, rests, coop_self());
            rest_told = real_s();
        }
        rt_log("co-op clock: a rest here, %.1f h to %.1f h (%s): everyone's", before / 3600, to / 3600, file);
    }
    plat_mutex_unlock(&lock);
    if (*line) coop_say(line);
}

// main+0x68ac90, `bl` of the clock's update, on the thread that owns the clock.
void coop_clock_step(struct Cpu *c) {
    if (rest_asked.on) {
        plat_mutex_lock(&lock);
        int take = rest_asked.on && coop_world_role() == 1;
        float to = rest_asked.time;
        rest_asked.on = 0;
        plat_mutex_unlock(&lock);
        uint64_t o = clock_object();
        if (take && o) {
            struct Cpu was;
            uint32_t bits;
            memcpy(&was, c, sizeof was);
            memcpy(&bits, &to, 4);
            c->v[0] = bits;
            rt_call(c, SET_TIME, 3, o, (uint64_t)1, (uint64_t)0xffffffff);
            memcpy(c->x, was.x, sizeof c->x), memcpy(c->v, was.v, sizeof c->v), c->nzcv = was.nzcv;
            plat_mutex_lock(&lock);
            rests++;
            plat_mutex_unlock(&lock);
            rt_log("co-op clock: that rest taken here: %.1f h (rest %d)", to / 3600, rests);
        }
    }
    c->x[0] = rt_call(c, CLOCK_STEP, 3, c->x[0], c->x[1], c->x[2]);
}
