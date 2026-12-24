// Deterministic clock and transport for gameplay-connection measurements.
#include <assert.h>
#include "coop_timing.h"
#include "coop_link.c"

static uint64_t now = 100;
static int role = 1, self;
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint64_t plat_now_ns(void) { return now * 1000000; }
int coop_role(void) { return role; }
int coop_self(void) { return self; }
int relay_live(int id) { return id == 1; }
int relay_flow(int id, CoopFlow *f) { (void)id, (void)f; return 0; }
int coop_session_flow(CoopFlow *f) { (void)f; return 0; }
int coop_menu_open(void) { return 0; }
int coop_place(int id) { (void)id; return 0; }
int coop_player_fps(void) { return 60; }
int coop_player_net(int id, char name[COOP_NAME], CoopNet *n) { (void)id, (void)name, (void)n; return 0; }
int coop_player_seen_stats(int id, CoopSeen *s) { (void)id, (void)s; return 0; }
void coop_player_own_state(int kb, int held, int open) { (void)kb, (void)held, (void)open; }
double coop_now(void) { return 0; }
const char *rt_log_path(void) { return NULL; }
void rt_log(const char *f, ...) { (void)f; }

int main(void) {
    CoopTiming timing;
    coop_arrival(&timing, 0, 0, 1);
    assert(timing.delay == 90);
    for (int i=0;i<60;i++) coop_arrival(&timing,50,50,0);
    assert(timing.delay == 65);
    for (int i=0;i<60;i++) coop_arrival(&timing,50,i%2 ? 0 : 100,0);
    assert(timing.delay >= 145 && timing.delay <= 160);
    coop_arrival(&timing,50,1200,0);
    assert(timing.delay == 90);
    char text[160], a[16], b[16];
    coop_link_start(1);
    assert(!coop_link_status(0, text, sizeof text));
    assert(coop_link_status(1, text, sizeof text) == 1 && strstr(text, "Measuring"));
    assert(coop_link_probe(1, a) == 10);
    a[0] = '=';
    a[9] = 0;
    now += 20;
    coop_link_reply(1, "=000000ff");
    assert(!links[1].samples);
    coop_link_reply(1, a);
    coop_link_reply(1, a);
    assert(links[1].samples == 1 && links[1].rtt == 20);
    now += 980;
    coop_link_probe(1, a);
    a[0] = '=';
    a[9] = 0;
    now += 1000;
    coop_link_probe(1, b);
    b[0] = '=';
    b[9] = 0;
    now += 40;
    coop_link_reply(1, a);
    assert(links[1].rtt == 1040 && links[1].jitter == 1020);
    coop_link_reply(1, b);
    coop_link_reply(1, a);
    assert(links[1].rtt == 40 && links[1].samples == 3);
    assert(coop_link_status(1, text, sizeof text) == 2 && strstr(text, "Unstable"));
    float history[60];
    assert(coop_graph(1, history) == 3 && history[1] == 1040 && history[2] == 40);
    now += 3001;
    assert(coop_link_status(1, text, sizeof text) == 2 && strstr(text, "Stalled"));
    CoopNet net = coop_net_guest(1);
    assert(net.known && net.rtt == 40 && net.slow == 1 && net.stalled && coop_netstat_grade(&net) == COOP_NET_BAD);
    assert(!strcmp(coop_netstat_problem(&net), "No response"));
    assert(!coop_net_guest(2).known && !coop_net_guest(0).known && coop_net_own().host);
    char wire[24];
    coop_netstat_write(&net, wire, sizeof wire);
    CoopNet back = coop_netstat_read(wire);
    assert(!memcmp(&net, &back, sizeof net));
    net = (CoopNet){1, 0, 20000, 20000, 60, 1};
    coop_netstat_write(&net, wire, sizeof wire);
    assert(coop_netstat_read(wire).rtt == 9999);
    assert(coop_netstat_read("h").host);
    const char *bad[] = {"", "hh", "45", "45,3,0", "45,3,0,2", "45,3,61,0", "-1,3,0,0", "45,3,0,0,1", "45,3,0,x", "99999,1,1,1"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) assert(!coop_netstat_read(bad[i]).known);
    assert(!coop_netstat_read(NULL).known);
    net = coop_netstat_read("45,3,0,0");
    assert(coop_netstat_grade(&net) == COOP_NET_GOOD && !*coop_netstat_problem(&net));
    net = coop_netstat_read("180,3,0,0");
    assert(coop_netstat_grade(&net) == COOP_NET_FAIR && !strcmp(coop_netstat_problem(&net), "High ping"));
    net = coop_netstat_read("45,60,0,0");
    assert(!strcmp(coop_netstat_problem(&net), "Unstable"));
    net = coop_netstat_read("45,60,6,0");
    assert(coop_netstat_grade(&net) == COOP_NET_BAD && !strcmp(coop_netstat_problem(&net), "Lag spikes"));
    coop_link_start(1);
    assert(!links[1].samples);
    role = 2, self = 3;
    coop_link_start(0);
    now += 4001;
    assert(coop_link_status(0, text, sizeof text) == 1 && strstr(text, "No ping replies"));
    assert(!coop_net_own().known);
    self = -1;
    assert(!coop_link_status(0, text, sizeof text));
    puts("Connection probes, jitter, stale replies and reconnect passed");
}
