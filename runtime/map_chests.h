// ZGW chests on the game's map (map_chests.c, setting MAP_ZGW_CHESTS).
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float x, y;   // on the map's 1920 x 1080 layout: from its centre, +y up
} MapChestDot;

int map_chests_available(void);                  // ZGW is on and the companion has written the chest list (menu row)
void map_chests_poll(void);                      // input thread, each pad read: the map's state and the opened chests
int map_chests_dots(MapChestDot *out, int max);  // the opened chests to draw now; 0 while the world map is not open
int map_chests_live(void);                       // the world map is open with the setting on: the overlay has a frame

#ifdef __cplusplus
}
#endif
