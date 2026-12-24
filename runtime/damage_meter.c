// Damage a second dealt to enemies: the life every enemy near Link lost, added up over a fight and divided by the time
// from its first hit to its last. It reads life, not hits, so what an enemy loses to fire, a fall, a sage or another enemy
// counts too, and life past zero does not. The time is the game's: a paused game does not lower the number, and slow
// motion does not either. A fight ends FIGHT_S after its last hit. One thread (the overlay's) uses it.
#include "damage_meter.h"

#include <string.h>

#define FIGHT_S 5.0
#define SHORTEST_S 1.0   // a single hit counts as one second of fighting, not as an endless rate

static struct { ActorRef ref; int hp; double seen; } was[256];
static double first, last, total, clock_now;
static int hits, last_hit, fighting;

void damage_meter_step(const ActorInfo *enemies, int n, double now) {
    if (now < clock_now || now < 0) {   // another save was loaded
        memset(was, 0, sizeof was);
        fighting = 0;
    }
    clock_now = now;
    if (fighting && now - last > FIGHT_S) fighting = 0;
    for (int i = 0; i < n; i++) {
        const ActorInfo *e = &enemies[i];
        int at = -1, oldest = 0;
        for (int k = 0; k < 256 && at < 0; k++) {
            if (was[k].ref.id == e->ref.id && was[k].ref.slot == e->ref.slot && was[k].seen > 0) at = k;
            else if (was[k].seen < was[oldest].seen) oldest = k;
        }
        if (at >= 0 && e->hp < was[at].hp) {
            if (!fighting) fighting = 1, first = now, total = 0, hits = 0;
            last = now, last_hit = was[at].hp - e->hp;
            total += last_hit, hits++;
        }
        if (at < 0) at = oldest, was[at].ref = e->ref;
        was[at].hp = e->hp, was[at].seen = now > 0 ? now : 1e-6;
    }
}

int damage_meter_get(DamageMeter *out) {
    if (!fighting) return 0;
    double s = last - first;
    *out = (DamageMeter){total / (s < SHORTEST_S ? SHORTEST_S : s), total, s, hits, last_hit, clock_now - last};
    return 1;
}
