// The ragdoll button (ragdoll.c): Link goes limp and tumbles, unhurt, and gets up on his own.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

// 1 when this build has the hook sites (game 1.2.1 and 1.4.3).
int ragdoll_available(void);
// Asks for a ragdoll (input.c, TOTK_RAGDOLL_KEY / _PAD). The game takes it within a few frames or not at all. Any
// thread.
void ragdoll_request(void);

#ifdef __cplusplus
}
#endif
