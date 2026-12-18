// World time and weather (world_env.c): the Cheats tab's World group.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

struct Cpu;
int world_env_supported(void);          // 1 on a game version whose world manager addresses are known (1.2.1, 1.4.3)
void world_env_guest(struct Cpu *c);    // once per game pad read (ov_input.c npad_states): applies the settings

#ifdef __cplusplus
}
#endif
