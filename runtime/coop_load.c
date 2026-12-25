// Stutters that only show with several players in one world leave nothing to look at afterwards. So the log says once a minute
// what the co-op did and what it cost, and, when 8 of the last 120 frames were slow, the same about the seconds before: a bad
// minute can be laid beside a good one. TOTK_COOP_STATS_S: seconds in place of the minute. TOTK_STUTTER_LOG=0: off.
#include "coop_load.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_ground.h"
#include "coop_player.h"
#include "host.h"

enum { FRAMES = 120, SLOW_FRAMES = 8, NAMES = 24, SHOWN = 8 };
#define SLOW_NS 33000000ull
#define QUIET_NS 15000000000ull          // between two stutter lines
#define PAUSE_NS 2000000000ull           // a frame this long is a load, not a stutter

static const char *const part_name[LOAD_PARTS] = {"progress", "enemies", "items", "breaks", "moved things", "devices", "players", "triggers"};
typedef struct { uint64_t sum, worst; } Cost;
static Cost cost[LOAD_PARTS];            // the game thread's, since the last minute line
static uint32_t made, heard[128];        // since the last line; any thread
static struct { char name[40]; unsigned n; } names[NAMES];
static PlatMutex lock = PLAT_MUTEX_INIT;
typedef struct { char s[900]; size_t n; } Text;

static int on(void) {
    static int v = -1;
    if (v < 0) { const char *e = cfg_get("TOTK_STUTTER_LOG"); v = !e || *e != '0'; }
    return v;
}
void coop_load_part(int part, uint64_t ns) { cost[part].sum += ns; if (ns > cost[part].worst) cost[part].worst = ns; }
void coop_load_heard(char kind) { if (kind > 32 && kind < 127) __atomic_add_fetch(&heard[(int)kind], 1, __ATOMIC_RELAXED); }
void coop_load_made(const char *name) {
    if (!on()) return;
    int at = 0;
    plat_mutex_lock(&lock);
    made++;
    for (int i = 0; i < NAMES; i++) {    // its own row, or that of the rarest
        if (names[i].n && !strncmp(names[i].name, name, sizeof names[i].name - 1)) { at = i; break; }
        if (names[i].n < names[at].n) at = i;
    }
    if (strncmp(names[at].name, name, sizeof names[at].name - 1)) snprintf(names[at].name, sizeof names[at].name, "%s", name), names[at].n = 0;
    names[at].n++;
    plat_mutex_unlock(&lock);
}

static void put(Text *t, const char *form, ...) {
    va_list ap;
    va_start(ap, form);
    int n = vsnprintf(t->s + t->n, sizeof t->s - t->n, form, ap);
    va_end(ap);
    if (n > 0) t->n = t->n + (size_t)n < sizeof t->s ? t->n + (size_t)n : sizeof t->s - 1;
}
static void happened(Text *t, int with_names) {   // since the last line
    static uint32_t asked, loaded;
    uint32_t a, l;
    uint64_t reads, slow, longest;
    coop_ground_counts(&a, &l);
    plat_mem_read_stats(&reads, &slow, &longest, 1);
    plat_mutex_lock(&lock);
    put(t, "%u actors made", made);
    for (int k = 0; with_names && k < SHOWN; k++) {
        int best = 0;
        for (int i = 1; i < NAMES; i++) if (names[i].n > names[best].n) best = i;
        if (!names[best].n) break;
        put(t, "%s %s x%u", k ? "," : ":", names[best].name, names[best].n), names[best].n = 0;
    }
    memset(names, 0, sizeof names), made = 0;
    plat_mutex_unlock(&lock);
    put(t, "; lines in");
    for (int i = 33; i < 127; i++) { uint32_t n = __atomic_exchange_n(&heard[i], 0, __ATOMIC_RELAXED); if (n) put(t, " %c%u", i, n); }
    put(t, "; ground asked %u, loaded %u; %llu reads, %llu slow ones, longest %.2f ms", a - asked, l - loaded, (unsigned long long)reads,
        (unsigned long long)slow, longest / 1e6);
    asked = a, loaded = l;
    CoopTag tags[COOP_PLAYERS];
    int n = coop_player_tags(tags, COOP_PLAYERS);
    for (int i = 0; i < n; i++)
        if (tags[i].same_map) put(t, "%s player %d at %.0f m", i ? "," : ";", tags[i].id, tags[i].dist);
        else put(t, "%s player %d elsewhere", i ? "," : ";", tags[i].id);
}
static void costs(Text *t, unsigned frames, int worst) {
    for (int i = 0; i < LOAD_PARTS; i++) {
        double ms = worst ? cost[i].worst / 1e6 : cost[i].sum / 1e6 / frames;
        if (ms >= (worst ? 0.1 : 0.005)) put(t, ", %s %.2f", part_name[i], ms);
    }
}

void coop_load_frame(uint64_t ns) {
    static uint64_t last, frame[FRAMES], ours[FRAMES], minute_ns, minute_at, told_at, sum, worst;
    static unsigned n, frames, slow;
    if (!on()) return;
    uint64_t now = plat_now_ns(), took = last ? now - last : 0;
    last = now;
    if (!minute_ns) { const char *e = cfg_get("TOTK_COOP_STATS_S"); minute_ns = (e && atoi(e) > 0 ? (uint64_t)atoi(e) : 60) * 1000000000ull, minute_at = now; }
    if (!took || took > PAUSE_NS) return;
    frame[n % FRAMES] = took, ours[n++ % FRAMES] = ns;
    frames++, slow += took > SLOW_NS, sum += ns;
    if (ns > worst) worst = ns;
    if (now - minute_at >= minute_ns) {
        Text a = {0}, b = {0}, w = {0};
        costs(&a, frames, 0), costs(&b, frames, 1), happened(&w, 0);
        rt_log("co-op load: %.2f ms a frame%s; the most %.1f ms%s; %u of %u frames over 33 ms; %s", sum / 1e6 / frames, a.s, worst / 1e6, b.s, slow, frames, w.s);
        minute_at = now, frames = slow = 0, sum = worst = 0;
        memset(cost, 0, sizeof cost);
    }
    if (n < FRAMES || (told_at && now - told_at < QUIET_NS)) return;
    int bad = 0, longest = 0;
    uint64_t span = 0, part = 0;
    for (int i = 0; i < FRAMES; i++) bad += frame[i] > SLOW_NS, span += frame[i], part += ours[i], longest = frame[i] > frame[longest] ? i : longest;
    if (bad < SLOW_FRAMES) return;
    Text b = {0}, w = {0};
    costs(&b, 1, 1), happened(&w, 1);
    rt_log("co-op load: a stutter, %d of %d frames over 33 ms, the longest %.1f ms (the co-op's part %.1f); the co-op had %.0f of %.0f ms%s; %s", bad, FRAMES,
           frame[longest] / 1e6, ours[longest] / 1e6, part / 1e6, span / 1e6, b.s, w.s);
    told_at = now;
}
