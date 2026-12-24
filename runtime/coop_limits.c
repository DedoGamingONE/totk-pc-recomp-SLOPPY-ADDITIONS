// What co-op changes in the game's set-up before a session runs: more memory, and no quick save.
//
// This game keeps the land around every player loaded, not only around its own Link (coop_figures.c), so that a friend's
// fight looks right from any distance. The game sizes its heaps for one such area, and answers a full one with its panic
// Blood Moon, over and over. The heaps are made at the start and friends come later, so the room is reserved whenever co-op is
// on. It is address space: RAM is used only as areas load, and the picture's memory stays as it was.
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_player.h"
#include "host.h"
#include "coop_core.h"

enum {
    FRIENDS = COOP_MAX_PLAYERS - 1,
    AREA_POOL_MIB = 1024,   // per friend: what an area maps outside the heaps (streaming, map sections)
    AREA_TEX_MIB = 512,     // per friend, with the game's own textures; a far area measured 146 MiB, a town needs more
};

static int is_on(const char *key) {   // a switch that is on unless it is set to 0
    const char *v = cfg_get(key);
    return !v || *v != '0';
}

static int areas_shared(void) {
    const char *v = cfg_get("TOTK_COOP");
    return v && (!strncmp(v, "host:", 5) || !strncmp(v, "join:", 5)) && is_on("TOTK_PEER_CENTRES");
}

uint64_t res_coop_pool_extra_bytes(void) { return areas_shared() ? (uint64_t)FRIENDS * AREA_POOL_MIB << 20 : 0; }

// Room for the actors of each friend's area: a whole shipped heap per friend.
uint64_t coop_actor_heap_kib(uint64_t shipped_kib) {
    static int told;
    uint64_t kib = areas_shared() ? FRIENDS * shipped_kib : 0;
    if (kib && !told++)
        rt_log("coop: room for %d friends' areas: actors +%llu MiB, memory pool +%d MiB", FRIENDS, (unsigned long long)(kib >> 10),
               FRIENDS * AREA_POOL_MIB);
    return kib;
}

// Texture room comes on top of what a texture pack asks for (own_kib), and grows with it: a friend's area holds the pack's
// textures too. It is for one friend's far area, not all of them: with a 4K pack the room for three was 12 GiB, and in a heap
// that size the game never lets old textures go, so the graphics card's memory filled up. TOTK_COOP_TEX_AREAS (test) sets how many.
uint64_t coop_tex_heap_kib(uint64_t own_kib, uint64_t shipped_kib) {
    static int told;
    if (!areas_shared()) return 0;
    const char *v = getenv("TOTK_COOP_TEX_AREAS");
    int areas = v ? atoi(v) : 1;
    areas = areas < 1 ? 1 : areas > FRIENDS ? FRIENDS : areas;
    uint64_t kib = (uint64_t)areas * (AREA_TEX_MIB << 10) * (shipped_kib + own_kib) / shipped_kib;
    if (!told++) rt_log("coop: room for %d friend's area: textures +%llu MiB", areas, (unsigned long long)(kib >> 10));
    return kib;
}

// A quick load would put one player's world back under everyone else's. TOTK_QUICKSAVE_COOP_TEST=1 allows quick save for test
// scripts, whose QUICKSAVE line stands for an autosave.
int coop_quicksave_want(int want) {
    static int told;
    const char *session = cfg_get("TOTK_COOP"), *test = cfg_get("TOTK_QUICKSAVE_COOP_TEST");
    if (!want || !session || !*session || (test && atoi(test) > 0)) return want;
    if (!told++) rt_log("quicksave: off in an online session");
    return 0;
}
