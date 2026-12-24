// What one game tells the others of its player, and the lines that say it: P (how they stand now, many times a second) and
// W (what they look like, when it changes). Only text and numbers: nothing here reads the game, a clock or a connection.
// The fields are listed in docs/online-protocol.md.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "coop_netstat.h"
#include "coop_vitals.h"

enum { POSE_LINK, POSE_HORSE, POSE_GLIDER, POSE_PARTS };   // the bodies in one pose
enum { LINK_BONES = 127, HORSE_BONES = 47, GLIDER_BONES = 32, POSE_BONES = LINK_BONES + HORSE_BONES + GLIDER_BONES };
enum { POSE_ANIM = 48, POSE_TEXT = 6400 };                 // an animation's name; the longest P line
// What a game understands beyond the first version: LATER, a horse or glider whose bones come with the next pose; PACKED, bones
// told as what changed since the last whole ones.
enum { POSE_LEVEL_FIRST, POSE_LEVEL_LATER, POSE_LEVEL_PACKED, POSE_LEVEL = POSE_LEVEL_PACKED };

typedef struct { int16_t q[4], t[3]; } PoseBone;           // rotation x 32767, millimetres; 14 bytes, as they are sent
typedef enum { PART_NONE, PART_LATER, PART_HERE } PartState;
typedef struct { PartState state; int bones; float pos[3], rot[4]; } PosePart;   // Link's own place is the pose's

typedef struct {
    char name[48], tack[3][48];   // the horse's actor; mane, reins, saddle ("" none)
    int color, foot, nature, ridden;
    int has_bind;                 // ridden: the rider's place on the saddle bone (3x4, rows)
    float bind[12];
    int hands;                    // ridden: on the reins, 1 left + 2 right; -1 not known
} CoopHorseLook;

typedef struct {
    int known, weapon, bow, shield;   // 0 none, 1 drawn, 2 put away, 3 thrown
    int arrow, zonai[2];              // one on the string; a device on the weapon / the shield runs
    float charge, battery[2];         // the bow's; the energy left and the most there can be (0 none)
} PoseGear;

typedef struct {
    int64_t t;                    // the sender's clock in ms
    float pos[3], rot[4];
    char anim[POSE_ANIM];
    float frame;                  // NAN not said
    int stamina;                  // the most they can have, 0 not said
    int rescue;                   // rescues are on there
    unsigned down, approval[4];   // whose fall this is; the hosting game's yes to players 1..4
    CoopVitals vitals;
    int teleport;                 // the travel effect plays
    CoopNet net;
    int fps, wait_kb, pass_ms, menu, level;   // -1, .. not said; menu 1, or 2 the world held (coop_menus.h); POSE_LEVEL_*
    PoseGear gear;
    PosePart part[POSE_PARTS];
    PoseBone bone[POSE_BONES];    // each part's from pose_first
    CoopHorseLook horse;
    char hung[32];                // the bone of Link the glider hangs from ("" not said) and its place there
    float hang[12];
} Pose;

typedef struct { int bones; uint16_t id; PoseBone bone[LINK_BONES]; } WholeBones;   // a body as last sent or received whole
typedef struct { WholeBones last[POSE_PARTS]; uint64_t at[POSE_PARTS]; } PoseSent;
typedef struct { WholeBones last[POSE_PARTS][2]; int next[POSE_PARTS]; } PoseHeard;

enum { COOP_TEAMS = 4 };
typedef struct {
    char name[32], worn[3][48], equip[200], character[32];   // head, upper, lower; weapon[+fused]|shield[+fused]|bow; "" Link
    uint8_t dye[3], has_zgw, zgw[10];                        // ZGW: head skin hair eye, upper skin hair nail, lower skin hair nail pubes
    unsigned options;                                        // plugins_pose_options
    int has_color, has_patches;
    uint32_t color, patches;                                 // the name's, 0xRRGGBB; coop_patch_signature
    int team;                                                // 0 none, 1 to COOP_TEAMS (coop_player.h)
} CoopLooks;

int pose_first(int part);                                     // the index of its first bone
int pose_most(int part);                                      // how many it can have
void pose_bone_pack(const uint8_t entry[0x60], PoseBone *b);  // from the game's own skeleton entry
void pose_bone_mix(const PoseBone *a, const PoseBone *b, float u, float out[7]);   // rotation, metres
void pose_clean(char *text);                                  // control bytes out of a name
int pose_character_known(const char *name);

// A P line of player id, with its newline; its length, 0 when it does not fit. packed: every other game understands it.
size_t pose_write(char *out, size_t cap, int id, const Pose *p, PoseSent *sent, int packed, uint64_t now_ms);
int pose_read(char *line, Pose *p, PoseHeard *heard);         // 1 when it is one; the line is changed
size_t looks_write(char *out, size_t cap, int id, const CoopLooks *l);
int looks_read(char *line, CoopLooks *l);
