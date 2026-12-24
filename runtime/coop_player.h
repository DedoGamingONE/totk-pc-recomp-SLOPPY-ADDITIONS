// The players of a co-op session: what this game tells of its own Link, and what it knows of the others (coop_player.c).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "coop_netstat.h"
#include "coop_pose.h"
#ifdef __cplusplus
extern "C" {
#endif
// A player's number: 0 a hosting game, 1..3 its guests; on a server 1..4. COOP_PLAYERS: the size of a table of them.
enum { COOP_PLAYERS = 5, COOP_MAX_PLAYERS = 4, COOP_NAME = 32, COOP_SEND_MS = 50 };   // COOP_SEND_MS: the slow tick of the send loops
void coop_player_start(void);                              // once, when co-op is on
void coop_player_connected(void);                          // a connection began: the next lines say everything again
size_t coop_player_lines(char *out, size_t cap, int id);   // the network thread: this game's Link as player id; 0 nothing to say
void coop_player_line(char *line);                         // a P or W line from another game; the line is changed
void coop_player_present(void);                            // the game thread, each frame shown
// Where a player is, for the labels and the map: a kind, and for a place with coordinates of its own (a shrine) also which one
// (<< 8), so two players in the same shrine count as together. UNKNOWN: not said (an older build, or before the first world).
enum { COOP_PLACE_UNKNOWN, COOP_PLACE_SURFACE, COOP_PLACE_DEPTHS, COOP_PLACE_SHRINE, COOP_PLACE_LOADING, COOP_PLACE_OTHER };
static inline int coop_place_overworld(int p) { return (p & 255) == COOP_PLACE_SURFACE || (p & 255) == COOP_PLACE_DEPTHS; }
// Do positions of the two mean the same map? Unknown counts as yes, as before places were sent.
static inline int coop_place_same(int a, int b) { return !a || !b || a == b || (coop_place_overworld(a) && coop_place_overworld(b)); }
static inline const char *coop_place_text(int p) {   // "" where the distance says it
    int k = p & 255;
    return k == COOP_PLACE_SHRINE ? "in a shrine" : k == COOP_PLACE_LOADING ? "loading" : k == COOP_PLACE_OTHER ? "in another area" : "";
}
// ground: coop_ground.h's (0 not the overworld, 1 the surface and sky, 2 the Depths, -1 not known); map: the game's name of
// the loaded map, "" not known. A loading screen has no ground either, but still the overworld's name.
static inline int coop_place_of(int ground, const char *map) {
    if (ground > 0) return ground == 2 ? COOP_PLACE_DEPTHS : COOP_PLACE_SURFACE;
    if (ground < 0) return COOP_PLACE_UNKNOWN;
    if (!map[0]) return COOP_PLACE_OTHER;
    if (!strcmp(map, "MainField") || !strcmp(map, "MinusField") || !strcmp(map, "TitleScene")) return COOP_PLACE_LOADING;
    unsigned h = 2166136261u;
    for (const char *s = map; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    int shrine = !strncmp(map, "Dungeon", 7) && map[7] >= '0' && map[7] <= '9';
    return (int)((h >> 9) << 8) | (shrine ? COOP_PLACE_SHRINE : COOP_PLACE_OTHER);
}
// Teams (TOTK_COOP_TEAM): 0 none. Team mates cannot hurt each other in duels, wear the team's colour on their names and on the
// map, and have a chat channel of their own. Every game tells the others its own team.
int coop_player_team(int id);            // this game's own id: its own
int coop_team_mate(int id);              // another player of this game's own team
const char *coop_team_name(int team);    // "" none
uint32_t coop_team_color(int team);      // as the overlay draws (0xAABBGGRR), 0 none
int coop_place(int id);                  // coop_places.c: player id's (this game's own id: its own)
int coop_place_entrance(int id, float p[3]);   // where another player went into a shrine or the like; 0 not known
int coop_own_map_pos(float p[3]);        // where the map shows this game's Link: in a shrine, where he went in; 0 not known
// One player as the labels, the map and the others' game rules see them; dist is from this Link, negative when it means nothing.
typedef struct { char name[COOP_NAME]; float feet[3], dist; int id; uint32_t color; int life, maximum, dying, stale, stamina_cap, mod_diff, rescue, emote;
    unsigned down, approval; int teleport; float teleport_t; CoopNet net;
    int held;                           // their world stands still for a cutscene or the like (coop_world_held)
    int team, place, same_map;          // coop_place; do feet and dist mean anything here (dist -1 when not)
    int on_map; float map_pos[3]; // where the map shows them (in a shrine: where they went in)
} CoopTag;
unsigned coop_down_token(void);
unsigned coop_rescue_approval(int id);
int coop_rescue_seconds(void);
uint32_t coop_patch_signature(void);
const char *coop_join_error(void);
int coop_player_tags(CoopTag *out, int max);
int coop_player_seen(int id);   // heard from in the last seconds
// Where player id is shown and what they play right now; 0 when nothing came for a moment (a strike is judged by it).
int coop_player_peer(int id, char name[COOP_NAME], float pos[3], float rot[4], char anim[64], float *frame);
// Teleport effect: this game's own Link while it plays (coop_places.c; displayed and sent in the pose line).
int coop_teleport_fx(float feet[3], float *age);   // 1 while playing, Link's feet and seconds since start
int coop_teleport_flag(void);                      // 1 while the pose line should carry the teleport flag
// Another player's bodies as they are shown now, for their actors in this game (coop_figures.c). All of one player's are of the
// same moment. bone: rotation (x, y, z, w) and place in metres, to its parent bone.
typedef struct { float pos[3], rot[4]; int bones; float bone[LINK_BONES][7]; } CoopBody;
typedef struct { CoopBody body; CoopLooks looks; PoseGear gear; } CoopFigure;
typedef struct { CoopBody body; CoopHorseLook look; } CoopHorse;
typedef struct { CoopBody body; char hung[32]; float hang[12]; } CoopGlider;
int coop_player_figure(int id, CoopFigure *out);
int coop_player_horse(int id, CoopHorse *out);
int coop_player_glider(int id, CoopGlider *out);
// The game thread, each tick: this game's horse and open glider as they are; skeleton: the game's own entries, 0x60 bytes a
// bone. look, pos NULL: none.
void coop_player_set_horse(const CoopHorseLook *look, const float pos[3], const float rot[9], const uint8_t *skeleton);
void coop_player_set_glider(const float pos[3], const float rot[9], const uint8_t *skeleton, int bones, const char *hung, const float hang[12]);
int coop_battery_own(float out[2]);   // coop_figures.c: Link's battery as shown (energy left, most); 0 none
// coop_session.c: this game's connection to the session, for the HUD label (coop_minimap.c); *players = the players in
// the session, this one included (0 when not known).
enum { COOP_NET_NONE, COOP_NET_OFFLINE, COOP_NET_CONNECTING, COOP_NET_ONLINE };
int coop_net_state(int *players);
int coop_link_status(int id, char *out, size_t cap);
CoopNet coop_net_own(void);          // coop_link.c: this game's connection to the room
CoopNet coop_net_guest(int id);      // coop_link.c: the host's own measurement of a guest
int coop_player_net(int id, char name[COOP_NAME], CoopNet *net);   // 1: another player heard from in the last 10 s
// One player's part of the connection details (coop_link.c): what this game sees of them, over the last whole second.
// updates: pose lines that came; gap_ms: the longest wait between two; late_ms: how much later the newest came than the fastest
// one this session (a growing number: they queue somewhere on the way); delay_ms: how far behind they are shown on purpose;
// fps, wait_kb: their own game's (-1 an older build); pass_ms: the longest their network thread was held up by the game in a second;
// menu: a game menu is open there.
typedef struct { int updates, gap_ms, late_ms, delay_ms, fps, wait_kb, pass_ms, menu; } CoopSeen;
int coop_player_seen_stats(int id, CoopSeen *out);   // 0: not heard from in the last 10 s
void coop_player_own_state(int kb, int pass_ms, int menu);   // this game's part of that, told to the others
int coop_player_fps(void);                           // this game's frames in the last whole second
// The connection details (coop_link.c). Player id's row; in_kbs .. voice only where this game has the connection itself (direct:
// the host its guests', a guest its own as id = this game's), in KB a second, KB, and counts a second.
typedef struct { char name[COOP_NAME]; int self, direct, fps, in_kbs, out_kbs, waiting_kb, replaced, voice, tcp_ms, resent_kb, pass_ms, menu;
    CoopNet net; CoopSeen seen; } CoopDiag;
int coop_diag(int id, CoopDiag *out);
void coop_diag_advice(int id, const CoopDiag *d, char *out, size_t cap);   // the likeliest cause of a delay, "" none
size_t coop_diag_report(char *out, size_t cap);                          // everything as text, to paste into a chat
void coop_mods_hash_str(char out[16]);
// Full-map player labels (coop_minimap.c -> ui/coop_menu.cpp): screen offset in 1920x1080 center-origin UI pixels (+y up).
typedef struct { char name[COOP_NAME + 24]; float dx_ui, dy_ui; uint32_t rgba, color; int marker, shrine; } CoopMapLabel;
int coop_map_labels(CoopMapLabel *out, int max);
#ifdef __cplusplus
}
#endif
