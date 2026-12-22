// Armour preview (runtime/armor_preview.c): the armour piece under the inventory's cursor, or the row picked in the
// armour browser, shown on the inventory's Link without being equipped (TOTK_ARMOR_PREVIEW).
#pragma once
#include <stdint.h>

#include "armor_sets.h"

#ifdef __cplusplus
extern "C" {
#endif

// The armour tab, once per frame while the inventory is up (inv_cam.c): the doll and the piece under the cursor, "" none,
// with its place in the armour list: two copies of a piece can have different dyes.
void armor_preview_hover(uint64_t doll, int part, const char *actor, int entry);
// The armour browser while its rows cover the grid (ui/menu.cpp): the picked pieces, "" leaves a part as worn.
void armor_preview_rows(const char names[ARMOR_PARTS][ARMOR_ACTOR]);
// The part the camera should show for the rows' pick: ARMOR_*, -1 while no rows are up, ARMOR_PARTS for a whole set.
int armor_preview_row_part(void);
int armor_preview_held(void);   // the doll has a piece on for show

#ifdef __cplusplus
}
#endif

// ---- The game's half, called on the main thread between frames (armor_sets.c host_frame)
struct Cpu;
typedef struct { uint64_t equip, eu_reread; } ArmorPreviewGame;   // guest addresses
typedef struct {
    char actor[ARMOR_ACTOR];   // "" as worn
    int entry;                 // its place in the armour list, -1 not known (the browser's rows)
    int dye;                   // the game's dye number, ARMOR_DYE_NONE undyed
} ArmorPick;
#define ARMOR_DYE_NONE (-1)
int armor_preview_due(ArmorPick want[ARMOR_PARTS]);   // 1: something has to change on the doll this frame, to `want`
// want: what armor_preview_due gave, with the entries and dyes filled in and the pieces Link wears taken out.
void armor_preview_apply(struct Cpu *c, const ArmorPreviewGame *g, const ArmorPick want[ARMOR_PARTS]);
