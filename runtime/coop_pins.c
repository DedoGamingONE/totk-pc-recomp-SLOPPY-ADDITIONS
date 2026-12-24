// Pinned places, kept in a small table by the actor's address. Asked for every actor of the game each frame, on several threads: with
// nothing pinned the whole cost is one load, else a few.
#include "coop_pins.h"

#include <string.h>

#include "coop_actors.h"

enum { ROOM = 256, NEXT = 8 };   // an actor is in one of the NEXT places from its own
#define HOLDS_S 0.25
static struct { uint64_t actor; double at; float place[12]; } pin[ROOM];
static PlatMutex lock = PLAT_MUTEX_INIT;
static int any;
static double last;

static unsigned first(uint64_t actor) { return (unsigned)((actor >> 4) * 0x9e3779b97f4a7c15ull >> 56); }

void coop_pin(uint64_t actor, const float pos[3], const float turn[9]) {
    double now = coop_now();
    int at = -1;
    if (!actor) return;
    plat_mutex_lock(&lock);
    for (unsigned i = 0; i < NEXT; i++) {
        int k = (int)((first(actor) + i) % ROOM);
        if (pin[k].actor == actor) { at = k; break; }
        if (at < 0 && (!pin[k].actor || now - pin[k].at > HOLDS_S || now < pin[k].at)) at = k;
    }
    if (at >= 0) {
        for (int row = 0; row < 3; row++) memcpy(pin[at].place + 4 * row, turn + 3 * row, 12), pin[at].place[4 * row + 3] = pos[row];
        pin[at].at = last = now;
        __atomic_store_n(&pin[at].actor, actor, __ATOMIC_RELAXED);
        __atomic_store_n(&any, 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&lock);
}
void coop_pins_tick(void) {
    double now = coop_now();
    if (!any || (now >= last && now - last < 1)) return;
    plat_mutex_lock(&lock);
    __atomic_store_n(&any, 0, __ATOMIC_RELEASE);
    for (int k = 0; k < ROOM; k++) __atomic_store_n(&pin[k].actor, 0, __ATOMIC_RELAXED);
    plat_mutex_unlock(&lock);
}
static int find(uint64_t actor) {
    if (!__atomic_load_n(&any, __ATOMIC_ACQUIRE) || !actor) return -1;
    for (unsigned i = 0; i < NEXT; i++) {
        int k = (int)((first(actor) + i) % ROOM);
        if (__atomic_load_n(&pin[k].actor, __ATOMIC_RELAXED) == actor) return k;
    }
    return -1;
}
int coop_pose_pinned(uint64_t actor) { return find(actor) >= 0; }
void coop_pose_override(uint64_t actor, uint64_t place) {
    int k = find(actor);
    float m[12];
    if (k < 0 || !place) return;
    plat_mutex_lock(&lock);
    int good = pin[k].actor == actor && coop_now() - pin[k].at < HOLDS_S;
    if (good) memcpy(m, pin[k].place, sizeof m);
    plat_mutex_unlock(&lock);
    if (good) coop_put(place, m, sizeof m);
}
