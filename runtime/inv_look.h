// Look mode of the inventory camera (runtime/inv_look.c): the panels go, and the pad or mouse turns, tilts, zooms and
// moves the view of Link.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// What the player changed on the shot of the open tab: radians, powers of two (1 is twice as close) and metres.
typedef struct { double yaw, pitch, zoom, pan[3]; } InvLookView;
enum { LOOK_BASE_SHOT = -1, LOOK_BASE_ITEM, LOOK_BASE_WHOLE };   // which shot the view goes on: the camera's choice, the item, all of Link

int inv_look_open(void);
void inv_look_close(void);                // the inventory closed or the camera went off; the view stays
void inv_look_view(InvLookView *out);     // also while closed: a kept view goes on
int inv_look_base(void);                  // LOOK_BASE_*, X changes it; goes with a kept view, else the camera's choice
int inv_look_compare(void);               // Y is held: Link in what he wears
int inv_look_hint(void);                  // the key hints are wanted: for some seconds after a button
// The camera's side, once per frame: where it stands and whether it shows the item's own shot.
void inv_look_camera(double yaw, double dist, int item_shot);
// The input poll's side, under its lock. can_open: the inventory camera runs and no other view has the pad. 1 while the
// pad is Look mode's; the D-pad, L, R, Plus and Minus go on to the game.
int inv_look_input(uint64_t *buttons, int32_t left[2], int32_t right[2], int can_open);
void inv_look_wheel(int notches);         // away from the player: closer
// The free pointer (menu_cursor.c), in picture heights: the left button turns, the right one moves.
void inv_look_pointer(float x, float y, int left, int right);

#ifdef __cplusplus
}
#endif
