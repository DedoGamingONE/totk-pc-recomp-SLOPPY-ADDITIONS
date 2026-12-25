// HD texture packs for the menu's Texture packs tab (texpacks.h): the packs among the mods read at start, and the
// import of a downloaded pack archive into the mods folder.
//
// Unpack into a private directory on the mods volume. Only publish the validated RomFS, by one non-replacing
// rename. A wrapper's other mods, code and cheats must never become part of the installed pack.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "texpacks.h"
#include "texpack_scale.h"
#include "folder_pick.h"

#define STAGING ".texpack-import-"
#define HDPACKS_V1_GROW_KIB 3419000u

int texpacks_staging(const char *name) { return !strncmp(name, STAGING, sizeof STAGING - 1); }

typedef struct { uint64_t count, bytes; } Inventory;
static int count_texture(const char *name, int kind, uint64_t size, void *ctx) {
    Inventory *inv = ctx;
    size_t n = strlen(name);
    if (kind == PLAT_FS_FILE && size && n > 5 && !strcasecmp(name + n - 5, ".txtg")) {
        inv->count++;
        inv->bytes += size;
    }
    return 1;
}

uint64_t texpacks_inspect(const char *romfs, int *hdpack_4k) {
    *hdpack_4k = 0;
    uint64_t grow = res_heapdef_file_tex_grow_kib(romfs);
    if (!grow) return 0;
    char dir[4096];
    Inventory inv = {0};
    if (snprintf(dir, sizeof dir, "%s/TexToGo", romfs) >= (int)sizeof dir || plat_fs_kind(dir) != PLAT_FS_DIR ||
        plat_fs_list(dir, count_texture, &inv) != PLAT_FS_OK || !inv.count) return 0;
    // The full HDPacks 4K v1.0 payload, independent of the archive name or compression. A heap patch alone
    // must not make the menu report that the player has the pack.
    *hdpack_4k = grow == HDPACKS_V1_GROW_KIB && inv.count == 10407 && inv.bytes == 6941198653ull;
    return grow;
}

static int only_cb(const char *name, int kind, uint64_t size, void *ctx) {   // *ctx: 0 at the top, 1 in System; 2 TexToGo is there; -1 no
    int *at = ctx, in_system = *at & 1, dir = kind == PLAT_FS_DIR;
    (void)size;
    if (in_system ? dir && (!strcasecmp(name, "HeapSize") || !strcasecmp(name, "Resource")) : dir && !strcasecmp(name, "System")) return 1;
    if (!in_system && dir && !strcasecmp(name, "TexToGo")) { *at |= 2; return 1; }
    *at = -1;
    return 0;
}
int texpacks_only(const char *romfs) {
    char dir[4096];
    int top = 0, in_system = 1;
    if (plat_fs_list(romfs, only_cb, &top) != PLAT_FS_OK || top != 2) return 0;
    if (snprintf(dir, sizeof dir, "%s/System", romfs) >= (int)sizeof dir) return 0;
    return plat_fs_kind(dir) != PLAT_FS_DIR || (plat_fs_list(dir, only_cb, &in_system) == PLAT_FS_OK && in_system == 1);
}

// ---- the import
static PlatMutex lock = PLAT_MUTEX_INIT;
static TexPacksState state = TEXPACKS_IDLE;
static char text[1024];
static uint64_t started_ms, done_secs;

static void set_state(TexPacksState s, const char *fmt, const char *a, const char *b) {
    plat_mutex_lock(&lock);
    state = s;
    snprintf(text, sizeof text, fmt, a ? a : "", b ? b : "");
    if (s != TEXPACKS_UNPACKING) done_secs = (plat_now_ms() - started_ms) / 1000;
    plat_mutex_unlock(&lock);
}

TexPacksState texpacks_import_state(char *out, size_t cap, uint64_t *seconds) {
    plat_mutex_lock(&lock);
    TexPacksState s = state;
    if (out && cap) snprintf(out, cap, "%s", text);
    if (seconds) *seconds = s == TEXPACKS_UNPACKING ? (plat_now_ms() - started_ms) / 1000 : done_secs;
    plat_mutex_unlock(&lock);
    return s;
}

