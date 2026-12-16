// Light beams from the game's shadow maps (TOTK_LIGHT_BEAMS, percent, 0 = off). See vk_beams.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_beams_wanted(void);   // 1 when the strength is above 0
// Records the two passes for a VK_JOB_SCENE_LATE job: j->scene the finished scene colour, j->depth the linear depth,
// j->shadow the game's shadow cascades with shadow_m their matrices and splits, j->sky_cube the environment cube,
// j->view the world-to-view rows, pc[0..2] the projection scales and the far plane, pc[4..6] the sun's direction.
void vk_beams_exec(VkExec *ex, const VkExecJob *j);
void vk_beams_release(void);
