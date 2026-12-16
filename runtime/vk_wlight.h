// Placed lights (TOTK_WORLD_LIGHTS): up to four point lights the player sets down in the world. See vk_wlight.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_wlight_wanted(void);   // 1 when the setting is on and a light is placed
// Records the pass for a VK_JOB_SCENE_FX job: j->scene the lit scene colour, j->depth the linear depth, j->albedo,
// j->normal and j->obj_id the G-buffer, j->fr the camera.
void vk_wlight_exec(VkExec *ex, const VkExecJob *j);
void vk_wlight_release(void);
// input.c, on a fresh press of TOTK_WORLD_LIGHT_KEY or TOTK_WORLD_LIGHT_PAD: sets a light down above the player (at
// the free camera while that is on), or takes away the one standing there.
void vk_wlight_hotkey(void);
void vk_wlight_clear(void);    // the menu's button: takes all lights away
int  vk_wlight_count(void);
