// Damage a second dealt to enemies (damage_meter.c), for the damage counter on the screen.
#pragma once
#include "actors.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double per_second, total, seconds;   // of this fight, up to its last hit
    int hits, last_hit;
    double since;                        // game seconds since the last hit
} DamageMeter;
void damage_meter_step(const ActorInfo *enemies, int n, double now);   // the same reads actors_enemies gives; now: its seconds
int damage_meter_get(DamageMeter *out);   // 0 when no fight is on

#ifdef __cplusplus
}
#endif
