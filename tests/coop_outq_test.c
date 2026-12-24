// What waits for a slow connection (coop_outq.h), pings taken out of a packet (coop_net.h) and the places (coop_player.h).
#include <assert.h>
#include <stdio.h>
#include "coop_net.h"
#include "coop_outq.h"
#include "coop_player.h"

static CoopOutq q;
static char out[COOP_OUTQ_TAKE + 1];
static void put(const char *s) { assert(coop_outq_put(&q, s, strlen(s))); }
static const char *all(void) {
    static char s[1 << 21];
    size_t n = 0, k;
    while ((k = coop_outq_take(&q, out))) memcpy(s + n, out, k), n += k;
    s[n] = 0;
    assert(!coop_outq_waiting(&q));
    return s;
}
#define IS(want) do { const char *got = all(); if (strcmp(got, want)) { printf("line %d: got\n%s", __LINE__, got); return 1; } } while (0)

int main(void) {
    assert(coop_outq_init(&q));
    // the newest place of a thing takes the older one's turn; what happened keeps its order
    put("E a1 x 1\nD 5 k\nE b2 y 1\n"), put("E a1 x 2\n"), put("E b2 y 3\nG 1 2\nG 1 3\n");
    IS("E a1 x 2\nD 5 k\nE b2 y 3\nG 1 2\nG 1 3\n");
    // something that happened to the thing itself: a later place never moves ahead of it
    put("y q7 1\ny e q7 0\ny q7 2\ny q7 3\n");
    IS("y q7 1\ny e q7 0\ny q7 3\n");
    // each player's own pose, after the lines; clock, ground and weather by kind
    put("P\t1\told\nC 1 0 0\nf 1 1\nK 2 a\nP\t2\tx\nP\t1\tnew\nC 2 0 0\nf 1 0 Dungeon012\nf 2 1\nK 3 b\n");
    IS("C 2 0 0\nf 1 0 Dungeon012\nK 2 a\nf 2 1\nK 3 b\nP\t1\tnew\nP\t2\tx\n");
    // a pose without bones keeps the waiting ones; a horse that is gone stays gone
#define POSE(t, skel, horse, glider) "P\t1\t" t "\tx\ty\tz\tq\ta\ts\tr\tv\t" skel "\tg\t" horse "\t" glider "\tl\t\tn\t60,0,0,0,1\n"
    put(POSE("1", "BONES", "horse1", "")), put(POSE("2", "", "~", "")), put(POSE("3", "", "~", "~"));
    IS(POSE("3", "BONES", "horse1", "~"));
    put(POSE("4", "OLD", "horse1", "wing")), put(POSE("5", "", "", "~")), put(POSE("6", "NEW", "", "wing2"));
    IS(POSE("6", "NEW", "", "wing2"));
    put(POSE("7", "", "~", ""));
    IS(POSE("7", "", "~", ""));
    // bones told from the last whole ones never take the place of those
    put(POSE("8", "WHOLE", "h,WHOLE,", "")), put(POSE("9", "*from", "h,*from,", "")), put(POSE("10", "", "~", ""));
    IS(POSE("10", "WHOLE", "h,WHOLE,", ""));
    put(POSE("11", "*one", "h,*one,", "")), put(POSE("12", "*two", "", "w,*two"));
    IS(POSE("12", "*two", "", "w,*two"));
    put(POSE("13", "WHOLE", "", "")), put(POSE("14", "*from", "", "")), put(POSE("15", "WHOLE2", "", ""));
    IS(POSE("15", "WHOLE2", "", ""));
    put("K d 01 a\nK d 02 a\nK d 01 b\nK w 1\nK w 2\n");   // each dragon its own
    IS("K d 01 b\nK d 02 a\nK w 2\n");
    // items: two authors may use the same number
    put("i o 1 7 a\ni o 2 7 b\ni o 1 7 c\ni t 1 7\ni o 1 7 d\n");
    IS("i o 1 7 c\ni o 2 7 b\ni t 1 7\ni o 1 7 d\n");

    // ten minutes of sixty enemies on a connection that takes nothing: each waits once, and every event is still there
    char line[256];
    for (int i = 0; i < 36000; i++) {
        for (int e = 0; e < 60; e++) {
            snprintf(line, sizeof line, "E %x Enemy %d %0150d\n", 0x1000 + e, i, 0);
            put(line);
        }
        if (i % 60 == 0) snprintf(line, sizeof line, "G %x %d\n", i, i), put(line);
    }
    assert(coop_outq_waiting(&q) < 60 * 200 + 600 * 20);
    const char *s = all();
    int events = 0, enemies = 0, last = -1, at, v;
    for (const char *p = s; *p; p = strchr(p, '\n') + 1) {
        if (sscanf(p, "G %x %d", &at, &v) == 2) { assert(v > last); last = v, events++; }
        else if (sscanf(p, "E %*x Enemy %d", &v) == 1) { assert(v == 35999); enemies++; }
    }
    assert(events == 600 && enemies == 60);

    // full of events: refused, never dropped in silence
    int kept = 0;
    memset(line, 'x', sizeof line), line[0] = 'G', line[1] = ' ', line[254] = '\n', line[255] = 0;
    while (coop_outq_put(&q, line, 255)) kept++;
    assert(coop_outq_waiting(&q) <= COOP_OUTQ_LIMIT && kept > 4000);
    size_t n = 0, k;
    while ((k = coop_outq_take(&q, out))) { assert(k <= COOP_OUTQ_TAKE && out[k - 1] == '\n'); n += k; }
    assert(n == (size_t)kept * 255);
    // voice is left out behind a long wait, not before
    put("@1 aa\n");
    IS("@1 aa\n");
    for (int i = 0; i < 200; i++) put(line);
    put("@1 aa\n");
    assert(!strstr(all(), "@1") && q.voice == 1);

    char b[256] = "E a 1\n?0123abcd\nD 5 k\n=00000001\n?zz\n?0000000x\nP\t1\thal", probe[COOP_PROBES][16];
    size_t have = strlen(b);
    assert(coop_take_probes(b, &have, probe) == 2 && !strcmp(probe[0], "?0123abcd") && !strcmp(probe[1], "=00000001"));
    assert(!strcmp(b, "E a 1\nD 5 k\n?zz\n?0000000x\nP\t1\thal") && have == strlen(b));
    assert(coop_take_probes(b, &have, probe) == 0 && have == strlen(b));

    int s12 = coop_place_of(0, "Dungeon012"), s13 = coop_place_of(0, "Dungeon013"), up = coop_place_of(1, ""), down = coop_place_of(2, "");
    assert(!strcmp(coop_place_text(s12), "in a shrine") && !coop_place_same(s12, s13) && coop_place_same(s12, s12));
    assert(!coop_place_same(s12, up) && coop_place_same(up, down) && coop_place_same(0, s12) && !*coop_place_text(up));
    assert(!strcmp(coop_place_text(coop_place_of(0, "MainField")), "loading") && !strcmp(coop_place_text(coop_place_of(0, "")), "in another area"));
    assert(!*coop_place_text(coop_place_of(-1, "")));
    puts("passed");
    return 0;
}
