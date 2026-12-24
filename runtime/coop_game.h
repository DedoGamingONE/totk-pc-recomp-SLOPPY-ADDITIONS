// What the co-op files need to know of the game: Link as he is now (player_read.c), his flags, and what the parts of co-op
// tell each other about the world. What the rest of the runtime calls in co-op is in coop_core.h.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "game_flags.h"
#include "host.h"

int game_player_pos(float xyz[3]);                         // the player's position (x east, y up, z south, metres) while
                                                           // a world is loaded, 1 when read; guest reads that cannot
                                                           // fault, any thread (frame_rate.c player_pos)
int game_player_pose(float xyz[3], float *yaw);            // the same with the way Link faces (radians from +z towards +x;
                                                           // NAN when unreadable)
uint64_t game_player_actor(void);                          // the Player actor's guest address, 0 when none (anim_probe.c)
// ZGW on the other players' figures (coop_figures.c): which figure's part an actor is (-1 none), and that player's own value for
// one of ZGW's animation keys ("ZGW_Skin_Frame", "ZGW_Eye", ..); and where a weapon on a figure sits, as that player has it.
int coop_figure_part(uint64_t actor);
int coop_figure_zgw(int part, const char *key, float *out);
int coop_peer_placement_vector(uint64_t obj, uint64_t owner, int rotation, float out[3], int *peer_out);
int game_player_anim(char *out, size_t cap, float *frame);   // the animation Link plays and its frame (1.4.3), 1 when read
int game_player_anim_layers(char out[][64], int max);       // frame_rate.c: every layer's animation (1.4.3)
int game_player_gear_state(int st[3], float *charge, int *nocked);
int game_player_zonai(int zon[2]);   // player_read.c (PROP-010): Zonai device fused to weapon / shield switched on
int game_player_skeleton(uint8_t out[127][0x60]);           // Link's bones as they are now, in kLinkBones' order
// Link's pose as the game finished it, with his place and the time of that frame.
typedef struct { uint64_t at; uint32_t number; int placed; float pos[3], rot[9]; uint8_t bone[127][0x60]; } GamePose;
void game_player_pose_note(void);                   // the game thread, each tick
void game_player_pose_capture(uint64_t model);      // the world-calc hooks (job threads), every model
int game_player_finished(GamePose *out);            // any thread: 0 when none is recent
extern const char *const kLinkBones[127];
int game_skeleton_map(uint64_t skel, int16_t map[127]);   // player_read.c: Link's bones in a skeleton, by name
// Link's life in quarter hearts (1.4.3; max from PlayerStatus.MaxLife), 1 when read; and written (1 when done).
int game_player_life(int *quarters, int *max_quarters);
int game_player_life_set(int quarters);
int game_player_life_force(int quarters);   // without comparing it with the save's copy first: only for his death
int game_player_life_loose(int *quarters);  // read without that comparison
#include "coop_progress.h"
#include "coop_rewards.h"
// coop_minimap.c: the game built its map layout (icons: its icon builder, screen: the map screen), and a frame of it
void coop_minimap_made(Cpu *c, uint64_t icons, uint64_t heap, uint64_t screen);
void coop_minimap_frame(Cpu *c, uint64_t icons);
// coop_drops.c: what holds ores, by an object's name (0: nothing); and what the game just made such an object give
enum { COOP_ORE_DEPOSIT = 1, COOP_ORE_BOULDER };
int coop_mining_kind(const char *object);
void coop_ore_dropped(uint64_t object, const char *item, int n);                 // on the ground now (coop.c)
void coop_ore_reserved(uint64_t object, const char *item, int n, int first);     // hidden in it; first: forget the last lot (coop.c)
uint64_t game_player_life_addr(void);                     // where that life word is, 0 not found
int game_player_equip(char out[5][64]);                    // weapon, shield, bow, what is fused to the first two, by actor name
int game_player_armor(char out[3][48], uint8_t dye[3]);                   // what Link wears now: head, upper, lower (1.4.3)
int game_player_place(float pos[3], float rot[9]);        // his place and whole rotation (3x3, rows; columns right, up, forward)
// coop_view.c: which way on the window a place is from its middle, as a part of its width and height; the length means nothing.
int coop_view_way(const float world[3], float out[2]);
// coop_view.c: is something of the scene in front of these places? One frame or two behind; 0 while not known. Asked every frame.
void coop_view_hidden(const float (*world)[3], int n, uint8_t *hidden);
