// This game's part in a session: whether it hosts or joined, and its connection (coop_session.c). Its number and who leads the
// clock and the weather: coop_actors.h.
#pragma once
struct CoopFlow_;

void coop_session_start(int role);         // once; 1 hosts, 2 joins
int coop_role(void);                       // that, 0 while co-op is off
void coop_line(char *line);                // coop.c, the network: a line from another player, for whichever part it is
int coop_session_flow(struct CoopFlow_ *out);   // the traffic of a joining game's connection; 0: none
