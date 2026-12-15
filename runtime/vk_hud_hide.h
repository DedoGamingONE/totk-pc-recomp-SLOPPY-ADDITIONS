// The HUD hide (the hide key and pad combo, freecam_hide_hud, the free camera's auto-hide): a row of the pass layer's
// hook table (vk_pass.c).
#pragma once
#include "vk.h"

typedef struct VkExec VkExec;
struct VkFxDraw;

// The draw hook: marks the world's tonemap draw, and after it skips the HUD's draws while the hide is on.
int vk_hud_hide_draw(VkExec *ex, struct VkFxDraw *d);
// A chunked replay's scan, at each draw: the same mark in op order, from the fragment shader a context has translated
// for the bound program (NULL: none yet).
void vk_hud_hide_scan_draw(VkExec *s, const GfxShader *fs);
