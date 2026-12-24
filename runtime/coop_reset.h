// What the game brings back by itself. Its save has a true-or-false for each thing the map placed ("gone"), and with each a mask
// of the occasions that clear it, from the game's own GameDataList. One bit is one occasion: 0 a change of map, 1 a new day,
// 2 the options, 3 the Blood Moon, 4 and 9 a new game, 5 some new days, 6 the map's first load, 7 the timer of the Zonai
// constructs, 8 the materials' own return. Ores, fruit and plants have 336, most enemies 88, constructs 208; a cracked wall, a sky
// vine or a chest 80: only a new game brings those back. The game and the server decide alike by this file.
#pragma once
#include <stdint.h>

#define COOP_RESET_UNKNOWN 0u
#define COOP_RESET_NONE 0x80000000u   // the save has no place for it: no occasion of the game's

static inline int coop_comes_back(uint32_t resets) {
    enum { DAY = 1 << 1, BLOOD_MOON = 1 << 3, SOME_DAYS = 1 << 5, CONSTRUCTS = 1 << 7, MATERIALS = 1 << 8 };
    return (resets & (DAY | BLOOD_MOON | SOME_DAYS | CONSTRUCTS | MATERIALS)) != 0;
}
