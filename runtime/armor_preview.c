// Armour preview: the piece under the cursor shown on the inventory's Link (the doll) before it is equipped.
//
// The doll is an actor of its own with its own EquipmentUser component, doll -> [+0x228] components -> [+0x230]. The
// game's equip function takes such a component, a slot (9 head, 10 upper, 11 lower), an actor name and a dye number, and
// puts that actor on; it keeps nothing in GameData, so what Link wears in the world and in the save is untouched. The game's
// re-read function dresses a slot from GameData, which is how a preview ends: the doll goes back to what Link wears.
//
// A costume in several parts sets a bit of the component (EU_FLAGS, EU_COSTUME) while it is on. On 1.4.3 the re-read
// leaves the upper and lower slots alone while the bit is set. So a doll with the bit set is restored by clearing it
// and reading all three slots again, head first: a costume Link really wears sets it again by itself.
//
// Two threads leave wishes here (the camera hook in the UI update, the menu's draw); the main thread applies them
// between frames. A wish has to stand for SETTLE_NS first, so running over the grid does not load every piece on the way.
#include "armor_preview.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "host.h"
#include "inv_cam.h"
#include "platform/platform.h"

#define SETTLE_NS 200000000ull   // the cursor rests this long before the doll changes
#define GONE_NS 400000000ull     // no word from the inventory for this long: it is closed
#define ROWS_NS 250000000ull     // the same for the browser's rows
#define SLOT_HEAD 9
#define EU_OWNER 0x18
#define EU_FLAGS 0x4600
#define EU_COSTUME (1ull << 21)

typedef char Names[ARMOR_PARTS][ARMOR_ACTOR];

static PlatMutex lock = PLAT_MUTEX_INIT;
static struct {
    uint64_t doll, hover_ns, rows_ns;
    Names hover, rows;
    int entry;
} wish;

// The main thread's: what the doll was given.
static struct {
    uint64_t doll;
    ArmorPick shown[ARMOR_PARTS];   // pieces put on for show, "" as worn
    ArmorPick want[ARMOR_PARTS];    // the wish last seen, waiting to settle
    uint64_t since;        // when it was first seen
    int due;
    uint64_t told;         // the doll whose component could not be read was logged
} now_on;

static int read_ok(uint64_t a, void *out, size_t n) { return a >= 0x100000000ull && plat_mem_read(a, out, n); }
static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return read_ok(a, &p, sizeof p) ? p : 0;
}

void armor_preview_hover(uint64_t doll, int part, const char *actor, int entry) {
    plat_mutex_lock(&lock);
    wish.doll = doll;
    wish.hover_ns = plat_now_ns();
    memset(wish.hover, 0, sizeof wish.hover);
    wish.entry = entry;
    if (part >= 0 && part < ARMOR_PARTS && actor) snprintf(wish.hover[part], ARMOR_ACTOR, "%s", actor);
    plat_mutex_unlock(&lock);
}

void armor_preview_rows(const Names names) {
    plat_mutex_lock(&lock);
    memcpy(wish.rows, names, sizeof wish.rows);
    wish.rows_ns = plat_now_ns();
    plat_mutex_unlock(&lock);
}

static int rows_up(uint64_t t) { return wish.rows_ns && t - wish.rows_ns < ROWS_NS; }

int armor_preview_row_part(void) {
    plat_mutex_lock(&lock);
    int part = -1;
    if (rows_up(plat_now_ns())) {
        int n = 0;
        for (int p = 0; p < ARMOR_PARTS; p++)
            if (wish.rows[p][0]) part = p, n++;
        if (n > 1) part = ARMOR_PARTS;
    }
    plat_mutex_unlock(&lock);
    return part;
}

static _Atomic int held;
int armor_preview_held(void) { return atomic_load(&held); }

static int any(const ArmorPick *n) { return n[0].actor[0] || n[1].actor[0] || n[2].actor[0]; }

// The doll's EquipmentUser; 0 when it is not the doll's own.
static uint64_t doll_eu(uint64_t doll) {
    uint64_t eu = read_ptr(read_ptr(doll + 0x228) + 0x230);
    uint64_t flags;
    return eu && read_ptr(eu + EU_OWNER) == doll && read_ok(eu + EU_FLAGS, &flags, sizeof flags) ? eu : 0;
}