// Deletes path and everything under it. Links (junctions) are removed, never followed.
static int remove_cb(const char *name, int kind, uint64_t size, void *ctx);
static void remove_tree(const char *path) {
    if (plat_fs_kind(path) == PLAT_FS_DIR) {
        plat_fs_list(path, remove_cb, (void *)path);
        plat_fs_rmdir(path);
    } else {
        plat_fs_unlink(path);
    }
}
static int remove_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    char p[4096];
    if (snprintf(p, sizeof p, "%s/%s", (const char *)ctx, name) >= (int)sizeof p) return 1;
    if (kind == PLAT_FS_DIR) remove_tree(p);
    else if (kind == PLAT_FS_LINK) {
        if (plat_fs_rmdir(p) != PLAT_FS_OK) plat_fs_unlink(p);
    }
    else plat_fs_unlink(p);
    return 1;
}

// Find the shallowest RomFS. Two at the same depth need a choice the importer cannot make.
typedef struct { char found[4096]; int best, ambiguous; } Find;
static void find_root(const char *dir, int depth, Find *f);
typedef struct { const char *dir; int depth; Find *f; } FindCtx;
static int find_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    FindCtx *c = ctx;
    if (kind != PLAT_FS_DIR || !strcasecmp(name, "romfs")) return 1;
    char p[4096];
    if (snprintf(p, sizeof p, "%s/%s", c->dir, name) < (int)sizeof p) find_root(p, c->depth + 1, c->f);
    return 1;
}
static void find_root(const char *dir, int depth, Find *f) {
    if (depth > 4 || (f->best >= 0 && depth > f->best)) return;
    char r[4096];
    // "romfs" or "RomFS" (HDPacks' spelling), for file systems that tell case apart
    if ((snprintf(r, sizeof r, "%s/romfs", dir) < (int)sizeof r && plat_fs_kind(r) == PLAT_FS_DIR) ||
        (snprintf(r, sizeof r, "%s/RomFS", dir) < (int)sizeof r && plat_fs_kind(r) == PLAT_FS_DIR)) {
        f->ambiguous = f->best == depth;
        snprintf(f->found, sizeof f->found, "%s", r);
        f->best = depth;
        return;
    }
    FindCtx c = {dir, depth, f};
    plat_fs_list(dir, find_cb, &c);
}

// Only ordinary files and directories may be installed. Validate before opening a table in the extracted tree.
typedef struct { char path[4096]; int ok; } Tree;
static int check_entry(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    Tree *t = ctx;
    size_t n = strlen(t->path);
    if (kind == PLAT_FS_LINK || snprintf(t->path + n, sizeof t->path - n, "/%s", name) >= (int)(sizeof t->path - n))
        t->ok = 0;
    else if (kind == PLAT_FS_DIR && plat_fs_list(t->path, check_entry, t) != PLAT_FS_OK)
        t->ok = 0;
    t->path[n] = 0;
    return t->ok;
}

static const char *base_name(const char *p) {
    const char *b = p;
    for (const char *q = p; *q; q++)
        if (*q == '/' || *q == '\\') b = q + 1;
    return b;
}

