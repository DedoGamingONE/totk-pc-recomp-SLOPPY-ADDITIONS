// What the actor watcher does to one loaded actor (actor_tools.c): freeze, hide, move and delete it.
#pragma once
#include "actors.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { ACTOR_DO_FREEZE, ACTOR_DO_THAW, ACTOR_DO_HIDE, ACTOR_DO_SHOW, ACTOR_DO_DELETE, ACTOR_DO_MOVE };
int actor_tools_do(int what, ActorRef r, const float pos[3]);   // queued for the game thread; pos for a move, else NULL.
                                                                // 0 when the queue is full
int actor_tools_frozen(ActorRef r);
int actor_tools_hidden(ActorRef r);
int actor_tools_held(void);               // how many actors are frozen or hidden here
void actor_tools_release_all(void);       // wake and show them all again (the watcher switched off)
int actor_tools_is_link(ActorRef r);      // Link and what he carries are never touched

int actor_tools_command(const char *line);   // an input script's ACTOR line; 0 when it is not one
void actor_tools_guest(struct Cpu *c);       // once per game pad read (ov_input.c npad_states): does the work

#ifdef __cplusplus
}
#endif
