// What the world around Link is like right now, for effects that follow it (vk_particles.c): the time of day, the
// weather, a cave overhead, and whether the game stands still in a menu. See world_state.c.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The game's weather types (world_env.c names the enum's place in the game)
enum { WS_WEATHER_UNKNOWN = -1, WS_CLEAR, WS_CLOUDY, WS_RAIN, WS_HEAVY_RAIN, WS_SNOW, WS_HEAVY_SNOW, WS_THUNDERSTORM,
       WS_THUNDER_RAIN, WS_SUNSHOWER, WS_CAVE_RAIN, WS_SUPER_HEAVY_SNOW };

typedef struct {
    int ok;             // a save is loaded and Link stands in it; 0: the rest is not known
    float hour;         // 0..24
    int weather;        // WS_*: at the camera's layer (sky, ground, Depths, cave)
    float cave;         // 0 in the open .. 1 deep in a cave: the share the game's cave weather has
    float player[3];    // Link's feet, world (m)
    int covered;        // the inventory, the map or a loading screen has the picture
    int paused;         // the day's clock and the game stand still in a menu
} WorldState;

void world_state_poll(void);              // game thread, once per pad read (ov_input.c npad_states)
int  world_state_get(WorldState *out);    // any thread; returns out->ok

#ifdef __cplusplus
}
#endif