static void import_main(void *arg) {
    char *archive = arg, tmp[2304], dest[2304], name[256], err[512] = "";
    char unpack[2400], ready[2400], romfs[2450];
    const char *mods = mods_dir();
    int created = 0;
    if (!*mods || snprintf(name, sizeof name, "%s", base_name(archive)) >= (int)sizeof name) {
        snprintf(err, sizeof err, "check the mods folder and shorten the archive name");
        goto fail;
    }
    char *dot = strrchr(name, '.');
    if (!dot || dot == name || (strcasecmp(dot, ".zip") && strcasecmp(dot, ".7z") && strcasecmp(dot, ".rar"))) {
        snprintf(err, sizeof err, "choose a ZIP, 7z or RAR archive");
        goto fail;
    }
    *dot = 0;
    if (name[0] == '.' || strchr(name, '|') || strlen(name) > 248) {
        snprintf(err, sizeof err, "rename the archive using a shorter, visible mod name without |");
        goto fail;
    }
    plat_file_mkdir_p(mods);
    snprintf(tmp, sizeof tmp, "%s/" STAGING "%u-%llu", mods, plat_process_id(), (unsigned long long)plat_now_ns());
    snprintf(unpack, sizeof unpack, "%s/archive", tmp);
    snprintf(ready, sizeof ready, "%s/ready", tmp);
    snprintf(romfs, sizeof romfs, "%s/romfs", ready);
    // Room for the unpacked pack: the archive's textures are compressed already, so it unpacks to about its own size.
    int64_t size = plat_file_size(archive);
    uint64_t free_bytes = 0, total = 0;
    if (size > 0 && plat_fs_space(mods, &free_bytes, &total) && free_bytes < (uint64_t)size + (uint64_t)size / 4) {
        snprintf(err, sizeof err, "%llu MB free in the mods folder's drive, about %llu MB needed",
                 (unsigned long long)(free_bytes >> 20), (unsigned long long)(((uint64_t)size + (uint64_t)size / 4) >> 20));
        goto fail;
    }
    if (size <= 0) {
        snprintf(err, sizeof err, "the archive is empty or unreadable");
        goto fail;
    }
    created = plat_fs_mkdir(tmp) == PLAT_FS_OK;
    if (!created || plat_fs_mkdir(unpack) != PLAT_FS_OK || plat_fs_mkdir(ready) != PLAT_FS_OK) {
        snprintf(err, sizeof err, "cannot create a temporary folder in the mods folder");
        goto fail;
    }
    rt_log("texpacks: unpacking %s (%lld MB) into %s", archive, (long long)(size >> 20), unpack);
    if (!plat_unpack(archive, unpack, err, sizeof err)) goto fail;
    Find f = {.best = -1};
    find_root(unpack, 0, &f);
    if (f.best < 0 || f.ambiguous) {
        snprintf(err, sizeof err, "%s", f.ambiguous ? "multiple RomFS folders found. Choose a single pack."
                                                    : "no RomFS folder found. Choose the full texture archive.");
        goto fail;
    }
    Tree tree = {.ok = 1};
    snprintf(tree.path, sizeof tree.path, "%s", f.found);
    if (plat_fs_list(tree.path, check_entry, &tree) != PLAT_FS_OK || !tree.ok) {
        snprintf(err, sizeof err, "the texture folder contains links or unreadable paths");
        goto fail;
    }
    int hd;
    uint64_t grow = texpacks_inspect(f.found, &hd);
    if (!grow || (grow == HDPACKS_V1_GROW_KIB && !hd)) {
        snprintf(err, sizeof err, "choose the full pack with TexToGo textures and a texture heap table, not a patch");
        goto fail;
    }
    if (plat_fs_rename(f.found, romfs, 1) != PLAT_FS_OK) {
        snprintf(err, sizeof err, "cannot prepare the texture folder");
        goto fail;
    }
    int status = PLAT_FS_EXISTS;
    for (int k = 1; status == PLAT_FS_EXISTS && k <= 99; k++) {
        if (k == 1) snprintf(dest, sizeof dest, "%s/%s", mods, name);
        else snprintf(dest, sizeof dest, "%s/%s (%d)", mods, name, k);
        if (strlen(dest) + sizeof "/romfs" > sizeof ((ModInfo *)0)->romfs) {
            snprintf(err, sizeof err, "the mod path is too long. Shorten the archive name.");
            goto fail;
        }
        if (plat_fs_kind(dest) == PLAT_FS_MISSING) status = plat_fs_rename(ready, dest, 1);
    }
    if (status != PLAT_FS_OK) {
        snprintf(err, sizeof err, "cannot install the pack. Check write access or rename the archive.");
        goto fail;
    }
    remove_tree(tmp);
    rt_log("texpacks: %s unpacked to %s; it loads at the next start", archive, dest);
    set_state(TEXPACKS_DONE, "%s", base_name(dest), NULL);
    free(archive);
    return;
fail:
    if (created) remove_tree(tmp);
    rt_log("texpacks: importing %s failed: %s", archive, err);
    set_state(TEXPACKS_FAILED, "%s", err, NULL);
    free(archive);
}

