// Eye light (TOTK_EYE_LIGHT): a catchlight and a light floor for characters' eyes. See vk_eyelight.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_eyelight_wanted(void);   // 1 when the setting is above 0 or its debug view is on
// Records the pass for a VK_JOB_SCENE_FX job: j->scene the lit scene colour, j->depth the linear depth, j->albedo and
// j->obj_id the G-buffer, j->fr the camera.
void vk_eyelight_exec(VkExec *ex, const VkExecJob *j);
void vk_eyelight_release(void);
