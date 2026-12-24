// How good the connections of the session are (coop_link.c). What the menu shows of it: coop_player.h.
#pragma once
#include <stdint.h>

void coop_link_start(int id);                  // a connection began: to player id, or a joining game's own (0)
int coop_link_probe(int id, char buf[16]);     // once a second: a line to send there; its length
void coop_link_reply(int id, const char *line);   // it came back
void coop_link_held(uint64_t since_ms);        // a network thread was busy with one thing since then
void coop_link_second(void);                   // once a second, the sending thread