static void picked(const char *path, void *ctx) {
    (void)ctx;
    if (!path) {
        set_state(TEXPACKS_IDLE, "%s", "", NULL);
        return;
    }
    char *copy = strdup(path);
    plat_mutex_lock(&lock);
    started_ms = plat_now_ms();
    plat_mutex_unlock(&lock);
    set_state(TEXPACKS_UNPACKING, "%s", base_name(path), NULL);
    if (!copy || !plat_thread_spawn(import_main, copy, "texpack import", 0)) {
        free(copy);
        set_state(TEXPACKS_FAILED, "%s", "cannot start the import thread", NULL);
    }
}

static int begin_import(void) {
    plat_mutex_lock(&lock);
    int busy = state == TEXPACKS_PICKING || state == TEXPACKS_UNPACKING;
    if (!busy) state = TEXPACKS_PICKING;
    plat_mutex_unlock(&lock);
    return !busy;
}

void texpacks_import_file(const char *path) {
    if (begin_import()) picked(path, NULL);
}

void texpacks_import_start(const char *type_name) {
    if (begin_import()) file_pick("", type_name, "zip;7z;rar", picked, NULL);
}

// ---- the 1440p copy (texpacks_scale_start)
static PlatMutex scale_lock = PLAT_MUTEX_INIT;
static TexPacksState scale_state = TEXPACKS_IDLE;
static char scale_text[1024];
static volatile uint64_t scale_done, scale_total;

static void scale_set(TexPacksState s, const char *t) {
    plat_mutex_lock(&scale_lock);
    scale_state = s;
    snprintf(scale_text, sizeof scale_text, "%s", t);
    plat_mutex_unlock(&scale_lock);
}

TexPacksState texpacks_scale_state(char *out, size_t cap, uint64_t *done, uint64_t *total) {
    plat_mutex_lock(&scale_lock);
    TexPacksState s = scale_state;
    if (out && cap) snprintf(out, cap, "%s", scale_text);
    if (done) *done = scale_done;
    if (total) *total = scale_total;
    plat_mutex_unlock(&scale_lock);
    return s;
}

void texpacks_copy_name(const char *name, char *out, size_t cap) { snprintf(out, cap, "%s (1440p)", name); }

static int is_txtg(const char *name) {
    size_t n = strlen(name);
    return n > 5 && !strcasecmp(name + n - 5, ".txtg");
}

// The longest side of a .txtg file's top mip from its header; 0 when unreadable or no texture.
static unsigned file_longest_side(const char *path) {
    uint8_t head[16];
    PlatFile *f = plat_file_open(path);
    if (!f) return 0;
    int64_t got = plat_file_pread(f, head, sizeof head, 0);
    plat_file_close(f);
    return got == (int64_t)sizeof head ? txtg_longest_side(head, sizeof head) : 0;
}

// One walk serves both passes: plan (counts the files and the bytes the copy may need) and the copy itself.
typedef struct {
    int copy, linked;           // copy: write the files; linked: hard links work on this drive
    uint64_t files, bytes, over_bytes;   // plan: every file, their bytes, the bytes of the textures to shrink
    uint64_t scaled, linked_files, copied;
    char first[4096];           // plan: a file to try a hard link with
    char err[512];
} Walk;

static void walk_dir(Walk *w, const char *src, const char *dst, int in_textogo);
typedef struct { Walk *w; const char *src, *dst; int in_textogo; } WalkCtx;

static int write_copy(const char *from, const char *to) {
    uint64_t n = 0;
    uint8_t *b = plat_file_read(from, &n);
    if (!b) return plat_file_size(from) == 0 && plat_file_write(to, "", 0);
    int ok = plat_file_write(to, b, (size_t)n);
    free(b);
    return ok;
}

