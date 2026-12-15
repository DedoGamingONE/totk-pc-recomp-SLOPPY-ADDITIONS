// The TotK Companion: a window outside the game for saves, mods, the map and bug reports (installer/companion,
// docs/companion.md). The game only starts it; it holds no network code, reads nothing back and never waits.
//
// It runs with the setup's Python, the way update.c starts selfupdate: build-cache/rebuild.txt names the command of
// the setup's rebuild (installer/steps.py rebuild_command). On Windows and in a source build that is
// "<python> -c <boot> <release folder> ...": line 1 the Python (pythonw, so no console opens), line 4 the folder that
// holds installer/, both relative to the install folder for the build kit. The companion starts as
// "<python> -c BOOT <folder> --page <page> --install ." in the install folder. In the Linux AppImage rebuild.txt names
// the AppImage file and "--rebuild"; its AppRun starts the companion for "--companion" (tools/make_release_linux.py).
//
// A companion that already runs takes the page and the new process exits (installer/companion/instance.py), so
// pressing the row twice shows one window.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "companion.h"
#include "host.h"
#include "platform/platform.h"

#define BOOT "import os, runpy, sys; sys.path.insert(0, os.path.abspath(sys.argv.pop(1))); " \
             "runpy.run_module('installer.companion', run_name='__main__', alter_sys=True)"

typedef struct {
    char dir[PLAT_PATH_MAX];            // the install folder, with a trailing separator
    char python[PLAT_PATH_MAX + 64];    // Windows/source: the Python; AppImage: the AppImage file
    char root[PLAT_PATH_MAX];           // the folder with installer/ (as rebuild.txt has it); empty for the AppImage
    int appimage;
} Command;

static int find_command(Command *c) {
    memset(c, 0, sizeof *c);
    if (!plat_exe_path(c->dir, sizeof c->dir)) return 0;
    char *cut = plat_last_sep(c->dir);
    if (!cut) return 0;
    cut[1] = 0;
    char path[PLAT_PATH_MAX + 64];
    snprintf(path, sizeof path, "%sbuild-cache/rebuild.txt", c->dir);
    uint64_t n = 0;
    char *text = (char *)plat_file_read(path, &n);
    if (!text) return 0;
    char *lines[5] = {0};
    int k = 0;
    for (char *p = text; k < 5 && p < text + n;) {
        char *e = memchr(p, '\n', (size_t)(text + n - p));
        if (!e) e = text + n;
        if (e > p && e[-1] == '\r') e[-1] = 0;
        *e = 0;
        lines[k++] = p;
        p = e + 1;
    }
    int ok = 0;
    if (k >= 2 && !strcmp(lines[1], "--rebuild")) {   // the AppImage
        c->appimage = 1;
        ok = snprintf(c->python, sizeof c->python, "%s", lines[0]) < (int)sizeof c->python;
    } else if (k >= 4 && !strcmp(lines[1], "-c")) {
        const char *at = plat_path_absolute(lines[0]) ? "" : c->dir;
        ok = snprintf(c->python, sizeof c->python, "%s%s", at, lines[0]) < (int)sizeof c->python &&
             snprintf(c->root, sizeof c->root, "%s", lines[3]) < (int)sizeof c->root;
    }
    free(text);
    if (!ok || !plat_file_exists(c->python)) return 0;
    if (c->appimage) return 1;
    const char *at = plat_path_absolute(c->root) ? "" : c->dir;
    snprintf(path, sizeof path, "%s%s/installer/companion/__main__.py", at, c->root);
    return plat_file_exists(path);
}

int companion_supported(void) {
    static int known = -1;
    if (known < 0) {
        Command c;
        known = find_command(&c);
    }
    return known;
}

int companion_open(const char *page) {
    Command c;
    if (!find_command(&c)) {
        rt_log("companion: no setup with the companion in build-cache/rebuild.txt");
        return 0;
    }
    int ok;
    if (c.appimage) {
        const char *argv[] = {c.python, "--companion", "--page", page, "--install", c.dir, NULL};
        ok = plat_spawn(argv, c.dir);
    } else {
        const char *argv[] = {c.python, "-c", BOOT, c.root, "--page", page, "--install", ".", NULL};
        ok = plat_spawn(argv, c.dir);
    }
    rt_log("companion: %s %s", page, ok ? "started" : "did not start");
    return ok;
}
