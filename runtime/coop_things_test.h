// Shared things without a player's hands, for the co-op's tests (coop_things_test.c).
#pragma once
typedef struct Cpu Cpu;
void coop_things_test(Cpu *c, double t);          // the game thread, every frame; t: seconds in the world
int coop_things_test_made(const char *name);      // any thread: the actor just made is the test's, as if out of the pouch
