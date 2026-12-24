#pragma once
#include <stdio.h>
#include <string.h>

// One player's connection to the room, as that player's game (or the hosting game) measured it. It travels as the
// optional 18th field of the pose (P) line: "h" from a hosting game, else "<round trip ms>,<jitter ms>,<slow replies in
// the last minute>,<1 while its replies have stopped>". An older game leaves it out, and an older one ignores it.
// The connection is TCP: a lost packet shows as a slow reply, so packet loss itself is not known.
typedef struct { int known, host, rtt, jitter, slow, stalled; } CoopNet;

enum { COOP_NET_SLOW_MS = 300 };   // a reply that took this long counts as a lag spike
typedef enum { COOP_NET_UNKNOWN, COOP_NET_GOOD, COOP_NET_FAIR, COOP_NET_BAD } CoopNetGrade;

static inline void coop_netstat_write(const CoopNet *v, char *out, size_t cap) {
    out[0] = 0;
    if (!v->known) return;
    if (v->host) snprintf(out, cap, "h");
    else snprintf(out, cap, "%d,%d,%d,%d", v->rtt > 9999 ? 9999 : v->rtt, v->jitter > 9999 ? 9999 : v->jitter, v->slow, v->stalled);
}

// Text from another player's game: anything malformed is "not known".
static inline CoopNet coop_netstat_read(const char *s) {
    CoopNet v = {0};
    if (!s || !*s || strlen(s) > 14) return v;
    if (!strcmp(s, "h")) return (CoopNet){.known = 1, .host = 1};
    if (s[strspn(s, "0123456789,")]) return v;
    int r, j, n, d;
    char extra;
    if (sscanf(s, "%4d,%4d,%2d,%1d%c", &r, &j, &n, &d, &extra) == 4 && n <= 60 && d <= 1)
        v = (CoopNet){1, 0, r, j, n, d};
    return v;
}

static inline CoopNetGrade coop_netstat_grade(const CoopNet *v) {
    if (!v->known) return COOP_NET_UNKNOWN;
    if (v->host) return COOP_NET_GOOD;
    if (v->stalled || v->rtt >= 300 || v->slow >= 6) return COOP_NET_BAD;
    if (v->rtt >= 150 || v->jitter >= 40 || v->slow >= 2) return COOP_NET_FAIR;
    return COOP_NET_GOOD;
}

// The problem in two or three words, "" when there is none.
static inline const char *coop_netstat_problem(const CoopNet *v) {
    if (!v->known || v->host) return "";
    if (v->stalled) return "No response";
    if (v->slow >= 2) return "Lag spikes";
    if (v->rtt >= 150) return "High ping";
    if (v->jitter >= 40) return "Unstable";
    return "";
}
