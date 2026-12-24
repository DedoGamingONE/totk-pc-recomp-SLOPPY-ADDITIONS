// Inventory camera: shots on the inventory Link's bones with smooth transitions (runtime/inv_cam.c).
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 1 when this build has the inventory camera's patch sites (game 1.2.1 and 1.4.3).
int inv_cam_available(void);
uint64_t inv_doll(void);   // the inventory Link's actor now, 0 without one
int inv_armor_tab(void);
struct Cpu;
// The actor name of the armour piece in a pouch slot, 0 when it has none. On the game's thread; keeps every register.
int inv_armor_name(struct Cpu *c, int32_t index, char name[64]);
int inv_armor_rows(void);
int inv_armor_pins(void);   // the armour tab's grid takes ZL to pin the piece Link tries on (armor_preview.c)
int inv_armor_action(void);
int inv_armor_query(char out[64]);
void inv_armor_keys(uint8_t *down);
void inv_armor_input(uint64_t *buttons, int32_t stick[2]);
// Follows TOTK_INV_CAM: switches the patch set on or off. Called when the settings change (frame_rate.c).
void inv_cam_live(void);

#ifdef __cplusplus
}
#endif
