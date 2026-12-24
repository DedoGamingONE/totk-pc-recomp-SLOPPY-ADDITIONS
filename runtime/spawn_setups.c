// The saved setups of the actor spawner: one text file each (spawn_setup.h has the format) in the folder "spawns" of the
// player's profile. The menu's Spawn group saves, loads and deletes them (ui/cheats_tab.cpp spawn_setup_rows).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "spawner.h"

static const char *path_of(const char *name) {   // name NULL: the folder
    static _Thread_local char p[1300];
    snprintf(p, sizeof p, name ? "%s/spawns/%s.txt" : "%s/spawns", rt_config()->profile, name ? name : "");
    return p;
}

int spawn_setup_save(const char *name, const SpawnSetup *s) {
    char text[SPAWN_TEXT];
    int n = spawn_file_name_ok(name) && spawn_name_ok(s->actor) ? spawn_setup_write(s, text, sizeof text) : -1;
    if (n >= 0) plat_file_mkdir_p(path_of(NULL));
    if (n < 0 || !plat_file_write_atomic(path_of(name), text, (size_t)n)) {
        rt_log("spawner: the setup \"%s\" was not saved", name);
        return 0;
    }
    rt_log("spawner: setup \"%s\" saved", name);
    return 1;
}

int spawn_setup_load(const char *name, SpawnSetup *out) {
    spawn_setup_init(out);
    if (!spawn_file_name_ok(name)) return -1;
    int64_t size = plat_file_size(path_of(name));
    uint64_t n = 0;
    uint8_t *text = size >= 0 && size <= SPAWN_TEXT ? plat_file_read(path_of(name), &n) : NULL;
    int bad = !text || memchr(text, 0, (size_t)n) ? 1 : spawn_setup_read((const char *)text, out);
    free(text);
    if (bad) rt_log("spawner: setup \"%s\", line %d is not valid; not loaded", name, bad);
    return bad;
}

int spawn_setup_delete(const char *name) {
    if (!spawn_file_name_ok(name)) return 0;
    plat_file_delete(path_of(name));
    int ok = !plat_file_exists(path_of(name));
    rt_log("spawner: setup \"%s\" %s", name, ok ? "deleted" : "was not deleted");
    return ok;
}

typedef struct { char (*names)[SPAWN_FILE_NAME]; int n, cap; } List;

static int take(const char *name, void *ctx) {
    List *l = ctx;
    size_t n = strlen(name) - 4;   // without ".txt"
    if (n >= SPAWN_FILE_NAME) return 1;
    memcpy(l->names[l->n], name, n), l->names[l->n][n] = 0;
    if (spawn_file_name_ok(l->names[l->n])) l->n++;
    return l->n < l->cap;
}

static int by_name(const void *a, const void *b) { return strcmp(a, b); }

int spawn_setup_list(char (*names)[SPAWN_FILE_NAME], int cap) {
    List l = {names, 0, cap};
    if (cap > 0) plat_file_list(path_of(NULL), ".txt", take, &l);
    qsort(names, (size_t)l.n, sizeof *names, by_name);
    return l.n;
}
