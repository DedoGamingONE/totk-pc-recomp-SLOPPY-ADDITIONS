// A player who falls stays down for half a minute, and a friend who stands by for three seconds helps them up (coop_rescue.c).
#pragma once
#include <stdint.h>
#include <string.h>

enum { RESCUE_WINDOW_MS = 30000, RESCUE_HELP_MS = 3000, RESCUE_LIFE = 12 };
#define RESCUE_NEAR_M 3.0f     // the friend is this near,
#define RESCUE_STILL_M 0.5f    // and neither moves farther than this
typedef struct {
    unsigned token;            // which fall
    int helper;                // -1: nobody there
    uint64_t began, since;     // the fall, and the help
    float down_at[3], helper_at[3];
} Rescue;

static inline float rescue_apart2(const float *a, const float *b) {
    float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return x * x + y * y + z * z;
}
// One look at a player who is down (token 0: is not); 1 when he has been helped up. down, near: where they are.
static inline int rescue_look(Rescue *r, uint64_t now, unsigned token, int helper, const float *down, const float *near) {
    const float still = RESCUE_STILL_M * RESCUE_STILL_M;
    if (!token || token != r->token) *r = (Rescue){.token = token, .helper = -1, .began = now};
    if (!token || now - r->began >= RESCUE_WINDOW_MS || helper < 0 || !(rescue_apart2(down, near) <= RESCUE_NEAR_M * RESCUE_NEAR_M)) {
        r->helper = -1;
        return 0;
    }
    if (helper != r->helper || rescue_apart2(r->helper_at, near) > still || rescue_apart2(r->down_at, down) > still) {
        r->helper = helper, r->since = now;
        memcpy(r->down_at, down, sizeof r->down_at), memcpy(r->helper_at, near, sizeof r->helper_at);
    }
    return now - r->since >= RESCUE_HELP_MS;
}

void coop_rescue_tick(int in_world);      // the game thread, every frame
int coop_rescue_fall(void);               // this Link's last blow: 1, he is down and keeps a quarter heart
unsigned coop_down_token(void);           // any thread: which fall he is down with, 0 none
unsigned coop_rescue_approval(int id);    // the hosting game: player id was helped up from this fall
int coop_rescue_seconds(void);            // how long he can still be helped
