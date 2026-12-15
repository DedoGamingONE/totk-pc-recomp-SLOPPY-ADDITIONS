// Photo-Mode HDR Bokeh Depth of Field (Milestone 2 — runtime/vk_dof.c).
// Runs in VK_JOB_SCENE_FX (pre-tonemap HDR linear space) when enabled in Camera tab.
#pragma once
#include "vk.h"

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_dof_wanted(void);     // live check: 1 when DoF should run this frame (off / freecam / always)
int  vk_dof_any_enabled(void); // 1 when TOTK_DOF_ENABLE != off (so scene buffer gets STORAGE_BIT)
void vk_dof_exec(VkExec *ex, const VkExecJob *j);
void vk_dof_release(void);
// The distance at the centre of the frame in metres (0.5..200), as the last DoF pass measured it (manual focus too);
// 0 when the pass is off or has not run in the last second. The menu's Measure focus row sets the manual focus to it.
float vk_dof_center_dist(void);
// Measure and lock: sets TOTK_DOF_FOCUS_DIST to vk_dof_center_dist() and TOTK_DOF_FOCUS_MODE to manual. Returns the
// distance set, 0 when nothing was measured (nothing changed). The caller writes totk.ini.
float vk_dof_measure_lock(void);
// The hotkey's action (TOTK_DOF_MEASURE_KEY / _PAD, input.c): measure and lock, save, and a toast with the result.
void vk_dof_measure_hotkey(void);
