// Haze (TOTK_HAZE, percent, 0 = off). See vk_haze.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_haze_wanted(void);   // 1 when the strength is above 0
// Records the pass for a VK_JOB_SCENE_LATE job: j->scene the finished scene colour, j->depth the linear depth,
// j->sky_cube the game's environment cube (no haze without it), j->view the world-to-view rows, pc[0..2] the
// projection scales and the far plane.
void vk_haze_exec(VkExec *ex, const VkExecJob *j);
void vk_haze_release(void);