static int walk_cb(const char *name, int kind, uint64_t size, void *ctx) {
    WalkCtx *c = ctx;
    Walk *w = c->w;
    char from[4096], to[4096];
    if (snprintf(from, sizeof from, "%s/%s", c->src, name) >= (int)sizeof from ||
        (c->dst && snprintf(to, sizeof to, "%s/%s", c->dst, name) >= (int)sizeof to)) {
        snprintf(w->err, sizeof w->err, "a path in the pack is too long");
        return 0;
    }
    if (kind == PLAT_FS_DIR) {
        if (w->copy && plat_fs_mkdir(to) != PLAT_FS_OK) {
            snprintf(w->err, sizeof w->err, "cannot create a folder in the copy");
            return 0;
        }
        walk_dir(w, from, w->copy ? to : NULL, c->in_textogo || !strcasecmp(name, "TexToGo"));
        return !w->err[0];
    }
    if (kind != PLAT_FS_FILE) return 1;   // the import never installs links; leave any other entry out
    int texture = c->in_textogo && is_txtg(name);
    if (!w->copy) {
        w->files++;
        w->bytes += size;
        if (texture && file_longest_side(from) > TEXPACK_LIMIT_1440P) w->over_bytes += size;
        if (!w->first[0]) snprintf(w->first, sizeof w->first, "%s", from);
        return 1;
    }
    if (texture && file_longest_side(from) > TEXPACK_LIMIT_1440P) {
        uint64_t n = 0;
        uint8_t *in = plat_file_read(from, &n), *out = NULL;
        size_t out_n = 0;
        TxtgScaleResult r = in ? txtg_scale(in, (size_t)n, TEXPACK_LIMIT_1440P, &out, &out_n) : TXTG_MALFORMED;
        if (r != TXTG_SCALED) rt_log("texpacks: %s kept at full size (%s)", from, r == TXTG_UNSAFE ? "mip layout" : "not understood");
        int ok = r == TXTG_SCALED && plat_file_write(to, out, out_n);
        free(in);
        free(out);
        if (r == TXTG_SCALED) {
            if (!ok) {
                snprintf(w->err, sizeof w->err, "cannot write a texture into the copy. Check the free space.");
                return 0;
            }
            w->scaled++;
            plat_mutex_lock(&scale_lock);
            scale_done++;
            plat_mutex_unlock(&scale_lock);
            return 1;
        }
    }
    if (w->linked && plat_fs_link(from, to) == PLAT_FS_OK) w->linked_files++;
    else if (write_copy(from, to)) w->copied++;
    else {
        snprintf(w->err, sizeof w->err, "cannot copy a file into the copy. Check the free space.");
        return 0;
    }
    plat_mutex_lock(&scale_lock);
    scale_done++;
    plat_mutex_unlock(&scale_lock);
    return 1;
}

static void walk_dir(Walk *w, const char *src, const char *dst, int in_textogo) {
    WalkCtx c = {w, src, dst, in_textogo};
    if (plat_fs_list(src, walk_cb, &c) != PLAT_FS_OK && !w->err[0])
        snprintf(w->err, sizeof w->err, "cannot read the pack's folder %s", src);
}

typedef struct { char romfs[2048], name[256]; } ScaleJob;

