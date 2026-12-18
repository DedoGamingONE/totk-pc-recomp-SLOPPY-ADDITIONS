// Inventory camera: shots on the inventory Link's bones with smooth transitions (runtime/inv_cam.c).
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// 1 when this build has the inventory camera's patch sites (game 1.2.1 and 1.4.3).
int inv_cam_available(void);
// Follows TOTK_INV_CAM: switches the patch set on or off. Called when the settings change (frame_rate.c).
void inv_cam_live(void);

#ifdef __cplusplus
}
#endif
