// Reads of the player's Link from the running game: place, animation, pose, gear, clothes, life. The reads cannot fault and may
// come from any thread. All of it is measured on 1.4.3; on the other versions only his place is known.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "coop_game.h"
#include "host.h"
#include "platform/platform.h"

#define MAIN 0x7000000000ull   // where the game's main module is loaded

static int look(uint64_t a, void *out, size_t n) { return a && plat_mem_read(a, out, n); }
static uint64_t pointer(uint64_t a) {
    uint64_t p = 0;
    return look(a, &p, sizeof p) ? p : 0;
}
// From one object to the next: the pointer at each offset in turn, 0 as soon as one is missing.
static uint64_t follow(uint64_t a, const uint32_t *step, int n) {
    for (int i = 0; a && i < n; i++) a = pointer(a + step[i]);
    return a;
}
#define FOLLOW(from, ...) follow(from, (const uint32_t[]){__VA_ARGS__}, (int)(sizeof((uint32_t[]){__VA_ARGS__}) / 4))

// ---- the Player actor

enum { ACTOR_NAME = 0x218, ACTOR_POS = 0x2b4, ACTOR_ROT = 0x2c0, ACTOR_PARTS = 0x228 };   // rot: 3x3, rows, right after pos

// The scene's fourteenth component lists the actors that stay loaded, 0x70 bytes each; one of them is Link.
static uint64_t listed(uint64_t links, int i) {
    uint64_t actor = FOLLOW(links + (uint64_t)i * 0x70, 8, 0x40);
    char name[7];
    return look(pointer(actor ? actor + ACTOR_NAME : 0), name, sizeof name) && !memcmp(name, "Player", sizeof name) ? actor : 0;
}
uint64_t game_player_actor(void) {
    static volatile int where;   // his place in the list last time: it rarely changes
    uint64_t scene = FOLLOW(MAIN, RT_V143 ? 0x3add238 : RT_V110 ? 0x4630a68 : 0x4728538, 0x1e8);
    int32_t parts = 0, n = 0;
    if (!look(scene ? scene + 0x50 : 0, &parts, 4) || parts < 14 || parts > 256) return 0;
    uint64_t list = FOLLOW(scene, 0x58, 13 * 8), links = list ? pointer(list + 0x28) : 0, actor;
    if (!links || !look(list + 0x20, &n, 4) || n < 1 || n > 64) return 0;
    int first = where;
    if (first < n && (actor = listed(links, first))) return actor;
    for (int i = 0; i < n; i++)
        if ((actor = listed(links, i))) return where = i, actor;
    return 0;
}

// While a save loads he is already listed, at the map's exact centre: no place yet.
static int place_of(uint64_t actor, float pos[3], float rot[9]) {
    float v[12];
    if (!look(actor ? actor + ACTOR_POS : 0, v, sizeof v)) return 0;
    for (int i = 0; i < 12; i++)
        if (!isfinite(v[i])) return 0;
    if (fabsf(v[0]) + fabsf(v[2]) <= 1) return 0;
    memcpy(pos, v, 12);
    if (rot) memcpy(rot, v + 3, 36);
    return 1;
}
int game_player_place(float pos[3], float rot[9]) { return place_of(game_player_actor(), pos, rot); }
int game_player_pos(float pos[3]) {
    uint64_t actor = game_player_actor();
    return look(actor ? actor + ACTOR_POS : 0, pos, 12) && isfinite(pos[0]) && isfinite(pos[1]) && isfinite(pos[2]) && fabsf(pos[0]) + fabsf(pos[2]) > 1;
}
int game_player_pose(float pos[3], float *yaw) {   // he faces his own +z: the angle from the world's +z towards +x
    float r[9];
    if (!game_player_place(pos, r)) return 0;
    *yaw = r[2] * r[2] + r[8] * r[8] > 0.01f ? atan2f(r[2], r[8]) : NAN;
    return 1;
}

