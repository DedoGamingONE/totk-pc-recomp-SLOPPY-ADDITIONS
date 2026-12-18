// The port's own Descend (runtime/descend.c): aim Ascend, click the left stick, and Ascend aims down through the floor.
#pragma once
#include <stdint.h>

// At start, after the patch sets are read and before hostfn_seal (runtime/boot.c rt_boot): hooks the Ascend target
// search when the set `descend_own` is built for this game version and switched on.
void descend_init(void);

// From input_poll (runtime/input.c) with the buttons the game is about to get (libnx HidNpadButton bits): watches the
// left-stick click while Ascend aims, switches between aiming up and down, and takes the click away from the game then.
void descend_input(uint64_t *buttons);

// 1 while Ascend aims down (the menu, the log).
int descend_aiming_down(void);

// 1 when descend_init switched the port's Descend on: the built-in Descend (set `descend`) stays off then
// (ui/menu.cpp qol_apply).
int descend_own_on(void);
