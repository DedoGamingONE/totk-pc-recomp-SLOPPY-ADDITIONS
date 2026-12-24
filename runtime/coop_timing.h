#pragma once
#include <stdint.h>

// Track arrival variation relative to the sender's cadence. Increase the
// buffer quickly during bursts and drain it gradually when delivery settles.
typedef struct { int delay, variation; } CoopTiming;
static inline void coop_arrival(CoopTiming *t, int64_t sent, int64_t received, int reset) {
    if (reset || sent <= 0 || sent > 1000 || received < 0 || received > 1000) {
        t->delay = 90;
        t->variation = 0;
        return;
    }
    int diff = (int)(received - sent);
    if (diff < 0) diff = -diff;
    t->variation = (7 * t->variation + diff + 3) / 8;
    int target = 65 + 2 * t->variation;
    if (target > 160) target = 160;
    int step = target - t->delay;
    if (step > received / 3) step = (int)received / 3;
    if (step < -1) step = -1;
    t->delay += step;
}