// ---- the animation he plays

// The animation player keeps its layers every 0xb0 bytes from 0x80: the whole body's first, then the upper body's, the face's, ..
// Each points at the animation in its file ("FSKA"), whose name is at 8: a two-byte length and the text, or the text alone.
enum { ANIM_FRAME = 0x58, ANIM_FIRST = 0x80, ANIM_NEXT = 0xb0, ANIM_LAYERS = 8 };
static int plain_name(const char *s, size_t most) {   // letters, digits and _, to its end
    size_t n = 0;
    for (; n < most && s[n]; n++)
        if (!(s[n] == '_' || (s[n] >= '0' && s[n] <= '9') || ((s[n] | 32) >= 'a' && (s[n] | 32) <= 'z'))) return 0;
    return n >= 3 && n < most ? (int)n : 0;
}
static int layer_name(uint64_t player, int i, char *out, size_t cap) {
    uint64_t file = pointer(player + ANIM_FIRST + ANIM_NEXT * (uint64_t)i);
    char magic[4], text[66] = "";
    if (!look(file, magic, 4) || memcmp(magic, "FSKA", 4) || !look(pointer(file + 8), text, 64)) return 0;
    int length = (uint8_t)text[0] | (uint8_t)text[1] << 8, n = plain_name(text + 2, 62);
    const char *name = n && n == length ? text + 2 : text;
    if (name == text) n = plain_name(text, 62);
    return n && snprintf(out, cap, "%s", name) < (int)cap;
}
// Where his animations' owner has the player depends on what else his model brings: 0x118 for the game's own Link, 0x138 for ZGW's.
static uint64_t anim_player(void) {
    enum { FIRST = 0x100, LAST = 0x1a0 };
    static uint32_t where = 0x118;
    uint64_t owner = RT_V143 ? FOLLOW(game_player_actor(), 0x238, 0xc8) : 0;
    uint32_t known = __atomic_load_n(&where, __ATOMIC_RELAXED);
    char name[64];
    if (!owner) return 0;
    for (uint32_t at = known, next = FIRST; at < LAST; at = next, next += 8) {
        uint64_t player = pointer(owner + at);
        float frame;
        if (!player || player & 7 || !look(player + ANIM_FRAME, &frame, 4) || !(frame >= 0 && frame < 100000) || !layer_name(player, 0, name, sizeof name)) continue;
        if (at != known) __atomic_store_n(&where, at, __ATOMIC_RELAXED), rt_log("player: his animations are at 0x%x", at);
        return player;
    }
    return 0;
}
int game_player_anim(char *out, size_t cap, float *frame) {
    uint64_t player = anim_player();
    float f;
    out[0] = 0, *frame = NAN;
    if (!player) return 0;
    if (look(player + ANIM_FRAME, &f, 4) && f >= 0 && f < 100000) *frame = f;
    if (layer_name(player, 0, out, cap)) return 1;
    out[0] = 0;
    return 0;
}
int game_player_anim_layers(char out[][64], int max) {
    uint64_t player = anim_player();
    int n = 0;
    for (int i = 0; player && i < ANIM_LAYERS && n < max; i++) n += layer_name(player, i, out[n], 64);
    return n;
}

// ---- his skeleton

