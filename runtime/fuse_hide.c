// Hidden fuses (TOTK_FUSE_HIDE_WEAPON / TOTK_FUSE_HIDE_SHIELD, the Gear page): what is fused to the weapon or shield Link
// holds is not drawn, so the weapon or shield keeps its own look. Only the look changes: the fused thing stays where it
// is and does all it did.
//
// A fused thing is an actor of its own that the weapon or shield names. Its model component has a byte that says whether
// it is drawn, which the game sets through a small function (1.2.1 main+0x157bba4, 1.4.3 main+0x1b87b50): the new value
// at +0x9c and a "changed" bit at +0xac. fuse_hide_step does the same for the pieces of Link and of the inventory's Link,
// once a frame between frames on the game's main thread (the armor sets' site, armor_sets.c host_frame), since the game
// shows a piece again when it is drawn or changed. What was hidden here and is not held any more (dropped, taken apart, the
// setting off) is shown again.
//
// The magic rods keep their fuse: the gem on a Magic Rod, Scepter or Staff is what makes it look like one.
#include "fuse_hide.h"

#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "garments.h"
#include "host.h"
#include "inv_cam.h"
#include "platform/platform.h"

enum {
    ACTOR_DATA = 0x1a8,         // its data, which name it back (DATA_ACTOR, DATA_ID)
    ACTOR_ID = 0x10,
    ACTOR_NAME = 0x218,
    ACTOR_PARTS = 0x228,        // its components, by fixed offsets
    PART_PIECE = 0x208,         // a weapon's, bow's or shield's own component
    PART_EQUIPMENT = 0x230,     // EquipmentUser: what an actor holds
    PART_MODEL = 0x280,
    COMP_OWNER = 0x18,
    EU_HELD = 0x20,             // links 0x18 bytes apart: 0 the weapon, 3 the bow, 4 the shield
    PIECE_FUSED = 0xb0,         // the link to what is fused to it
    LINK_DATA = 8, LINK_ID = 0x10,
    DATA_ACTOR = 0x40, DATA_ID = 0x48,
    MODEL_SHOWN = 0x9c, MODEL_CHANGED = 0xac, MODEL_CHANGED_SHOWN = 0x100000,
};

static const struct { int place; const char *key; } kinds[] = {{0, "TOTK_FUSE_HIDE_WEAPON"}, {4, "TOTK_FUSE_HIDE_SHIELD"}};

typedef struct { uint64_t data, actor; uint32_t id; } Ref;
static Ref hidden[16];          // the main thread's: hidden here and to be shown again

static int read_ok(uint64_t a, void *out, size_t n) { return a && plat_mem_read(a, out, n); }
static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return read_ok(a, &p, 8) && p >= 0x100000000ull ? p : 0;
}

static uint64_t ref_actor(const Ref *r) {   // 0 once the actor is gone, also when another has its memory
    uint32_t id = 0;
    return r->id != ~0u && read_ok(r->data + DATA_ID, &id, 4) && id == r->id ? read_ptr(r->data + DATA_ACTOR) : 0;
}

static uint64_t linked(uint64_t link, Ref *r) {
    memset(r, 0, sizeof *r);
    r->data = read_ptr(link + LINK_DATA);
    if (!r->data || !read_ok(link + LINK_ID, &r->id, 4)) return 0;
    return r->actor = ref_actor(r);
}

static uint64_t part(uint64_t actor, int which) {   // 0 when it is not the actor's own
    uint64_t parts = actor ? read_ptr(actor + ACTOR_PARTS) : 0, p = parts ? read_ptr(parts + (uint64_t)which) : 0;
    return p && read_ptr(p + COMP_OWNER) == actor ? p : 0;
}

static int is_rod(uint64_t actor) {
    static const char *const rods[] = {"Weapon_Sword_161", "Weapon_Lsword_161", "Weapon_Spear_161"};
    char name[24] = "";
    if (!read_ok(read_ptr(actor + ACTOR_NAME), name, sizeof name - 1)) return 0;
    for (size_t i = 0; i < sizeof rods / sizeof *rods; i++)
        if (!strcmp(name, rods[i])) return 1;
    return 0;
}

// TOTK_FUSE_HIDE_LOG=1 (environment only): each change
static void trace(uint64_t actor, uint64_t piece, int on) {
    static int log = -1;
    if (log < 0) { const char *v = cfg_get("TOTK_FUSE_HIDE_LOG"); log = v && !strcmp(v, "1"); }
    if (!log) return;
    char a[40] = "", b[40] = "";
    read_ok(read_ptr(actor + ACTOR_NAME), a, sizeof a - 1), read_ok(piece ? read_ptr(piece + ACTOR_NAME) : 0, b, sizeof b - 1);
    rt_log("fuse hide: %s %s %s", a, on ? "shown again" : "hidden on", b);
}

// 1 when that changed it
static int show(uint64_t actor, uint64_t piece, int on) {
    uint64_t model = part(actor, PART_MODEL);
    uint8_t is;
    uint32_t flags;
    if (!model || !read_ok(model + MODEL_SHOWN, &is, 1) || !read_ok(model + MODEL_CHANGED, &flags, 4) || is == on) return 0;
    ST8(model + MODEL_SHOWN, (uint8_t)on);
    ST32(model + MODEL_CHANGED, flags | MODEL_CHANGED_SHOWN);
    trace(actor, piece, on);
    return 1;
}

int fuse_hide_wanted(void) {
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++)
        if (cfg_bool(kinds[i].key)) return 1;
    return 0;
}

static _Atomic int holding;
int fuse_hide_held(void) { return holding; }

void fuse_hide_step(void) {
    int want = fuse_hide_wanted();
    if (!want && !holding) return;
    uint8_t keep[sizeof hidden / sizeof *hidden] = {0};
    uint64_t who[2] = {want ? frame_player_actor() : 0, want ? inv_doll() : 0};
    for (int w = 0; w < 2; w++) {
        uint64_t gear = part(who[w], PART_EQUIPMENT);
        for (size_t k = 0; gear && k < sizeof kinds / sizeof *kinds; k++) {
            Ref piece, fused;
            if (!cfg_bool(kinds[k].key) || !linked(gear + EU_HELD + 0x18 * (uint64_t)kinds[k].place, &piece) || is_rod(piece.actor)) continue;
            uint64_t p = part(piece.actor, PART_PIECE);
            if (!p || !linked(p + PIECE_FUSED, &fused)) continue;
            int at = -1, spare = -1;
            for (int i = 0; i < (int)(sizeof hidden / sizeof *hidden); i++) {
                if (hidden[i].actor == fused.actor && hidden[i].id == fused.id) at = i;
                else if (!hidden[i].actor) spare = i;
            }
            if (at < 0 && spare < 0) continue;
            if (show(fused.actor, piece.actor, 0) && at < 0) hidden[at = spare] = fused;
            if (at >= 0) keep[at] = 1;
        }
    }
    int left = 0;
    for (size_t i = 0; i < sizeof hidden / sizeof *hidden; i++) {
        if (!hidden[i].actor) continue;
        if (keep[i]) { left = 1; continue; }
        if (ref_actor(&hidden[i]) == hidden[i].actor) show(hidden[i].actor, 0, 1);
        memset(&hidden[i], 0, sizeof hidden[i]);
    }
    holding = left;
}
