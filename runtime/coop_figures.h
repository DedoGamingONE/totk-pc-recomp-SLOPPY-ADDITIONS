// The other players in this game: a figure of each (coop_figures.c), and the horse and the glider they have out (coop_mounts.c).
#pragma once
#include <stdint.h>
typedef struct Cpu Cpu;

void coop_figures_tick(Cpu *c, double t);      // the game thread, each frame: everyone's

// Any thread.
uint64_t coop_figure_of(int player);           // that player's figure, 0 none
int coop_figure_player(uint64_t actor);        // whose figure this is, -1 nobody's
int coop_figure_holds(uint64_t actor);         // it, or what is fused to it, is or was a figure's: no loot for this player
void coop_figure_burst(int player, int shield, int reason, const char *name);   // what is fused to their weapon or shield went off

void coop_figure_nock(Cpu *c, uint64_t figure);   // the game thread: a plain arrow on its string