// The order his bones are sent in (that of his own model, Link_RaulSkin): part of the lines, so it never changes.
const char *const kLinkBones[127] = {
    "Root", "Skl_Root", "Spine_1", "Spine_2",
    "Clavicle_L", "Arm_1_L", "Arm_1_Assist_L", "Arm_2_L", "Elbow_L", "Wrist_Assist_L", "Wrist_L",
    "Finger_A_1_L", "Finger_A_2_L", "Finger_A_3_L", "Finger_B_1_L", "Finger_B_2_L", "Finger_B_3_L", "Finger_C_1_L", "Finger_C_2_L", "Finger_C_3_L",
    "Finger_D_1_L", "Finger_D_2_L", "Finger_D_3_L", "Finger_E_1_L", "Finger_E_2_L", "Finger_E_3_L",
    "Hand_1_Assist_L", "Hand_2_Assist_L", "Hand_3_Assist_L", "Weapon_L", "Clavicle_Assist_L",
    "Clavicle_R", "Arm_1_R", "Arm_1_Assist_R", "Arm_2_R", "Elbow_R", "Wrist_Assist_R", "Wrist_R",
    "Finger_A_1_R", "Finger_A_2_R", "Finger_A_3_R", "Finger_B_1_R", "Finger_B_2_R", "Finger_B_3_R", "Finger_C_1_R", "Finger_C_2_R", "Finger_C_3_R",
    "Finger_D_1_R", "Finger_D_2_R", "Finger_D_3_R", "Finger_E_1_R", "Finger_E_2_R", "Finger_E_3_R",
    "Hand_1_Assist_R", "Hand_2_Assist_R", "Hand_3_Assist_R", "Weapon_R", "Clavicle_Assist_R",
    "Neck", "Head", "Ear_L", "Ear_R", "Face_Root", "Cheek_D_L", "Cheek_D_R", "Cheek_U_L", "Cheek_U_R", "Chin", "Chin_Point",
    "Lip_D", "Lip_D_L_1", "Lip_D_R_1", "Teeth_D", "Eye_In_L", "Eye_In_R", "Eye_Out_L", "Eye_Out_R", "Eyeball_L", "Eyeball_R",
    "Eyebrow_In_L", "Eyebrow_In_R", "Eyebrow_Mid_L", "Eyebrow_Mid_R", "Eyebrow_Out_L", "Eyebrow_Out_R",
    "Eyelid_D_L", "Eyelid_D_R", "Eyelid_U_L", "Eyelid_U_R", "Lip_U", "Lip_U_L_1", "Lip_U_L_2", "Lip_U_R_1", "Lip_U_R_2", "Nose", "Teeth_U",
    "Hair_Root", "Ponytail_A_1", "Pod_A", "Waist", "Belt_A_1", "Belt_A_2", "Belt_A_3",
    "Belt_C_1", "Belt_C_2", "Belt_C_3", "Belt_C_4", "Belt_C_5", "Belt_C_6", "Belt_C_7", "Pod_B", "Belt_C_8",
    "Leg_1_L", "Knee_L", "Leg_2_L", "Ankle_Assist_L", "Ankle_L", "Toe_L",
    "Leg_1_R", "Knee_R", "Leg_2_R", "Ankle_Assist_R", "Ankle_R", "Toe_R", "Poach_A", "Pod_C", "Weapon_Root"};
static const uint8_t kNeeded[] = {0, 1, 2, 3, 5, 7, 10, 32, 34, 37, 58, 59, 112, 114, 116, 118, 120, 122};   // the spine, the head, the limbs

enum { BONES_MOST = 1024, BONE = 0x60 };   // most: story characters have up to 615; a bone as the game keeps it: flags, scale 0x10, axes 0x20 .. 0x40, place 0x50

// Where Link's bones are in a skeleton, by name (a player drawn as someone else has theirs first): how many were found. Its file
// has the count at 0x38 and, from the pointer at 0x10, 0x58 bytes a bone that start with the name.
static int map_bones(uint64_t file, int16_t map[127], int *bones) {
    uint64_t table = pointer(file ? file + 0x10 : 0);
    uint16_t n = 0;
    int found = 0;
    for (int i = 0; i < 127; i++) map[i] = -1;
    if (!table || !look(file + 0x38, &n, 2) || n < 1 || n > BONES_MOST) return 0;
    for (int j = 0; j < n; j++) {
        char text[34] = "";
        if (!look(pointer(table + 0x58 * (uint64_t)j), text, 33)) continue;
        const char *name = (text[0] | 32) >= 'a' && (text[0] | 32) <= 'z' ? text : text + 2;   // the length may come first
        for (int i = 0; i < 127; i++)
            if (map[i] < 0 && !strcmp(name, kLinkBones[i])) { map[i] = (int16_t)j, found++; break; }
    }
    *bones = n;
    return found;
}
int game_skeleton_map(uint64_t skeleton, int16_t map[127]) {
    int bones;
    return map_bones(pointer(skeleton), map, &bones);
}

