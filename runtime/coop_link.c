// The connections: how long a line takes there and back, what waits, and why the others are late. One row a second for this game
// and for every player heard from: in F1 -> Online, in coop-net.csv beside the log, and as text to paste. No names, addresses or
// room password go into the file.
//
// The probe is a line among the others, so it also measures what waits in the games' own queues and TCP sending something again.
// It says nothing of lost packets.
#include "coop_link.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "coop_net.h"
#include "coop_actors.h"
#include "coop_menus.h"
#include "coop_player.h"
#include "coop_relay.h"
#include "coop_session.h"
#include "host.h"

enum { PROBES = 12, REPLIES = 60, STALLED_MS = 3000 };
typedef struct {
    uint64_t start, sent[PROBES], reply, acknowledged;
    float history[REPLIES];
    unsigned next, rtt, jitter, samples;
} Link;
static PlatMutex lock = PLAT_MUTEX_INIT;
static Link links[COOP_PLAYERS];
static struct { CoopFlow last; uint64_t at; int in_kbs, out_kbs, replaced, voice, known; } rates[COOP_PLAYERS];
static int held_now, held_ms, menu;   // the longest in this second and in the last; a menu is open here

void coop_link_start(int id) {
    plat_mutex_lock(&lock);
    links[id] = (Link){.start = plat_now_ms()};
    plat_mutex_unlock(&lock);
}
int coop_link_probe(int id, char buf[16]) {
    uint64_t now = plat_now_ms();
    plat_mutex_lock(&lock);
    links[id].sent[links[id].next++ % PROBES] = now;
    plat_mutex_unlock(&lock);
    return snprintf(buf, 16, "?%08x\n", (unsigned)now);
}
void coop_link_reply(int id, const char *line) {
    if (id < 0 || id >= COOP_PLAYERS || strlen(line) != 9 || strspn(line + 1, "0123456789abcdef") != 8) return;
    unsigned stamp = (unsigned)strtoul(line + 1, NULL, 16);
    uint64_t now = plat_now_ms();
    plat_mutex_lock(&lock);
    Link *l = &links[id];
    for (int i = 0; i < PROBES; i++) {
        uint64_t sent = l->sent[i];
        if (stamp != (unsigned)sent || sent <= l->acknowledged || now < sent) continue;
        unsigned ms = (unsigned)(now - sent), off = ms > l->rtt ? ms - l->rtt : l->rtt - ms;
        if (l->samples) l->jitter = l->samples == 1 ? off : (3 * l->jitter + off + 2) / 4;
        l->acknowledged = sent, l->rtt = ms, l->reply = now;
        l->history[l->samples++ % REPLIES] = (float)ms;
        if (l->samples == 1) rt_log("connection: the first reply took %u ms (player %d)", ms, id);
        break;
    }
    plat_mutex_unlock(&lock);
}
static int measured_here(int id) {   // has this game that connection itself?
    if (coop_role() == 1) return id > 0 && id < COOP_PLAYERS && relay_live(id);
    return id == 0 && coop_self() > 0;
}
static CoopNet net_of(int id) {
    CoopNet v = {0};
    if (!measured_here(id)) return v;
    plat_mutex_lock(&lock);
    const Link *l = &links[id];
    if (l->samples) {
        v = (CoopNet){.known = 1, .rtt = (int)l->rtt, .jitter = (int)l->jitter, .stalled = plat_now_ms() - l->reply >= STALLED_MS};
        for (unsigned i = 0; i < REPLIES && i < l->samples; i++) v.slow += l->history[i] >= COOP_NET_SLOW_MS;
    }
    plat_mutex_unlock(&lock);
    return v;
}
CoopNet coop_net_own(void) { return coop_role() == 1 ? (CoopNet){.known = 1, .host = 1} : net_of(0); }
CoopNet coop_net_guest(int id) { return coop_role() == 1 ? net_of(id) : (CoopNet){0}; }
int coop_link_status(int id, char *out, size_t cap) {
    if (!measured_here(id)) return 0;
    plat_mutex_lock(&lock);
    Link l = links[id];
    plat_mutex_unlock(&lock);
    uint64_t now = plat_now_ms(), age = now - l.reply;
    char who[32] = "Server";
    if (id) snprintf(who, sizeof who, "Player %d", id);
    if (!l.samples) {
        snprintf(out, cap, "%s  |  %s", who, now - l.start < 4000 ? "Measuring..." : "No ping replies (older build or delay)");
        return 1;
    }
    const char *state = age >= STALLED_MS ? "Stalled" : l.jitter >= 40 ? "Unstable" : l.rtt >= 150 ? "High latency" : "Stable";
    snprintf(out, cap, "%s  |  %s  |  %u ms RTT  |  %u ms jitter  |  Last reply %.1f s ago", who, state, l.rtt, l.jitter, age / 1000.0);
    return strcmp(state, "Stable") ? 2 : 1;
}
int coop_graph(int id, float *out) {
    plat_mutex_lock(&lock);
    const Link *l = &links[id];
    unsigned n = l->samples < REPLIES ? l->samples : REPLIES;
    for (unsigned i = 0; i < n; i++) out[i] = l->history[(l->samples - n + i) % REPLIES];
    plat_mutex_unlock(&lock);
    return (int)n;
}

