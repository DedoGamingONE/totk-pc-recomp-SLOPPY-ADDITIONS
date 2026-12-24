// Each player's clock against this game's, for what they send with the time it was so (coop_clocks.c). In seconds, all on the game
// thread. The quickest lines of the last seconds were hardly delayed: from them the clocks' difference is taken.
#pragma once
void coop_clock_sent(int id, double sent, double came);   // a line of theirs: their clock then, and ours when it came
double coop_clock_shown(int id, double now);              // the moment of theirs to show now, a little in the past
void coop_clocks_run(double now);                         // every frame
