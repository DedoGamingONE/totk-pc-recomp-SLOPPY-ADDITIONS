// cheats.c, cheat_vm.c and mods_rebuild.c against a folder of made up mods, driven only by what cheats.h offers. The
// rest of the runtime is stood in for here. Prints everything they say and do; tests/cheats_files_check.py compares it.
//
// check <folder>: <folder>/mods.txt has a mod a line, "<enabled 0|1> <folder's name>"; settings.txt "<key> <value>";
// sets.txt the names of the patch sets; exefs/main starts like an NSO; game/build-cache is that folder of an install.
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "cfg.h"
#include "cheats.h"
#include "host.h"
#include "input.h"
#include "mods.h"
#include "platform/platform.h"

static char root[512];
static uint8_t heap[0x1000] __attribute__((aligned(4096)));
static uint8_t image[0x3000] __attribute__((aligned(4096)));

static FILE *open_in(const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, name);
    return fopen(path, "rb");
}

// What is said, without the folder of this run and with one kind of separator
static void say(const char *fmt, ...) {
    char line[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    for (char *p = line; *p; p++) if (*p == '\\') *p = '/';
    for (char *p; (p = strstr(line, root));) memmove(p, p + strlen(root), strlen(p + strlen(root)) + 1);
    puts(line);
}

// ---- settings
static char keys[256][64], values[256][64];
static int settings;
static void settings_read(void) {
    FILE *f = open_in("settings.txt");
    while (f && settings < 256 && fscanf(f, "%63s %63s", keys[settings], values[settings]) == 2) settings++;
    if (f) fclose(f);
}
const char *cfg_get(const char *key) {
    for (int i = 0; i < settings; i++) if (!strcmp(keys[i], key)) return values[i];
    return NULL;
}
const char *cfg_value(const char *key) { const char *v = cfg_get(key); return v ? v : ""; }
void cfg_set(const char *key, const char *value) { say("setting %s = %s", key, value); }
const RtConfig *rt_config(void) {
    static RtConfig c;
    static char exefs[600];
    snprintf(exefs, sizeof exefs, "%s/exefs", root);
    c.exefs = exefs;
    c.seconds = atoi(cfg_value("seconds"));
    return &c;
}

// ---- the game: its image is one page of code, one of constants and one of data
int ldr_count(void) { return 1; }
const RtLoaded *ldr_module(int i) {
    static RtLoaded m;
    (void)i;
    m.base = (uintptr_t)image, m.size = sizeof image, m.text_end = 0xF00;
    return &m;
}
int ldr_plugins_gone(uint32_t *key) { int n = atoi(cfg_value("gone")); if (n) *key ^= 0x55u; return n; }
const RtGuestLayout *mem_layout(void) { static RtGuestLayout l; l.heap.base = (uintptr_t)heap; return &l; }
uint32_t mem_query(uint64_t a, RtMemoryInfo *out) {
    memset(out, 0, sizeof *out);
    if (a < (uintptr_t)heap || a >= (uintptr_t)heap + sizeof heap) return 1;
    out->base = (uintptr_t)heap, out->size = sizeof heap, out->state = 1, out->perm = 3;
    return 0;
}
int plat_mem_state(uint64_t addr, uint64_t limit, uint64_t *end) { (void)addr; *end = limit; return PLAT_PROT_RW; }
int plat_mem_protect(uint64_t addr, uint64_t n, int prot) { (void)addr; (void)n; (void)prot; return 1; }

// ---- the patch sets
static char sets[256][64];
static int sets_n, set_on[256];
int rt_patch_set(const char *name) {
    for (int i = 0; i < sets_n; i++) if (!strcmp(sets[i], name)) return i;
    return -1;
}
int rt_patch_enabled(int set) { return set_on[set]; }
void rt_patch_switch(int set, int on) { set_on[set] = on; say("patch set %s %d", sets[set], on); }

// ---- the mods
static ModInfo mods[64];
static int mods_n;
void mods_scan(void) {
    FILE *f = open_in("mods.txt");
    char name[200];
    int enabled;
    while (f && mods_n < 64 && fscanf(f, "%d %199[^\r\n]", &enabled, name) == 2) {
        ModInfo *m = &mods[mods_n++];
        snprintf(m->name, sizeof m->name, "%s", name);
        m->enabled = enabled;
        char folder[1024];
        struct stat st;
        snprintf(folder, sizeof folder, "%s/mods/%s/cheats", root, name);
        if (!stat(folder, &st)) snprintf(m->cheats, sizeof m->cheats, "%s", folder);
    }
    if (f) fclose(f);
}
int mods_count(void) { return mods_n; }
ModInfo *mods_at(int i) { return &mods[i]; }
int mods_exefs_pending(uint32_t *key) { int n = atoi(cfg_value("exefs")); if (n) *key ^= 0x77u; return n; }
int mods_merge_pending(uint32_t *key) { int n = atoi(cfg_value("merge")); if (n) *key ^= 0x99u; return n; }

// ---- the system
int plat_exe_path(char *out, size_t cap) { return snprintf(out, cap, "%s/game/totk.exe", root) < (int)cap; }
PlatFile *plat_file_open(const char *path) { return (PlatFile *)fopen(path, "rb"); }
void plat_file_close(PlatFile *f) { fclose((FILE *)f); }
int64_t plat_file_pread(PlatFile *f, void *buf, uint32_t n, uint64_t off) {
    fseek((FILE *)f, (long)off, SEEK_SET);
    return (int64_t)fread(buf, 1, n, (FILE *)f);
}
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    size_t n = (size_t)ftell(f);
    rewind(f);
    uint8_t *p = malloc(n + 1);
    n = fread(p, 1, n, f);
    p[n] = 0, fclose(f);
    if (size) *size = n;
    return p;
}
int plat_file_write(const char *path, const void *data, size_t n) {
    say("write %s: %.*s", path, (int)n, (const char *)data);
    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(data, 1, n, f) == n;
    if (f) fclose(f);
    return ok;
}
int plat_file_exists(const char *path) { struct stat st; return !stat(path, &st); }
int plat_fs_unlink(const char *path) { say("unlink %s", path); return remove(path) ? PLAT_FS_ERROR : PLAT_FS_OK; }
int plat_fs_list(const char *dir, int (*cb)(const char *, int, uint64_t, void *), void *ctx) {
    DIR *d = opendir(dir);
    if (!d) return PLAT_FS_ERROR;
    for (struct dirent *e; (e = readdir(d));) {
        char path[1024];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (e->d_name[0] == '.' || stat(path, &st)) continue;
        if (!cb(e->d_name, S_ISDIR(st.st_mode) ? PLAT_FS_DIR : PLAT_FS_FILE, (uint64_t)st.st_size, ctx)) break;
    }
    closedir(d);
    return PLAT_FS_OK;
}
int plat_spawn(const char *const *argv, const char *cwd) {
    for (int i = 0; argv[i]; i++) say("start %d: %s", i, argv[i]);
    say("start in %s", cwd);
    return atoi(cfg_value("spawns"));
}
_Noreturn void plat_exit(int code) { say("the game ends with %d", code); exit(code); }
void prof_write(void) { say("profile written"); }
void rt_log(const char *fmt, ...) {
    char line[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    say("log: %s", line);
}
void rt_fatal(const char *fmt, ...) { say("fatal: %s", fmt); exit(3); }

static uint64_t held;
void input_poll(uint64_t *b, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) { *b = held, *lx = *ly = *rx = *ry = 0; }

static uint32_t sum(const uint8_t *p, size_t n) {
    uint32_t h = 7;
    while (n--) h = h * 31 + *p++;
    return h;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    snprintf(root, sizeof root, "%s", argv[1]);
    for (char *p = root; *p; p++) if (*p == '\\') *p = '/';
    settings_read();
    FILE *f = open_in("sets.txt");
    while (f && sets_n < 256 && fscanf(f, "%63s", sets[sets_n]) == 1) sets_n++;
    if (f) fclose(f);

    cheats_init();
    say("file %s, %d cheats, rebuild %d", cheats_file(), cheats_count(), cheats_rebuild_pending());
    say("outside: %d %d", cheats_info(-1) != NULL, cheats_info(cheats_count()) != NULL);
    for (int i = 0; i < cheats_count(); i++) {
        const CheatInfo *c = cheats_info(i);
        char text[80];
        say("%d %s/%s: kind %d on %d key %s buttons %s (%s)", i, c->mod, c->name, c->kind, cheats_on(i), c->key,
            cheats_buttons(c->buttons, text, sizeof text), c->note);
    }
    static const uint64_t pads[] = {0, 0x1, 0x3, 0x300, 0xFFFFFF, 0x40, 0, 0x2000};
    for (int round = 0; round < 3; round++) {
        for (uint64_t frame = round ? 100 : 58; frame < (round ? 108 : 66); frame++) {
            held = pads[frame & 7];
            cheats_frame(frame);
            say("frame %d: %08X %08X", (int)frame, sum(heap, sizeof heap), sum(image, sizeof image));
        }
        for (int i = 0; round < 2 && i < cheats_count(); i++) if ((i + round) % 3) cheats_set(i, !cheats_on(i));
    }
    cheats_set(-1, 1), cheats_set(cheats_count(), 1);
    cheats_rebuild_allow();
    return 0;
}
