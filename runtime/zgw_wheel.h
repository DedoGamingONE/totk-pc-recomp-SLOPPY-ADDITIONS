#pragma once
#include <stdint.h>

// zgw_wheel.c: ZGW's pose menu on the ability wheel, a patch of the Mods tab (mods.c MOD_PATCH_POSE_WHEEL).
// Once per pad read, after every other gate: b the buttons the game is about to get, play 0 while the port's menu or a
// text entry has the input.
void zgw_wheel_input(uint64_t *b, int play);
