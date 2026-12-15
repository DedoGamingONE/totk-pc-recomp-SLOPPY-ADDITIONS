// Sun shafts (TOTK_SUN_SHAFTS, percent strength, 0 = off): runtime/vk_shafts.c.
#pragma once
#include "vk.h"

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_shafts_wanted(void);   // 1 when the strength is above 0 (or the debug view is on)
// Records the three passes for a VK_JOB_SCENE_LATE job: j->scene the finished scene colour, j->depth the linear depth,
// pc[0..2] the projection scales and the far plane, pc[4..6] the view-space direction toward the sun.
void vk_shafts_exec(VkExec *ex, const VkExecJob *j);
void vk_shafts_release(void);
