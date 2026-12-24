// Moving Link by the game's own means (map_travel.c), for the teleport page (teleport.c).
#pragma once
struct Cpu;
#ifdef __cplusplus
extern "C" {
#endif

// 1 when this build has the travel, the raycast and the actor's move (game 1.2.1 and 1.4.3).
int map_travel_can_place(void);
// At the next pad read: Link to the floor nearest to y at x, z (to: the game's x, y, z). Near by he is moved at once, far
// away the game travels there as from its map. Any thread.
void map_travel_place(const float to[3]);
// The first solid face between two points, as Link's body would meet it. 0 for none. Only on the thread that reads the
// pad, with its Cpu (ov_input.c npad_states).
int map_travel_ray(struct Cpu *c, const float from[3], const float to[3], float hit[3]);
// The same with the face's normal, which always points back at the ray. Also on the thread that steps the camera
// (freecam.c freecam_hook), where the game casts its own camera's rays.
int map_travel_ray_face(struct Cpu *c, const float from[3], const float to[3], float hit[3], float normal[3]);

#ifdef __cplusplus
}
#endif