static void scale_main(void *arg) {
    ScaleJob *job = arg;
    const char *mods = mods_dir();
    char copy_name[300], dest[2400], tmp[2304], ready[2400], romfs[2450], probe[2450];
    Walk *w = calloc(1, sizeof *w);
    int created = 0;
    if (!w) {
        scale_set(TEXPACKS_FAILED, "out of memory");
        free(job);
        return;
    }
    texpacks_copy_name(job->name, copy_name, sizeof copy_name);
    if (!*mods || snprintf(dest, sizeof dest, "%s/%s", mods, copy_name) >= (int)sizeof dest ||
        strlen(dest) + sizeof "/romfs" > sizeof ((ModInfo *)0)->romfs) {
        snprintf(w->err, sizeof w->err, "the mod path is too long. Shorten the pack's folder name.");
        goto fail;
    }
    if (plat_fs_kind(dest) != PLAT_FS_MISSING) {
        snprintf(w->err, sizeof w->err, "\"%s\" is already in the mods folder. Delete it to make a new one.", copy_name);
        goto fail;
    }
    walk_dir(w, job->romfs, NULL, 0);
    if (w->err[0]) goto fail;
    if (!w->over_bytes) {
        snprintf(w->err, sizeof w->err, "no texture in this pack is larger than 1440 pixels");
        goto fail;
    }
    plat_mutex_lock(&scale_lock);
    scale_total = w->files;
    plat_mutex_unlock(&scale_lock);

    snprintf(tmp, sizeof tmp, "%s/" STAGING "%u-%llu", mods, plat_process_id(), (unsigned long long)plat_now_ns());
    snprintf(ready, sizeof ready, "%s/ready", tmp);
    snprintf(romfs, sizeof romfs, "%s/romfs", ready);
    snprintf(probe, sizeof probe, "%s/link-probe", tmp);
    created = plat_fs_mkdir(tmp) == PLAT_FS_OK;
    if (!created || plat_fs_mkdir(ready) != PLAT_FS_OK || plat_fs_mkdir(romfs) != PLAT_FS_OK) {
        snprintf(w->err, sizeof w->err, "cannot create a temporary folder in the mods folder");
        goto fail;
    }
    // Hard links cost no room; without them (another drive, FAT) every file is copied.
    w->linked = plat_fs_link(w->first, probe) == PLAT_FS_OK;
    if (w->linked) plat_fs_unlink(probe);
    // A shrunk texture keeps at most a third of its bytes: its top mip alone is three quarters of them.
    uint64_t need = w->over_bytes / 3 + (w->linked ? 0 : w->bytes - w->over_bytes) + (64ull << 20);
    uint64_t free_bytes = 0, total = 0;
    if (plat_fs_space(mods, &free_bytes, &total) && free_bytes < need) {
        snprintf(w->err, sizeof w->err, "%llu MB free in the mods folder's drive, about %llu MB needed",
                 (unsigned long long)(free_bytes >> 20), (unsigned long long)(need >> 20));
        goto fail;
    }
    rt_log("texpacks: making a 1440p copy of %s (%llu files, %llu MB to shrink, %s)", job->romfs,
           (unsigned long long)w->files, (unsigned long long)(w->over_bytes >> 20), w->linked ? "hard links" : "copies");
    w->copy = 1;
    walk_dir(w, job->romfs, romfs, 0);
    if (w->err[0]) goto fail;
    if (plat_fs_rename(ready, dest, 1) != PLAT_FS_OK) {
        snprintf(w->err, sizeof w->err, "cannot move the copy into place. Check write access to the mods folder.");
        goto fail;
    }
    remove_tree(tmp);
    rt_log("texpacks: 1440p copy done as %s: %llu textures shrunk, %llu files linked, %llu copied; it loads at the "
           "next start", dest, (unsigned long long)w->scaled, (unsigned long long)w->linked_files,
           (unsigned long long)w->copied);
    scale_set(TEXPACKS_DONE, copy_name);
    free(w);
    free(job);
    return;
fail:
    if (created) remove_tree(tmp);
    rt_log("texpacks: the 1440p copy of %s failed: %s", job->romfs, w->err);
    scale_set(TEXPACKS_FAILED, w->err);
    free(w);
    free(job);
}

int texpacks_scale_start(const char *romfs, const char *name) {
    plat_mutex_lock(&scale_lock);
    int busy = scale_state == TEXPACKS_UNPACKING;
    if (!busy) {
        scale_state = TEXPACKS_UNPACKING;
        scale_text[0] = 0;
        scale_done = scale_total = 0;
    }
    plat_mutex_unlock(&scale_lock);
    if (busy) return 0;
    ScaleJob *job = calloc(1, sizeof *job);
    if (!job || snprintf(job->romfs, sizeof job->romfs, "%s", romfs) >= (int)sizeof job->romfs ||
        snprintf(job->name, sizeof job->name, "%s", name) >= (int)sizeof job->name ||
        !plat_thread_spawn(scale_main, job, "texpack 1440p", 0)) {
        free(job);
        scale_set(TEXPACKS_FAILED, "cannot start the copy");
    }
    return 1;
}
