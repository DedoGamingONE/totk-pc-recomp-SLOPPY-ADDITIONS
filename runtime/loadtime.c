// In-game loading screens timed: save loads, fast travel, shrine and Depths entries, respawns. A load is the game's
// loading fade (LoadingFade_00, the screen quicksave.c also reads) from the frame it opens to the moment the HUD
// (PlayerStatus_00) is back with the fade closed, once the HUD has stayed BACK_MS (as quicksave.c reads the end of a
// load); a HUD hidden by an event after the fade ends the load at the fade's close plus that wait. Each load logs
// one line with its time, the frames presented, the RomFS files opened and bytes read and the host zstd work in it,
// and adds a line to <profile>/loading-screens.txt, so two builds or settings can be compared on the same scripted
// loads (tools/run_game.py with TOTK_MAP_TRAVEL_TEST, map_travel.c travel_test).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "host.h"
#include "input.h"
#include "loadtime.h"
#include "platform/platform.h"

#define POLL_MS 50          // the screens are looked at this often: a load's ends are this exact
#define BACK_MS 500         // the HUD back this long ends the load (quicksave.c BACK_MS)
#define NO_HUD_MS 10000     // the fade closed and no HUD this long: the load ended at the fade's close (an event)
#define MAX_LOAD_MS 600000  // a fade open this long is not a load: no line

static struct {
    int state;                         // 0 idle, 1 the fade is open, 2 the fade closed, the HUD awaited
    uint64_t begun, closed, back, next_poll;
    uint64_t files, bytes, zcalls, zout, zns, frames;
    unsigned n;                        // loads so far
} T;

static void finish(uint64_t end) {
    uint64_t files, bytes, zcalls, zout, zns;
    romfs_read_totals(&files, &bytes);
    ov_zstd_totals(&zcalls, &zout, &zns);
    double s = (double)(end - T.begun) / 1000.0;
    files -= T.files, bytes -= T.bytes, zcalls -= T.zcalls, zout -= T.zout, zns -= T.zns;
    T.n++;
    rt_log("load %u: %.2f s, %llu frames; RomFS %.1f MiB in %llu files; zstd %.2f s for %.1f MiB in %llu calls "
           "(%.1f s after the guest started)",
           T.n, s, (unsigned long long)T.frames, bytes / 1048576.0, (unsigned long long)files, zns / 1e9,
           zout / 1048576.0, (unsigned long long)zcalls, (double)(kern_now_ns() - rt_guest_start_ns) / 1e9);
    const char *prof = rt_config()->profile;
    char path[PLAT_PATH_MAX];
    if (!prof || snprintf(path, sizeof path, "%s/loading-screens.txt", prof) >= (int)sizeof path) return;
    char line[512], when[32];
    struct tm tm;
    plat_local_time(&tm);
    snprintf(when, sizeof when, "%04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
             tm.tm_min, tm.tm_sec);
    int n = snprintf(line, sizeof line, "%s  %s  load %u  %.2f s  %llu frames  romfs %.1f MiB %llu files  zstd %.2f s "
                     "%.1f MiB %llu calls\n", when, rt_port_version, T.n, s, (unsigned long long)T.frames,
                     bytes / 1048576.0, (unsigned long long)files, zns / 1e9, zout / 1048576.0,
                     (unsigned long long)zcalls);
    if (n <= 0 || n >= (int)sizeof line) return;
    uint64_t old_n = 0;
    char *old = (char *)plat_file_read(path, &old_n);
    if (old && old_n > (1u << 20)) old_n = 0;   // past 1 MiB the list starts again
    char *all = (char *)malloc(old_n + (size_t)n);
    if (all) {
        if (old_n) memcpy(all, old, old_n);
        memcpy(all + old_n, line, (size_t)n);
        plat_file_write(path, all, old_n + (size_t)n);
        free(all);
    }
    free(old);
}

void loadtime_frame(void) {
    if (T.state) T.frames++;
    uint64_t now = plat_now_ms();
    if (now < T.next_poll) return;
    T.next_poll = now + POLL_MS;
    int fade = menu_ui_open("LoadingFade_00");
    if (!T.state) {
        if (!fade) return;
        T.state = 1, T.begun = now, T.frames = 0;
        romfs_read_totals(&T.files, &T.bytes);
        ov_zstd_totals(&T.zcalls, &T.zout, &T.zns);
        return;
    }
    if (fade) {   // (again) open: a load can close and reopen its fade
        T.state = 1, T.back = 0;
        if (now - T.begun > MAX_LOAD_MS) T.state = 0;
        return;
    }
    if (T.state == 1) T.state = 2, T.closed = now, T.back = 0;
    if (menu_ui_open("PlayerStatus_00")) {
        if (!T.back) T.back = now;
        if (now - T.back >= BACK_MS) finish(T.back), T.state = 0;
    } else {
        T.back = 0;
        if (now - T.closed >= NO_HUD_MS) finish(T.closed), T.state = 0;
    }
}
