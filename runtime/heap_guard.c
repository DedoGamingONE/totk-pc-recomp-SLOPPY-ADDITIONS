// Low-memory guard for the extra texture heap: how much of it this PC can spare at this start.
//
// The game takes its whole heap at SetHeapSize (memory.c), and the graphics driver maps the texture pool as one import,
// so extra room costs memory from the first second, filled or not. Two limits hold it:
// - What the system can still hand out, page files at their largest size included. HG_KEEP_MIB of that stays free for
//   the rest of the process and the system.
// - Half of the PC's RAM: Windows lets the graphics driver share about that much of it.
//
// Only the player's own extra (tex_heap_extra_mb) is cut. What an enabled pack or a mod patch asks for in its own files
// stays whole: without that room the panic Blood Moon loops for certain, while a system short of memory often still
// copes by paging. The menu and the log then only warn.
#include <stdio.h>
#include <stdlib.h>

#include "cfg.h"
#include "heap_guard.h"
#include "host.h"
#include "platform/platform.h"

#define HG_STEP_KIB (128u << 10)   // the menu slider's step
#ifdef _WIN32
// Measured with ZGW, the 4K pack and 3840x2160 on 1.2.1: 32125 MB of process commit at frame 1800, 19060 of them the
// grown texture heap. The other 13 GB hold the rest of the game's heap and the driver's copy of about 7 GB of video memory.
#define HG_KEEP_MIB 14336u
#else
// Linux does not count a graphics card's own memory here, so the same 13 GB less those 7 and some spare (not measured).
#define HG_KEEP_MIB 8192u
#endif

uint64_t heap_guard_fit(uint64_t want_kib, uint64_t need_kib, unsigned share_pct, uint64_t room, uint64_t ram, int *low) {
    *low = 0;
    if (!want_kib) return 0;
    if (need_kib > want_kib) need_kib = want_kib;
    uint64_t keep = (uint64_t)HG_KEEP_MIB << 20;
    uint64_t most = room == UINT64_MAX ? UINT64_MAX : room > keep ? room - keep : 0;
    if (ram != UINT64_MAX && ram / 2 < most) most = ram / 2;
    if (most == UINT64_MAX) return want_kib;   // nothing known about this system
    uint64_t fit = (most >> 10) * 100 / (100 + share_pct);
    if (want_kib <= fit) return want_kib;
    *low = need_kib > fit;
    fit -= fit % HG_STEP_KIB;
    return fit > need_kib ? fit : need_kib;
}

// The system's memory is read once: every caller of a start must get the same answer (the pool, the heap table and the
// patch switches are all sized from it), and the game's own heap lowers the room as soon as it exists.
uint64_t heap_guard_tex_kib(uint64_t want_kib, uint64_t need_kib, unsigned share_pct, int *low) {
    static int state;   // 0 not read, 1 on, 2 off
    static uint64_t room, ram;
    *low = 0;
    if (!want_kib) return 0;
    if (!state) {
        const char *on = cfg_get("TOTK_TEX_HEAP_GUARD");
        state = on && *on && !atoi(on) ? 2 : 1;
        plat_mem_start_room(&room, &ram);
        // TOTK_TEST_MEM_ROOM=<room MiB>,<RAM MiB>: pretend to be a smaller PC (tests)
        const char *t = getenv("TOTK_TEST_MEM_ROOM");
        unsigned long long tr, tp;
        if (t && sscanf(t, "%llu,%llu", &tr, &tp) == 2) room = tr << 20, ram = tp << 20;
        rt_log("heap guard: %s; the system can still give %lld MiB (page files at their largest included) and has %lld MiB "
               "of RAM%s", state == 1 ? "on" : "off (TOTK_TEX_HEAP_GUARD=0)",
               room == UINT64_MAX ? -1ll : (long long)(room >> 20), ram == UINT64_MAX ? -1ll : (long long)(ram >> 20),
               t ? " (TOTK_TEST_MEM_ROOM)" : "");
    }
    if (state == 2) return want_kib;
    uint64_t kib = heap_guard_fit(want_kib, need_kib, share_pct, room, ram, low);
    static int logged;
    if ((kib < want_kib || *low) && !logged++)
        rt_log("heap guard: %llu KiB of texture heap growth wanted, %llu of them by packs and mod patches: %llu KiB given%s",
               (unsigned long long)want_kib, (unsigned long long)need_kib, (unsigned long long)kib,
               *low ? "; even that is more than this PC can spare" : "");
    return kib;
}
