// Test switches of the co-op that need no other player's hands (coop_test.c). Those for shared things: coop_things_test.h.
#pragma once
typedef struct Cpu Cpu;
void coop_test(Cpu *c, double t);   // the game thread, every frame; t: seconds in the world
