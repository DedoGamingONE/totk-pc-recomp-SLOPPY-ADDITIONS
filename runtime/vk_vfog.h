// Volumetric fog lit by the sun, the sky and the placed lights (TOTK_VFOG, percent, 0 = off). See vk_vfog.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_vfog_wanted(void);   // 1 when the density is above 0
// Records the two passes for a VK_JOB_SCENE_LATE job: j->scene the finished scene colour, j->depth the linear depth,
// j->shadow the game's shadow cascades (none: no sunlight in the fog), j->sky_cube the environment cube, j->fr the
// camera, the sun and the cascades' matrices.
void vk_vfog_exec(VkExec *ex, const VkExecJob *j);
void vk_vfog_release(void);
