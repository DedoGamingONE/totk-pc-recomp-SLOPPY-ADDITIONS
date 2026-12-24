// Zonai devices, on and off in every game (coop_devices.c).
#pragma once
#include "coop_body.h"
void coop_devices_line(const char *line);        // the network: a v line
void coop_devices_tick(Cpu *c, double now);
void coop_devices_switch(Cpu *c, uint64_t actor, int on);   // by the game's message, from this game's Link
int coop_devices_driven(uint64_t build);         // the game thread: this player steers it by a part of its own
// The hooks (coop_hooks.c), any thread: a switch message has reached a device; the game has switched one (the bits its cause leaves);
// and whether a device is not this player's to feed.
void coop_dev_msg(uint64_t actor, uint32_t type, uint32_t sender);
void coop_dev_switched(uint64_t actor, int asked, int on, uint8_t message, uint8_t message2, uint8_t gear);
int coop_dev_free(uint64_t actor);
