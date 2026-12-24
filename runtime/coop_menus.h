// Menus in a co-op session: the world and the picture go on behind them (coop_menus.c).
#pragma once
#include "host.h"

int coop_world_held(void);       // any thread: enemies do not fight here now: an event, a cutscene, an item shown, a loading screen
int coop_menu_open(void);        // any thread: a menu has taken this player's controller (inventory, map, a strip, ..)
void coop_menus_frame(void);     // the game thread, each frame: the picture behind an open menu stays the live one

// The hooks (coop_hooks.c), all in Link's own update, which the plain game stops while a menu is open:
void coop_menus_held(Cpu *c);    // main+0xf24028, `str x21, [x8]`: the buttons he holds this frame
void coop_menus_throw(Cpu *c);   // the calls of main+0x1d025e0(actor): can he take up a material to throw?
void coop_menus_box(Cpu *c);     // main+0x4c8d2c, `orr w10, w10, #4`: asks for his unused thrown material to be put away
void coop_menus_picked(Cpu *c);  // main+0x446040, `bl main+0x45b178`: what was picked in a strip reaches him