// Link's pose is taken where the game has finished it, just before his matrices are made: his bones are written twice a frame, by
// the animation and then by what turns his head and sets his feet, and a read between the two shows him nodding. The game's thread
// notes each tick where his bones are; the hook on every model's matrices (job threads) copies them when the model is his.
static struct { uint64_t model, bones, file; int16_t map[127]; } g_link;   // under g_lock; model alone is read without
static PlatMutex g_lock = PLAT_MUTEX_INIT;
static GamePose g_done;                                                               // under g_lock

// When a pose is from. The game moves him by its own step each tick, a mean of the last frames' times, so the moments its frames
// are finished at do not match how far he moved: seen by them an even glide goes in jerks. This clock goes by the game's steps
// and is drawn to the real time slowly.
static double g_tick_ms;     // the game's thread's
static uint64_t g_tick_at;   // the same, for the hook
static uint64_t g_done_ms;   // under g_lock: when g_done came, in real time
static void tick(void) {
    enum { AWAY_MS = 150 };
    double now = (double)plat_now_ns() / 1e6, step = frame_step_now_s() * 1000;
    g_tick_ms += step;
    double off = now - g_tick_ms;
    g_tick_ms = fabs(off) > AWAY_MS ? now : g_tick_ms + off * 0.03;
    __atomic_store_n(&g_tick_at, (uint64_t)llround(g_tick_ms), __ATOMIC_RELAXED);
}

void game_player_pose_note(void) {
    tick();
    uint64_t model = RT_V143 ? FOLLOW(game_player_actor(), 0x238, 0x3e0) : 0, skeleton = FOLLOW(model, 0x40, 0xe8, 0x110),
             file = pointer(skeleton), bones = pointer(skeleton ? skeleton + 0x18 : 0);
    if (!file || !bones) model = 0;
    if (model && file != g_link.file) {   // only this thread writes g_link
        static uint64_t refused;
        int16_t map[127];
        int count = 0, found = map_bones(file, map, &count);
        for (size_t i = 0; i < sizeof kNeeded; i++)
            if (map[kNeeded[i]] < 0) found = 0;
        if (file != refused) rt_log("player: skeleton 0x%llx: %d bones, %d of Link's 127%s", (unsigned long long)file, count, found, found ? "" : ": not used");
        if (!found) refused = file, model = 0;
        else {
            plat_mutex_lock(&g_lock);
            refused = 0, g_link.file = file, memcpy(g_link.map, map, sizeof map);
            plat_mutex_unlock(&g_lock);
        }
    }
    if (model == g_link.model && (!model || bones == g_link.bones)) return;
    plat_mutex_lock(&g_lock);
    g_link.bones = model ? bones : 0;
    __atomic_store_n(&g_link.model, model, __ATOMIC_RELEASE);
    plat_mutex_unlock(&g_lock);
}