// ---- the details

void coop_link_held(uint64_t since) {
    int ms = (int)(plat_now_ms() - since), was = held_now;
    while (ms > was && !__atomic_compare_exchange_n(&held_now, &was, ms, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}
static int flow_of(int id, CoopFlow *f) {
    if (coop_role() == 1) return id > 0 && relay_flow(id, f);
    return id > 0 && id == coop_self() && coop_session_flow(f);
}
int coop_diag(int id, CoopDiag *d) {
    int self = coop_self();
    memset(d, 0, sizeof *d);
    if (id < 0 || id >= COOP_PLAYERS || self < 0) return 0;
    d->self = id == self;
    if (d->self) {
        snprintf(d->name, sizeof d->name, "You");
        d->net = coop_net_own(), d->fps = coop_player_fps(), d->pass_ms = held_ms, d->menu = menu;
    } else {
        if (!coop_player_net(id, d->name, &d->net) || !coop_player_seen_stats(id, &d->seen)) return 0;
        d->fps = d->seen.fps, d->pass_ms = d->seen.pass_ms, d->menu = d->seen.menu;
    }
    CoopFlow f;
    if (flow_of(id, &f)) {
        plat_mutex_lock(&lock);
        d->direct = 1, d->in_kbs = rates[id].in_kbs, d->out_kbs = rates[id].out_kbs;
        d->replaced = rates[id].replaced, d->voice = rates[id].voice;
        plat_mutex_unlock(&lock);
        d->waiting_kb = (int)(f.waiting >> 10), d->tcp_ms = (int)f.tcp.rtt_ms, d->resent_kb = (int)f.tcp.resent_kb;
    }
    return 1;
}

void coop_diag_advice(int id, const CoopDiag *d, char *out, size_t cap) {
    const char *whose = d->self ? "Your" : "Their";
    (void)id;
    out[0] = 0;
    if (d->fps >= 0 && d->fps < 25)
        snprintf(out, cap, "%s game runs at only %d fps, so everything it sends and shows comes late. Lower its graphics settings or close "
                 "other programs.", whose, d->fps);
    else if (d->pass_ms >= 100)
        snprintf(out, cap, "%s game held up the connection for %d ms%s.", whose, d->pass_ms, d->menu ? " with a menu open" : "");
    else if (d->direct && d->waiting_kb >= 16)
        snprintf(out, cap, "%s connection takes only %d KB a second. Old positions are skipped, but events wait: %d KB now.", whose, d->out_kbs,
                 d->waiting_kb);
    else if (!d->self && d->seen.wait_kb >= 16)
        snprintf(out, cap, "Their upload is too slow: %d KB wait on their side.", d->seen.wait_kb);
    else if (!d->self && !d->seen.updates && d->seen.gap_ms >= 1000) snprintf(out, cap, "Nothing has come from them for %.1f s.", d->seen.gap_ms / 1000.0);
    else if (!d->self && d->seen.late_ms >= 300)
        snprintf(out, cap, "They are shown %d ms later than at best: their positions queue on the way.", d->seen.late_ms);
    else if (d->net.known && !d->net.host && d->tcp_ms > 0 && d->net.rtt > d->tcp_ms + 150)
        snprintf(out, cap, "The network itself answers in %d ms; the rest of the %d ms is waiting inside the games.", d->tcp_ms, d->net.rtt);
}

static const char *diag_place(int id) {
    static const char *const names[] = {"unknown", "surface", "depths", "shrine", "loading", "other"};
    int k = coop_place(id) & 255;
    return names[k <= COOP_PLACE_OTHER ? k : 0];
}
static void diag_file_row(FILE *f, int id, const CoopDiag *d) {
    fprintf(f, "%lld,%d,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%s\n", (long long)time(NULL), id, d->self ? "self" : "other",
            d->fps, d->net.known && !d->net.host ? d->net.rtt : -1, d->net.jitter, d->net.slow, d->net.stalled, d->direct ? d->tcp_ms : -1,
            d->direct ? d->resent_kb : -1, d->direct ? d->in_kbs : -1, d->direct ? d->out_kbs : -1, d->direct ? d->waiting_kb : -1,
            d->direct ? d->replaced : -1, d->direct ? d->voice : -1, d->self ? -1 : d->seen.updates, d->self ? -1 : d->seen.gap_ms,
            d->self ? -1 : d->seen.late_ms, d->self ? -1 : d->seen.delay_ms, d->self ? -1 : d->seen.wait_kb, d->pass_ms, d->menu, diag_place(id));
}

// The last run's file is kept as coop-net.1.csv. TOTK_COOP_NET_FILE=<path>, a test: there instead, for games that share a folder.
static FILE *csv(void) {
    static int tried;
    static FILE *f;
    const char *log = rt_log_path(), *slash = log ? strrchr(log, '/') : NULL, *test = getenv("TOTK_COOP_NET_FILE");
    if (tried++ || (!slash && !test)) return f;
    char path[1024], old[1024];
    if (test) {
        snprintf(path, sizeof path, "%s", test);
    } else {
        snprintf(path, sizeof path, "%.*s/coop-net.csv", (int)(slash - log), log);
        snprintf(old, sizeof old, "%.*s/coop-net.1.csv", (int)(slash - log), log);
        coop_rename_over(path, old);
    }
    if ((f = fopen(path, "w")))
        fputs("unix_time,player,row,fps,ping_ms,jitter_ms,slow_replies_min,stalled,network_ms,resent_kb_total,in_kb_s,out_kb_s,waiting_kb,"
              "replaced_s,voice_skipped_s,updates_s,longest_gap_ms,late_ms,smoothing_ms,their_waiting_kb,held_up_ms,menu,place\n", f);
    return f;
}
static unsigned take_rate(int id, uint64_t now) {   // from the counts; returns the KB that wait
    CoopFlow f;
    int known = flow_of(id, &f);
    __typeof__(*rates) *r = &rates[id], was = *r;
    plat_mutex_lock(&lock);
    uint64_t ms = now - was.at;
    r->known = known, r->at = now, r->in_kbs = r->out_kbs = r->replaced = r->voice = 0;
    if (known) r->last = f;
    if (known && was.known && ms && f.sent >= was.last.sent && f.received >= was.last.received) {
        r->in_kbs = (int)((f.received - was.last.received) * 1000 / ms >> 10), r->out_kbs = (int)((f.sent - was.last.sent) * 1000 / ms >> 10);
        r->replaced = (int)(f.replaced - was.last.replaced), r->voice = (int)(f.voice - was.last.voice);
    }
    plat_mutex_unlock(&lock);
    return known ? f.waiting >> 10 : 0;
}
void coop_link_second(void) {
    static double said[COOP_PLAYERS];
    static uint64_t heard[COOP_PLAYERS];   // since when; a connection begins with much to tell, which is no trouble
    unsigned most = 0;
    for (int id = 0; id < COOP_PLAYERS; id++) {
        unsigned kb = take_rate(id, plat_now_ms());
        if (kb > most) most = kb;
    }
    held_ms = __atomic_exchange_n(&held_now, 0, __ATOMIC_RELAXED), menu = coop_menu_open();
    coop_player_own_state((int)most, held_ms, menu);
    FILE *f = csv();
    double t = coop_now();
    for (int id = 0; id < COOP_PLAYERS; id++) {
        CoopDiag d;
        char why[240];
        if (!coop_diag(id, &d)) { heard[id] = 0; continue; }
        if (!heard[id]) heard[id] = plat_now_ms();
        if (f) diag_file_row(f, id, &d);
        coop_diag_advice(id, &d, why, sizeof why);
        if (plat_now_ms() - heard[id] < 10000) continue;
        if (why[0] && (t >= said[id] || t < said[id] - 60)) said[id] = t + 30, rt_log("connection: player %d: %s", id, why);
    }
    if (f) fflush(f);
}
size_t coop_diag_report(char *out, size_t cap) {
    size_t n = (size_t)snprintf(out, cap, "Co-op connection report (%s, co-op version %d)\n", coop_role() == 1 ? "hosting" : "joined", COOP_PROTO);
    for (int id = 0; id < COOP_PLAYERS && n + 700 < cap; id++) {
        CoopDiag d;
        char why[240];
        if (!coop_diag(id, &d)) continue;
        n += (size_t)snprintf(out + n, cap - n, "Player %d%s: ", id, d.self ? " (me)" : "");
        if (d.fps >= 0) n += (size_t)snprintf(out + n, cap - n, "%d fps, ", d.fps);
        n += (size_t)snprintf(out + n, cap - n, "%s%s, ", diag_place(id), d.menu ? ", menu open" : "");
        if (d.pass_ms >= 0) n += (size_t)snprintf(out + n, cap - n, "held up %d ms, ", d.pass_ms);
        if (d.net.host) n += (size_t)snprintf(out + n, cap - n, "host");
        else if (d.net.known) n += (size_t)snprintf(out + n, cap - n, "ping %d ms, jitter %d ms, %d slow replies/min%s", d.net.rtt, d.net.jitter, d.net.slow,
                                                    d.net.stalled ? ", stalled" : "");
        else n += (size_t)snprintf(out + n, cap - n, "ping not known");
        if (d.direct) n += (size_t)snprintf(out + n, cap - n, "; network %d ms, %d KB resent; in %d, out %d KB/s, %d KB waiting, %d old updates and %d voice skipped/s",
                                            d.tcp_ms, d.resent_kb, d.in_kbs, d.out_kbs, d.waiting_kb, d.replaced, d.voice);
        if (!d.self) n += (size_t)snprintf(out + n, cap - n, "; %d updates/s, longest gap %d ms, %d ms late, smoothing %d ms, %d KB waiting there", d.seen.updates,
                                           d.seen.gap_ms, d.seen.late_ms, d.seen.delay_ms, d.seen.wait_kb);
        coop_diag_advice(id, &d, why, sizeof why);
        n += (size_t)snprintf(out + n, cap - n, "\n%s%s", why, why[0] ? "\n" : "");
    }
    return n;
}
