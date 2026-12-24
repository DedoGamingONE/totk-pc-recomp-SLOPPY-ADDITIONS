#include "coop_clocks.h"

#include <math.h>

#include "coop_player.h"

#define BEHIND_S 0.1       // what a line may be late without being missed
#define LATE_MOST_S 0.25   // and that much more while they come unevenly
static struct { double low[2], high[2], since, late; } clocks[COOP_PLAYERS];   // of this while and the one before

void coop_clock_sent(int id, double sent, double came) {
    double d = came - sent;
    if (id < 0 || id >= COOP_PLAYERS) return;
    if (clocks[id].since == 0 || came - clocks[id].since > 10 || fabs(d - clocks[id].low[0]) > 30)
        clocks[id].low[0] = clocks[id].low[1] = clocks[id].high[0] = clocks[id].high[1] = d, clocks[id].late = 0, clocks[id].since = came;
    if (came - clocks[id].since > 3) {
        clocks[id].low[1] = clocks[id].low[0], clocks[id].high[1] = clocks[id].high[0], clocks[id].low[0] = clocks[id].high[0] = d, clocks[id].since = came;
    }
    if (d < clocks[id].low[0]) clocks[id].low[0] = d;
    if (d > clocks[id].high[0]) clocks[id].high[0] = d;
}
double coop_clock_shown(int id, double now) {
    return id < 0 || id >= COOP_PLAYERS ? now : now - fmin(clocks[id].low[0], clocks[id].low[1]) - BEHIND_S - clocks[id].late;
}
void coop_clocks_run(double now) {   // the lateness never jumps, or what is shown would
    static double was;
    double step = fmin(fmax(now - was, 0), 0.1);
    was = now;
    for (int id = 0; id < COOP_PLAYERS; id++) {
        double spread = fmax(clocks[id].high[0], clocks[id].high[1]) - fmin(clocks[id].low[0], clocks[id].low[1]);
        double want = fmin(fmax(spread - 0.05, 0), LATE_MOST_S);
        clocks[id].late += fmax(-0.05 * step, fmin(0.3 * step, want - clocks[id].late));
    }
}