static int copy_bones(uint8_t out[127][BONE]) {   // under g_lock
    static uint8_t all[BONES_MOST * BONE];
    static const float one = 1;
    int upto = 0;   // his own bones come first; a mod's or a character's many others are not needed
    for (int i = 0; i < 127; i++) if (g_link.map[i] >= upto) upto = g_link.map[i] + 1;
    if (!g_link.bones || !look(g_link.bones, all, (size_t)upto * BONE)) return 0;
    for (int i = 0; i < 127; i++)
        if (g_link.map[i] >= 0) memcpy(out[i], all + g_link.map[i] * BONE, BONE);
        else {   // a mod's body may lack some: those stand still
            memset(out[i], 0, BONE);
            for (int a = 0; a < 3; a++) memcpy(out[i] + 0x20 + 0x14 * a, &one, 4);
        }
    return 1;
}
void game_player_pose_capture(uint64_t model) {
    if (!model || model != __atomic_load_n(&g_link.model, __ATOMIC_ACQUIRE)) return;
    uint64_t actor = game_player_actor();
    plat_mutex_lock(&g_lock);
    if (model == g_link.model && copy_bones(g_done.bone))
        g_done_ms = plat_now_ms(), g_done.at = __atomic_load_n(&g_tick_at, __ATOMIC_RELAXED), g_done.number++, g_done.placed = place_of(actor, g_done.pos, g_done.rot);
    plat_mutex_unlock(&g_lock);
}
int game_player_finished(GamePose *out) {
    enum { OLD_MS = 250 };
    plat_mutex_lock(&g_lock);
    int ok = g_done.number && g_done.placed && plat_now_ms() - g_done_ms <= OLD_MS;
    if (ok) *out = g_done;
    plat_mutex_unlock(&g_lock);
    return ok;
}
int game_player_skeleton(uint8_t out[127][BONE]) {
    plat_mutex_lock(&g_lock);
    int ok = copy_bones(out);
    plat_mutex_unlock(&g_lock);
    return ok;
}

// ---- what he wears and holds

int game_player_armor(char out[3][48], uint8_t dye[3]) {   // from the bag: which of its pieces each slot holds, their names and dyes
    static const char *const kSlot[3] = {"Head", "Upper", "Bottom"};
    static const char *const kDye[16] = {"None", "Blue", "Red", "Yellow", "White", "Black", "Purple", "Green",
                                         "LightBlue", "Navy", "Orange", "Pink", "Crimson", "LightYellow", "Brown", "Gray"};
    uint64_t dyes, saved;
    uint32_t count = 0;
    int size, read = 0;
    if (!game_array_elems(game_flag_hash("Pouch.Armor.Content.ColorVariation"), &dyes, &saved, &count, &size) || size != 4) count = 0;
    memset(out, 0, 3 * 48), memset(dye, 0, 3);   // whole: callers compare the bytes
    for (int k = 0; k < 3; k++) {
        char key[64], name[64];
        int32_t i;
        uint32_t hash;
        snprintf(key, sizeof key, "Pouch.Armor.EquipIndexes.%s", kSlot[k]);
        if (!game_int_array_get(game_flag_hash(key), 0, &i)) continue;
        read++;
        if (i < 0 || !game_str_array_get(game_flag_hash("Pouch.Armor.Content.Name"), i, name) || strncmp(name, "Armor_", 6)) continue;
        snprintf(out[k], 48, "%s", name);
        if ((uint32_t)i >= count || !look(dyes + 4 * (uint64_t)i, &hash, 4)) continue;
        for (int c = 1; c < 16; c++)
            if (hash == game_flag_hash(kDye[c])) dye[k] = (uint8_t)c;
    }
    return read == 3;
}

static void bag_name(const char *bag, const char *field, int i, char out[64]) {
    char key[64];
    snprintf(key, sizeof key, "Pouch.%s.Content.%s", bag, field);
    if (!game_str_array_get(game_flag_hash(key), i, out)) out[0] = 0;
}
int game_player_equip(char out[5][64]) {   // weapon, shield, bow, what is fused to the weapon, to the shield
    static const char *const kBag[3] = {"Weapon", "Shield", "Bow"};
    int read = 0;
    for (int k = 0; k < 5; k++) out[k][0] = 0;
    for (int k = 0; k < 3; k++) {
        char key[64];
        int32_t i;
        snprintf(key, sizeof key, "Pouch.%s.EquipIndex", kBag[k]);
        if (!game_int_array_get(game_flag_hash(key), 0, &i)) continue;
        read = 1;
        if (i < 0) continue;
        bag_name(kBag[k], "Name", i, out[k]);
        if (k < 2 && out[k][0]) bag_name(kBag[k], "Combined.Name", i, out[3 + k]);
    }
    return read;
}

