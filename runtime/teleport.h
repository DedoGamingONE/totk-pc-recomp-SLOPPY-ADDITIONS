// Teleport by coordinates and named places (teleport.c). Coordinates here are the ones the game shows under the minimap:
// east, north, height (the game's own axes: x, -z, y - TP_HEIGHT_ZERO).
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#define TP_HEIGHT_ZERO 105.5f   // the world height the minimap calls 0
enum { TP_PLACES = 200, TP_NAME = 48 };
typedef struct { float at[3]; char name[TP_NAME]; } TpPlace;

// 1 when this build can move Link (map_travel.c has the calls; game 1.2.1 and 1.4.3).
int teleport_supported(void);
// Where Link stands, in the minimap's numbers. 0 while no save is loaded.
int teleport_here(float at[3]);
// Sends Link there, at once when it is near and with the game's own travel when it is far. He lands on the floor nearest
// to the height. 0 when it was refused, with a line on the picture. Any thread.
int teleport_to(const float at[3]);
// Back to where he was before the last teleport_to; 0 when there is none.
int teleport_back(void);
int teleport_can_go_back(void);

// The named places, kept in teleports.txt next to totk.exe.
int teleport_count(void);
int teleport_get(int i, TpPlace *out);
int teleport_add(const float at[3], const char *name);   // name NULL or "": "Place N". The new one's index, -1 when full
int teleport_rename(int i, const char *name);
int teleport_delete(int i);

#ifdef __cplusplus
}
#endif
