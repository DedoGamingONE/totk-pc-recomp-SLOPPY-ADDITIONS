// Rain on the lens (TOTK_RAIN_LENS, percent, 0 = off). See vk_rain_lens.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecTarget VkExecTarget;
typedef struct VkFxDraw VkFxDraw;

int  vk_rain_lens_draw(VkExec *ex, VkFxDraw *d);   // vk_fx_hooks: asks for pass_end at the world's tonemap
void vk_rain_lens_pass_end(VkExec *ex);
void vk_rain_lens_over(VkExec *ex, const VkExecTarget *t);   // vk_dlaa.c: over the upscaler's picture, no pass open
void vk_rain_lens_release(void);