// His equipment component: the pieces in use from 0x20 (0x18 each: 0 the weapon, 3 the bow, 4 the shield), the arrow on the
// string at 0x3efc (-1 none), the bow's charge at 0x3f00, each piece's state from 0x3ec4 (4: put away, as 2).
enum { GEAR_PIECES = 0x20, GEAR_STATES = 0x3ec4, GEAR_ARROW = 0x3efc, GEAR_CHARGE = 0x3f00 };
static uint64_t gear(void) { return RT_V143 ? FOLLOW(game_player_actor(), ACTOR_PARTS, 0x230) : 0; }
int game_player_gear_state(int state[3], float *charge, int *arrow) {   // weapon, bow, shield
    uint64_t g = gear();
    int32_t s[5], slot;
    if (!g || !look(g + GEAR_STATES, s, sizeof s) || !look(g + GEAR_CHARGE, charge, 4) || !look(g + GEAR_ARROW, &slot, 4)) return 0;
    for (int k = 0; k < 3; k++) {
        int v = s[k ? k + 2 : 0];
        state[k] = v == 4 ? 2 : v;
    }
    if (!isfinite(*charge)) *charge = 0;
    *arrow = slot >= 0;
    return 1;
}
static int device_runs(uint64_t g, int piece) {   // the piece's holder counts only while its number is still the one noted
    uint64_t at = g + GEAR_PIECES + 0x18 * (uint64_t)piece, holder = pointer(at + 8), part;
    uint32_t noted, number;
    uint8_t on;
    if (!holder || !look(at + 0x10, &noted, 4) || !look(holder + 0x48, &number, 4) || noted != number) return 0;
    part = FOLLOW(holder, 0x40, ACTOR_PARTS, 0x208);
    return part && look(part + 0x516, &on, 1) && on;
}
int game_player_zonai(int on[2]) {   // on the weapon, on the shield
    uint64_t g = gear();
    if (!g) return 0;
    on[0] = device_runs(g, 0), on[1] = device_runs(g, 4);
    return 1;
}

// ---- his life, in quarter hearts

// The game keeps it here and copies it to the flag PlayerStatus.Life, never back. The two agree except around his death.
static uint64_t life_at(int mirrored) {
    uint64_t life = RT_V143 ? FOLLOW(game_player_actor(), 0x600, 0x248) : 0;
    int32_t q, flag;
    if (!life || !look(life + 0x298, &q, 4)) return 0;
    if (mirrored ? !game_int_get(game_flag_hash("PlayerStatus.Life"), &flag) || flag != q : q < 0 || q > 400) return 0;
    return life + 0x298;
}
static int life_read(uint64_t at, int *quarters) {
    int32_t q;
    if (!look(at, &q, 4)) return 0;
    *quarters = q;
    return 1;
}
static int life_write(uint64_t at, int quarters) {
    if (quarters < 0 || !at || !plat_mem_readable(at, 4)) return 0;
    *(volatile int32_t *)(uintptr_t)at = quarters;
    return 1;
}
uint64_t game_player_life_addr(void) { return life_at(1); }
int game_player_life(int *quarters, int *most) {
    int32_t m;
    if (!life_read(life_at(1), quarters)) return 0;
    if (most) *most = game_int_get(game_flag_hash("PlayerStatus.MaxLife"), &m) ? m : 0;
    return 1;
}
int game_player_life_set(int quarters) { return life_write(life_at(1), quarters); }
int game_player_life_loose(int *quarters) { return life_read(life_at(0), quarters); }
int game_player_life_force(int quarters) { return life_write(life_at(0), quarters); }
