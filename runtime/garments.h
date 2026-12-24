#pragma once
#include <stdatomic.h>
#include <stdint.h>

void garment_init(_Atomic uint64_t *step);
void garment_toggle(int enabled);
void garment_loose_set(float percent);    // TOTK_CLOTH_LOOSE, 0 to 100
float garment_loose(uint64_t context);    // 0 to 1 for this cloth: 0 for hair, bodies and trinkets, and under the flowing garments
int garment_flowing(uint64_t context);   // the flowing garments drive this cloth (x1 of the simulate operator)
void cloth_fixed_init(void);              // cloth_fixed.c
uint64_t frame_player_actor(void);
int frame_cloth_ready(void);
int frame_cloth_draw(uint64_t batch, const uint8_t *v, unsigned count, const uint8_t *bones, unsigned matrices,
                     const uint8_t *normal, unsigned stride, uint8_t *(*reserve)(void *, unsigned), void *context);