int armor_preview_due(ArmorPick out[ARMOR_PARTS]) {
    uint64_t t = plat_now_ns(), doll;
    ArmorPick want[ARMOR_PARTS];
    memset(want, 0, sizeof want);   // the picks are compared whole
    plat_mutex_lock(&lock);
    int open = wish.hover_ns && t - wish.hover_ns < GONE_NS;
    doll = open ? wish.doll : 0;
    int rows = rows_up(t);
    for (int p = 0; open && cfg_bool("TOTK_ARMOR_PREVIEW") && p < ARMOR_PARTS; p++) {
        const char *name = rows ? wish.rows[p] : wish.hover[p];
        if (!name[0]) continue;
        strncpy(want[p].actor, name, ARMOR_ACTOR - 1);
        want[p].entry = rows ? -1 : wish.entry, want[p].dye = ARMOR_DYE_NONE;
    }
    plat_mutex_unlock(&lock);
    if (doll != now_on.doll) {
        // The inventory closed or made another doll. One that is still there goes back to the worn outfit; a new
        // doll is dressed by the game.
        if (any(now_on.shown) && inv_doll() == now_on.doll) {
            memset(now_on.want, 0, sizeof now_on.want);
            memcpy(out, now_on.want, sizeof now_on.want);
            return now_on.due = 1;
        }
        memset(&now_on.shown, 0, sizeof now_on.shown);
        atomic_store(&held, 0);
        memset(&now_on.want, 0, sizeof now_on.want);
        now_on.doll = doll, now_on.since = t, now_on.due = 0;
    }
    if (!doll) return 0;
    if (memcmp(want, now_on.want, sizeof want)) {
        memcpy(now_on.want, want, sizeof want);
        now_on.since = t, now_on.due = 1;
    }
    memcpy(out, now_on.want, sizeof now_on.want);
    return now_on.due && t - now_on.since >= SETTLE_NS;
}

void armor_preview_apply(Cpu *c, const ArmorPreviewGame *g, const ArmorPick want[ARMOR_PARTS]) {
    now_on.due = 0;
    uint64_t doll = now_on.doll, eu = inv_doll() == doll ? doll_eu(doll) : 0;
    if (!eu) {
        if (now_on.told != doll) rt_log("armor preview: the inventory's Link has no equipment component to read");
        now_on.told = doll;
        memset(now_on.shown, 0, sizeof now_on.shown);
        atomic_store(&held, 0);
        return;
    }
    int back[ARMOR_PARTS] = {0}, n_back = 0, change = 0;
    for (int p = 0; p < ARMOR_PARTS; p++) {
        back[p] = now_on.shown[p].actor[0] && !want[p].actor[0];
        n_back += back[p];
        change |= strcmp(want[p].actor, now_on.shown[p].actor) || want[p].dye != now_on.shown[p].dye;
    }
    _Atomic uint64_t *flags = (_Atomic uint64_t *)(uintptr_t)(eu + EU_FLAGS);
    if (any(now_on.shown) && change && (atomic_load(flags) & EU_COSTUME)) {
        atomic_fetch_and(flags, ~EU_COSTUME);
        for (int p = 0; p < ARMOR_PARTS; p++) back[p] = 1;
        memset(now_on.shown, 0, sizeof now_on.shown);
    }
    for (int p = 0; p < ARMOR_PARTS; p++)
        if (back[p]) {
            rt_call(c, g->eu_reread, 2, eu, (uint64_t)(SLOT_HEAD + p));
            memset(&now_on.shown[p], 0, sizeof now_on.shown[p]);
        }
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (!want[p].actor[0] || (!strcmp(want[p].actor, now_on.shown[p].actor) && want[p].dye == now_on.shown[p].dye)) continue;
        // the game takes the name as a SafeString: a pointer to the text's pointer. Guest addresses are host addresses.
        static char name[ARMOR_ACTOR];
        static _Alignas(16) uint64_t text;
        memcpy(name, want[p].actor, sizeof name);
        text = (uint64_t)(uintptr_t)name;
        uint64_t ok = rt_call(c, g->equip, 6, eu, (uint64_t)(SLOT_HEAD + p), (uint64_t)(uintptr_t)&text,
                              (uint64_t)(uint32_t)want[p].dye,
                              (uint64_t)0, (uint64_t)1);
        rt_log("armor preview: %s (dye %d) %s", name, want[p].dye, ok & 1 ? "shown" : "refused by the game");
        now_on.shown[p] = want[p];
    }
    atomic_store(&held, any(now_on.shown));
    if (n_back && !any(now_on.shown)) rt_log("armor preview: back to the worn outfit");
}
