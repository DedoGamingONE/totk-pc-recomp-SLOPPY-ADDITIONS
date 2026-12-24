// The pictures of fused weapons in the quick menu and the inventory. The game photographs a weapon once, together with what is
// fused to it, and keeps the picture for the pouch's slot until told that it is out of date.
//
// Every frame it also writes what Link holds into the slot he has chosen: how worn it is, and what is fused to it. Alone, the world
// stands still while a weapon is chosen, so the slot and the hand always agree by then. In a session the world goes on, and for some
// frames the slot is the new one while the old weapon is still in his hand: the old one's fusion and wear went into the new slot,
// and a picture of the mixture was taken and kept.
//
// So nothing is written for a hand whose slot has changed until it holds something else (changing), and a picture only counts when the
// slot still has what was photographed (outdated); otherwise it is taken again.
#include <string.h>

#include "coop_actors.h"
#include "coop_hooked.h"
#include "cpu.h"
#include "host.h"

#define GET_TEXT 0x70006e76d0ull      // (data, out: the text, struct, member)
#define GET_STRUCT 0x700016fac0ull    // (data, out, struct, member)
#define NAME 0x25efa387u
#define FUSED 0x42a18401u             // Combined
enum { HANDS = 9, GEARS = 4, TOLD = 20, LOOK_AGAIN = 0x1fd45 };   // the picture manager's: search all slots for outdated ones
typedef struct {
    uint64_t gear;                    // whose hands; the game asks for its two callers alike
    struct { uint64_t held, old; int slot; } hand[HANDS];   // old: still in the hand while the slot is another one
} Hands;
static int told;

static void name_of(uint64_t actor, char out[48]) { if (!actor || !coop_actor_name(actor, out)) *out = 0; }
static int text_of(Cpu *c, uint64_t data, uint64_t at, char out[64]) {   // the name kept there; 0: not readable
    static uint64_t text;
    text = 0, *out = 0;
    if (!at || !(rt_call(c, GET_TEXT, 4, data, (uint64_t)(uintptr_t)&text, at, (uint64_t)NAME) & 1) || !text) return 0;
    for (int i = 0; i < 63 && coop_get(text + (uint64_t)i, out + i, 1) && out[i]; i++) out[i + 1] = 0;
    return 1;
}

int coop_icons_changing(Cpu *c, uint64_t gear, unsigned hand, int slot, uint64_t held, uint64_t data, uint64_t entry) {
    static Hands known[GEARS];
    static struct { uint64_t v[2]; } fusion;
    if (hand >= HANDS || !held) return 0;
    Hands *g = known;
    while (g < known + GEARS - 1 && g->gear && g->gear != gear) g++;
    if (g->gear != gear) *g = (Hands){.gear = gear};
    int moved = slot != g->hand[hand].slot && held == g->hand[hand].held;
    g->hand[hand].slot = slot, g->hand[hand].held = held;
    if (moved) g->hand[hand].old = held;
    if (!g->hand[hand].old) return 0;
    if (held != g->hand[hand].old) { g->hand[hand].old = 0; return 0; }
    // Sorting the pouch moves the slot too, and then it already is what he holds.
    char is[48], is_fused[48], kept[64], kept_fused[64] = "";
    name_of(held, is), name_of(coop_fused_to(held), is_fused);
    int readable = text_of(c, data, entry, kept);
    memset(&fusion, 0, sizeof fusion);
    if (rt_call(c, GET_STRUCT, 4, data, (uint64_t)(uintptr_t)&fusion, entry, (uint64_t)FUSED) & 1) text_of(c, data, (uint64_t)(uintptr_t)&fusion, kept_fused);
    if (readable && !strcmp(is, kept) && !strcmp(is_fused, kept_fused)) { g->hand[hand].old = 0; return 0; }
    if (told < TOLD) told++, rt_log("coop: icons: slot %d is %s+%s, his hand still has %s+%s", slot, kept, kept_fused, is, is_fused);
    return 1;
}

int coop_icons_outdated(Cpu *c, uint64_t manager, uint64_t model, uint64_t fused, uint64_t data, uint64_t entry, uint64_t fusion) {
    char shown[48], shown_fused[64] = "", kept[64], kept_fused[64];
    name_of(model, shown);
    for (int i = 0; fused && i < 63 && coop_get(fused + (uint64_t)i, shown_fused + i, 1) && shown_fused[i]; i++) shown_fused[i + 1] = 0;
    int readable = text_of(c, data, entry, kept);
    text_of(c, data, fusion, kept_fused);
    if (!readable || !*shown || (!strcmp(shown, kept) && !strcmp(shown_fused, kept_fused))) return 0;
    if (told < TOLD) told++, rt_log("coop: icons: the picture shows %s+%s, the slot is %s+%s now: once more", shown, shown_fused, kept, kept_fused);
    coop_put(manager + LOOK_AGAIN, &(uint8_t){1}, 1);
    return 1;
}
