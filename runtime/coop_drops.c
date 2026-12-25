// What ore deposits and boulders give, seen as the game makes it, so that every player gets the ores one player mined.
//
// The game makes an object's drops in main+0x1c78060(manager, object, info, list, reserve). It is called when a deposit breaks
// (reserve 0: the items appear now) and when an ore boulder loads (reserve set: the items wait hidden inside until the boulder
// breaks, coop_hooks.c host_drop_release). Both calls come here (patch set coopdrop). The list: +0 how many entries, +8 the
// entries, 0xc8 bytes each, with the item's name at +0 and how many of it at +0xb8 (signed byte).
#include <string.h>

#include "coop_game.h"
#include "cpu.h"
#include "host.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

int coop_mining_kind(const char *object) {
    static const char *const boulders[] = {"AsbObj_RockParts_C_S_01", "AsbObj_RockParts_C_S_05", "AsbObj_SharpRock_A_S_01"};
    if (!strncmp(object, "Obj_Mineral", 11)) return COOP_ORE_DEPOSIT;
    if (!strncmp(object, "Obj_LiftRock", 12)) return COOP_ORE_BOULDER;
    for (size_t i = 0; i < sizeof boulders / sizeof *boulders; i++)
        if (!strcmp(object, boulders[i])) return COOP_ORE_BOULDER;
    return 0;
}

#ifdef RT_PATCH_PAGE
#define MAKE_DROPS 0x7001c78060ull
typedef struct { uint64_t name; uint8_t other[0xb0]; int8_t count; uint8_t rest[15]; } Drop;
_Static_assert(sizeof(Drop) == 0xc8, "the game's drop entry");

static void drops_made(Cpu *c) {
    uint64_t object = c->x[1], list = c->x[3], reserve = c->x[4];
    c->x[0] = rt_call(c, MAKE_DROPS, 5, c->x[0], object, c->x[2], list, reserve);
    const char *name = object ? (const char *)(uintptr_t)LD64(object + 0x18) : NULL;
    if (!name || !list || !coop_mining_kind(name)) return;
    uint32_t n = LD32(list);
    const Drop *d = (const Drop *)(uintptr_t)LD64(list + 8);
    if (!d || n > 64) n = 0;
    if (reserve) coop_ore_reserved(object, NULL, 0, 1);   // what this boulder held before is gone
    for (; n--; d++) {
        const char *item = (const char *)(uintptr_t)d->name;
        if (!item || !*item || d->count < 1) continue;
        if (reserve) coop_ore_reserved(object, item, d->count, 0);
        else coop_ore_dropped(object, item, d->count);
    }
}

__attribute__((constructor)) static void drops_hook(void) { rt_register_host(RT_PATCH_PAGE + 0x1840, drops_made); }
#endif
