// The port's own displays over the game's screen (ui/game_hud.cpp): enemy health, damage a second, stamina, durability
// and the actor watcher's marker.
#pragma once
#include "actors.h"
#include "ui/menu.h"

bool game_hud_live(void);                            // one of them is on and the game is showing its world
void game_hud_draw(const MenuTarget *t, float scale);
void game_hud_mark(const ActorRef *r);               // the actor the watcher follows on the screen; null none
const char *game_hud_actor_name(const char *actor);  // the name the game shows for it, or its own
