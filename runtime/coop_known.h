// Looking things up in the lists made from the game's own files (coop_lists.h, by tools/coop/progress_lists.py).
#pragma once
#include <stdint.h>
#include <string.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "coop_lists.h"
#pragma GCC diagnostic pop

#define COMPLETE_STEP 0x4c0a63f4u   // the value of a quest's flag once it is done: the hash of "Complete"
#define COOP_COUNT(list) ((int)(sizeof(list) / sizeof *(list)))

static inline int coop_shrine_enemy(uint64_t place) {   // an enemy placed in a shrine: it is beaten for each player alone
    int from = 0, to = COOP_COUNT(kShrineEnemies);
    while (from < to) {
        int mid = (from + to) / 2;
        if (kShrineEnemies[mid] < place) from = mid + 1; else to = mid;
    }
    return from < COOP_COUNT(kShrineEnemies) && kShrineEnemies[from] == place;
}
static inline uint32_t coop_step_flag(uint32_t quest) {   // 0: it is no shared quest
    for (int i = 0; quest && i < COOP_COUNT(kQuests); i++)
        if (kQuests[i].quest == quest) return kQuests[i].flag;
    return 0;
}
// The game's pouch gives a bundle by calling itself again, for which the frame's end has no stack. So its contents are given.
static inline void coop_unbundle(const char **item, int *n) {
    for (int i = 0; i < COOP_COUNT(kBundles); i++)
        if (!strcmp(*item, kBundles[i].bundle)) {
            *n *= kBundles[i].n, *item = kBundles[i].item;
            return;
        }
}
