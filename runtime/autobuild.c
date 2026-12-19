// Autobuild share codes in the game (autobuild.h): the loaded save's Autobuild history in guest memory, read for the
// Autobuild tab and written by an import.
//
// The idea and the first version of the history write are upstream pull request #1228 (valentderah/totk-pc-recomp,
// "Add in-game .cai and .txt Autobuild blueprint import", by kaiyao7, MIT): the heap scan for the blob magic, the
// insert rule of a full history (autobuild_rotate_ages, its bp_rotate_ages) and dropping the cached draft pictures.
// This port's version was rebuilt on what game 1.2.1 holds in memory (measured with a probe on a save whose history
// was 8 of 30 entries, 2026-12-19):
//
//   - The history is AutoBuilder.Draft.Content: 30 entries in five arrays. A free entry has no blob, age -1 and a zero
//     camera; the game fills the lowest free entry. Upstream's version expected all 30 filled.
//   - The drafts the game works with are 60 blobs of 6688 bytes, both copies of an entry side by side (entry i at
//     2i and 2i + 1). In front of them is a table of 60 {u64 6688, pointer} records, the first 30 pointing at each
//     entry's first copy and the next 30 at its second, and right after them the entries' used sizes as u32 (6688 or
//     0 for a free one). The table is what finds the drafts: it points at the address right after itself.
//   - A second form of the drafts is in memory too, packed like the save file ({u32 size; blob} with no room for a
//     free entry). It is not written: an entry that was free has no room there.
//   - Index (the ages: 0 is the card drawn first, -1 a free entry), CameraPos and CameraAt are each two copies of the
//     array, the second right after the first. The page draws in Index order, so the ages are written last.
//   - The favourite marks (IsFavorite) were not found in memory: a full history reads them from the save file whose
//     ages match the ones in memory, and refuses the import when none does (the player saves first).
//
// Every write goes to both copies, checks the shape it found first and keeps the old bytes, so a write that fails
// half way puts everything back. Nothing depends on a fixed address.
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "autobuild.h"
#include "autobuild_code.h"
#include "blueprint_cai.h"
#include "cfg.h"
#include "fs.h"
#include "host.h"
#include "platform/platform.h"

enum {
    N = AB_SLOTS,
    PAR_STRIDE = BPC_BLOB_SIZE * 2,     // an entry: two copies of the blob
    DESC_BYTES = 2 * N * 16,            // the {u64 size, pointer} records in front of the blobs
    AGES_BYTES = N * 4,
    CAM_BYTES = N * 12,
    HITS_MAX = 8192,
};
#define WINDOW (48ull << 20)   // how far from the parsed drafts the ages and cameras are looked for (found 2-3 MiB away)

// ---- guest memory: host memory on this port, read and written after asking each page's state

static int guest_read(uint64_t a, void *out, uint64_t n) {
    uint64_t end = 0;
    if (!a) return 0;
    int st = plat_mem_state(a, a + n, &end);
    if ((st != PLAT_PROT_RW && st != PLAT_PROT_READ) || end < a + n) return 0;
    memcpy(out, (const void *)(uintptr_t)a, (size_t)n);
    return 1;
}

// A page the runtime froze read-only (write-watch) is made writable for the copy and put back, as cheats.c does.
static int guest_write(uint64_t a, const void *from, uint64_t n) {
    const uint8_t *p = from;
    for (uint64_t done = 0; done < n;) {
        uint64_t page = (a + done) & ~0xFFFull;
        uint64_t part = page + 0x1000 - (a + done);
        if (part > n - done) part = n - done;
        uint64_t end = 0;
        int st = plat_mem_state(page, page + 1, &end);
        if (st != PLAT_PROT_RW && st != PLAT_PROT_READ) return 0;
        int frozen = st == PLAT_PROT_READ;
        if (frozen && !plat_mem_protect(page, 0x1000, PLAT_PROT_RW)) return 0;
        memcpy((void *)(uintptr_t)(a + done), p + done, (size_t)part);
        if (frozen) plat_mem_protect(page, 0x1000, PLAT_PROT_READ);
        done += part;
    }
    return 1;
}

// Calls fn for each readable range of [lo, hi) until it returns nonzero.
static void each_readable(uint64_t lo, uint64_t hi, int (*fn)(uint64_t at, uint64_t len, void *ctx), void *ctx) {
    uint64_t at = lo;
    while (at < hi) {
        uint64_t end = 0;
        int st = plat_mem_state(at, hi, &end);
        if (st != PLAT_PROT_RW && st != PLAT_PROT_READ) {
            at = end > at ? end : hi;
            continue;
        }
        uint64_t to = end > hi ? hi : end;
        if (to > at && fn(at, to - at, ctx)) return;
        at = to;
    }
}

// ---- finding the history

typedef struct {
    uint64_t par;          // entry 0's first blob
    uint64_t sizes;        // the used sizes after the 60 blobs
    int size_copies;       // 2 when the 30 sizes are there twice (both written), else 1
    uint64_t ages;         // Index, first copy; the second is right after it
    uint64_t pos, at;      // CameraPos and CameraAt, first copies; 0 when not found
    int filled[N];
    int nfilled;
} Hist;

typedef struct { uint64_t *out; int n, cap; } Hits;

static int magic_range(uint64_t at, uint64_t len, void *v) {
    Hits *h = v;
    const uint8_t *p = (const uint8_t *)(uintptr_t)at;
    const uint8_t *hit = memchr(p, 'C', (size_t)len);
    while (hit && h->n < h->cap) {
        size_t off = (size_t)(hit - p);
        if (off + 6 <= len && !memcmp(hit, "CmbAct", 6)) h->out[h->n++] = at + off;
        size_t s = off + 1;
        hit = s < len ? memchr(p + s, 'C', (size_t)(len - s)) : NULL;
    }
    return h->n >= h->cap;
}

static int cmp_u64(const void *x, const void *y) {
    uint64_t a = *(const uint64_t *)x, b = *(const uint64_t *)y;
    return a < b ? -1 : a > b;
}

// The drafts at base: the 60 records in front of them point at every entry's two copies, and the sizes after them are
// 6688 for an entry whose copies hold a blueprint and 0 for a free one. Fills h's par, sizes, filled and nfilled.
static int drafts_shape(uint64_t base, Hist *h) {
    static uint64_t desc[2 * N * 2];
    if (base < DESC_BYTES || !guest_read(base - DESC_BYTES, desc, DESC_BYTES)) return 0;
    for (int i = 0; i < 2 * N; i++) {
        uint64_t want = base + (uint64_t)(i < N ? 2 * i : 2 * (i - N) + 1) * BPC_BLOB_SIZE;
        if (desc[2 * i] != BPC_BLOB_SIZE || desc[2 * i + 1] != want) return 0;
    }
    uint64_t sizes = base + 2ull * N * BPC_BLOB_SIZE;
    uint32_t sz[2 * N];
    if (!guest_read(sizes, sz, sizeof sz)) return 0;
    int k = 0;
    for (int i = 0; i < N; i++) {
        if (sz[i] != 0 && sz[i] != BPC_BLOB_SIZE) return 0;
        h->filled[i] = sz[i] == BPC_BLOB_SIZE;
        if (h->filled[i]) {
            uint8_t a[12], b[12];
            uint64_t e = base + (uint64_t)i * PAR_STRIDE;
            if (!guest_read(e, a, 12) || !guest_read(e + BPC_BLOB_SIZE, b, 12) || memcmp(a, "CmbAct", 6) ||
                memcmp(a, b, 12) || a[8] != BPC_VERSION)
                return 0;
            k++;
        }
    }
    h->par = base;
    h->sizes = sizes;
    h->size_copies = !memcmp(sz, sz + N, N * 4) ? 2 : 1;
    h->nfilled = k;
    return 1;
}

// Index: 30 int32 where the filled entries hold 0..k-1 once each and the free ones -1, and the same 30 again right
// after. Every match is counted: a shape that matches twice identifies nothing.
typedef struct { const Hist *h; uint64_t hit; int count; uint64_t all[4]; } AgesFind;

static int ages_ok(const int32_t *v, const Hist *h) {
    uint32_t seen = 0;
    for (int i = 0; i < N; i++) {
        if (!h->filled[i]) {
            if (v[i] != -1) return 0;
            continue;
        }
        if (v[i] < 0 || v[i] >= h->nfilled || (seen >> v[i] & 1u)) return 0;
        seen |= 1u << v[i];
    }
    return 1;
}

static int ages_range(uint64_t at, uint64_t len, void *vctx) {
    AgesFind *c = vctx;
    if (len < 2 * AGES_BYTES) return 0;
    const uint8_t *p = (const uint8_t *)(uintptr_t)at;
    int first = 0;
    while (first < N && !c->h->filled[first]) first++;
    for (uint64_t o = (4 - (at & 3)) & 3; o + 2 * AGES_BYTES <= len; o += 4) {
        int32_t v0;
        memcpy(&v0, p + o + 4 * (uint64_t)first, 4);
        if (v0 < 0 || v0 >= c->h->nfilled) continue;   // the cheap test first
        if (memcmp(p + o, p + o + AGES_BYTES, AGES_BYTES)) continue;
        int32_t v[N];
        memcpy(v, p + o, sizeof v);
        if (!ages_ok(v, c->h)) continue;
        if (c->count < 4) c->all[c->count] = at + o;
        c->count++;
        c->hit = at + o;
        o += 2 * AGES_BYTES - 4;
    }
    return c->count > 1;
}

// CameraPos and CameraAt: 30 vectors where a free entry's is zero and a filled one's is a finite nonzero vector, and
// the same 30 again right after. Two such arrays are expected; the position is the one farther from the build (the
// game's look-at point lies between the camera and the build's centre, in every draft checked).
typedef struct { const Hist *h; uint64_t hit[4]; int count; } CamFind;

static int cam_ok(const float *v, const Hist *h) {
    for (int i = 0; i < N; i++) {
        const float *x = v + 3 * i;
        int zero = x[0] == 0.0f && x[1] == 0.0f && x[2] == 0.0f;
        if (!h->filled[i]) {
            if (!zero) return 0;
            continue;
        }
        if (zero || !isfinite(x[0]) || !isfinite(x[1]) || !isfinite(x[2])) return 0;
        if (fabsf(x[0]) > 1e5f || fabsf(x[1]) > 1e5f || fabsf(x[2]) > 1e5f) return 0;
    }
    return 1;
}

static int cam_range(uint64_t at, uint64_t len, void *vctx) {
    CamFind *c = vctx;
    if (len < 2 * CAM_BYTES) return 0;
    const uint8_t *p = (const uint8_t *)(uintptr_t)at;
    int first = 0;
    while (first < N && !c->h->filled[first]) first++;
    for (uint64_t o = (4 - (at & 3)) & 3; o + 2 * CAM_BYTES <= len; o += 4) {
        float x[3];
        memcpy(x, p + o + 12 * (uint64_t)first, 12);
        if ((x[0] == 0.0f && x[1] == 0.0f && x[2] == 0.0f) || !isfinite(x[1])) continue;
        if (memcmp(p + o, p + o + CAM_BYTES, CAM_BYTES)) continue;
        float v[3 * N];
        memcpy(v, p + o, sizeof v);
        if (!cam_ok(v, c->h)) continue;
        if (c->count < 4) c->hit[c->count] = at + o;
        c->count++;
        o += 2 * CAM_BYTES - 4;
    }
    return c->count > 4;
}

static float vlen(uint64_t a) {
    float x[3] = {0, 0, 0};
    guest_read(a, x, 12);
    return sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
}

static int save_index(int slot, int32_t ages[N], uint32_t *fav, int *has_fav);
static uint64_t g_ages_known;   // the Index array chosen earlier this session, kept while it still fits

static int find_history(Hist *h, char *detail, size_t cap) {
    memset(h, 0, sizeof *h);
    const RtGuestLayout *L = mem_layout();
    if (!L || !L->heap.size) return AB_ERR_NO_SAVE;
    static uint64_t hits[HITS_MAX];
    Hits found = {hits, 0, HITS_MAX};
    uint64_t t0 = plat_now_ns();
    each_readable(L->heap.base, L->heap.base + L->heap.size, magic_range, &found);
    qsort(hits, (size_t)found.n, sizeof hits[0], cmp_u64);
    // Entry k's first copy is 2k blobs after the drafts' start, for the k a hit belongs to.
    int nd = 0;
    Hist cand;
    for (int i = 0; i < found.n && nd < 2; i++)
        for (int k = 0; k < 2 * N && nd < 2; k++) {
            if (hits[i] < (uint64_t)k * BPC_BLOB_SIZE) break;
            uint64_t base = hits[i] - (uint64_t)k * BPC_BLOB_SIZE;
            if (nd && base == h->par) continue;
            memset(&cand, 0, sizeof cand);
            if (!drafts_shape(base, &cand)) continue;
            if (!nd) *h = cand;
            nd++;
        }
    if (nd != 1 || !h->nfilled) {
        rt_log("autobuild: %d draft arrays among %d blueprints in memory%s", nd, found.n,
               nd == 1 ? ", with no entry" : "");
        snprintf(detail, cap, "%s", nd > 1 ? "two histories in memory" : "no history in memory");
        return nd > 1 ? AB_ERR_NO_SAVE : AB_ERR_EMPTY;
    }
    uint64_t lo = h->par > WINDOW ? h->par - WINDOW : 0, hi = h->par + WINDOW;
    AgesFind af = {h, 0, 0, {0}};
    each_readable(lo, hi, ages_range, &af);
    // More than one array can have the shape (the game keeps another 30-entry list beside it, 0..k-1 in entry order).
    // The one chosen earlier this session wins while it still fits; else the one equal to a save file's Index, which
    // is the save the game loaded.
    if (af.count > 1 && af.count <= 4) {
        uint64_t pick = 0;
        int picks = 0;
        for (int k = 0; k < af.count; k++)
            if (af.all[k] == g_ages_known) pick = af.all[k], picks = 1;
        for (int slot = 0; slot < 6 && !pick; slot++) {
            int32_t file[N];
            uint32_t fav;
            int has_fav;
            if (!save_index(slot, file, &fav, &has_fav)) continue;
            for (int k = 0; k < af.count; k++) {
                int32_t live[N];
                if (guest_read(af.all[k], live, sizeof live) && !memcmp(live, file, sizeof live) &&
                    af.all[k] != pick) {
                    pick = af.all[k];
                    picks++;
                }
            }
        }
        if (picks == 1) {
            af.hit = pick;
            af.count = 1;
        }
    }
    if (af.count != 1) {
        rt_log("autobuild: %d Index arrays near %#llx fit %d filled entries and none is told apart by a save file",
               af.count, (unsigned long long)h->par, h->nfilled);
        snprintf(detail, cap, "the history order was not found");
        return af.count > 1 ? AB_ERR_NEEDS_SAVE : AB_ERR_NO_SAVE;
    }
    g_ages_known = af.hit;
    h->ages = af.hit;
    CamFind cf = {h, {0}, 0};
    each_readable(lo, hi, cam_range, &cf);
    if (cf.count == 2) {
        int first = 0;
        while (!h->filled[first]) first++;
        uint64_t a = cf.hit[0] + 12ull * (uint64_t)first, b = cf.hit[1] + 12ull * (uint64_t)first;
        int a_out = vlen(a) >= vlen(b);
        h->pos = a_out ? cf.hit[0] : cf.hit[1];
        h->at = a_out ? cf.hit[1] : cf.hit[0];
    }
    rt_log("autobuild: history %d/%d in %.0f ms: drafts %#llx (sizes x%d), order %#llx, camera %#llx/%#llx (%d arrays)",
           h->nfilled, N, (double)(plat_now_ns() - t0) / 1e6, (unsigned long long)h->par, h->size_copies,
           (unsigned long long)h->ages, (unsigned long long)h->pos, (unsigned long long)h->at, cf.count);
    return 0;
}

// ---- the save file's favourite marks, for a full history

static uint32_t fd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// The Index array and IsFavorite mask of one save slot's progress.sav. 0 when the file or the Index is missing.
static int save_index(int slot, int32_t ages[N], uint32_t *fav, int *has_fav) {
    const RtConfig *c = rt_config();
    if (!c || !c->profile) return 0;
    uint64_t uid[2] = {0, 0};
    account_uid(uid);
    char path[PLAT_PATH_MAX];
    snprintf(path, sizeof path, "%s/save/%016llx%016llx/slot_%02d/progress.sav", c->profile,
             (unsigned long long)uid[1], (unsigned long long)uid[0], slot);
    uint64_t size = 0;
    uint8_t *d = plat_file_read(path, &size);
    if (!d) return 0;
    int ok = 0;
    *has_fav = 0;
    *fav = 0;
    if (size >= 0x40) {
        uint32_t data_off = fd32(d + 8), ages_off = 0, fav_off = 0;
        for (uint64_t pos = 0x20; pos + 8 <= data_off && pos + 8 <= size; pos += 8) {
            uint32_t hash = fd32(d + pos), off = fd32(d + pos + 4);
            if (hash == 0xD27F8651u) ages_off = off;   // AutoBuilder.Draft.Content.Index
            if (hash == 0x67F4B46Bu) fav_off = off;    // AutoBuilder.Draft.Content.IsFavorite
        }
        if (ages_off && (uint64_t)ages_off + 4 + AGES_BYTES <= size && fd32(d + ages_off) == N) {
            memcpy(ages, d + ages_off + 4, AGES_BYTES);
            ok = 1;
        }
        if (ok && fav_off && (uint64_t)fav_off + 8 <= size && fd32(d + fav_off) == N) {
            *fav = fd32(d + fav_off + 4) & ((1u << N) - 1u);
            *has_fav = 1;
        }
    }
    free(d);
    return ok;
}

// The IsFavorite mask of the save slot whose Index array equals live: that file is the save the game loaded and has
// not changed since. 0 when no file matches (the history changed since the last save).
static int favourites_from_save(const int32_t live[N], uint32_t *mask) {
    for (int slot = 0; slot < 6; slot++) {
        int32_t ages[N];
        uint32_t fav;
        int has_fav;
        if (save_index(slot, ages, &fav, &has_fav) && has_fav && !memcmp(ages, live, sizeof ages)) {
            *mask = fav;
            return 1;
        }
    }
    return 0;
}

// ---- the worker

enum { REQ_NONE, REQ_IMPORT_TEXT, REQ_IMPORT_FILE, REQ_EXPORT, REQ_LIST };

static PlatMutex g_lock = PLAT_MUTEX_INIT;
static int g_busy;
static enum AbStatus g_status;
static char g_detail[200];
static AbEntry g_hist[N];
static int g_nhist;

static struct {
    int kind;
    char *text;
    size_t n;
    char path[PLAT_PATH_MAX];
    int entry;
} g_req;

static void finish(enum AbStatus st, const char *detail) {
    plat_mutex_lock(&g_lock);
    g_status = st;
    snprintf(g_detail, sizeof g_detail, "%s", detail ? detail : "");
    g_busy = 0;
    plat_mutex_unlock(&g_lock);
}

// The entries of h in display order into g_hist.
static void list_history(const Hist *h) {
    AbEntry e[N];
    int32_t ages[N];
    int n = 0;
    if (!guest_read(h->ages, ages, sizeof ages)) return;
    for (int age = 0; age < N; age++)
        for (int i = 0; i < N; i++) {
            if (!h->filled[i] || ages[i] != age) continue;
            static uint8_t blob[BPC_BLOB_SIZE];
            BpcBlueprint bp;
            AbEntry *x = &e[n];
            memset(x, 0, sizeof *x);
            x->filled = 1, x->age = age, x->entry = i, x->favourite = -1;
            if (!guest_read(h->par + (uint64_t)i * PAR_STRIDE, blob, sizeof blob) ||
                bpc_parse(blob, sizeof blob, &bp) != BPC_OK) {
                snprintf(x->summary, sizeof x->summary, "?");
            } else {
                x->parts = bp.actors;
                snprintf(x->first, sizeof x->first, "%s", bp.names[0]);
                // "Name x3, Other, ..." in part order, each name once
                size_t used = 0;
                for (int k = 0; k < bp.actors && used + 1 < sizeof x->summary; k++) {
                    int dup = 0, count = 0;
                    for (int j = 0; j < k; j++) dup |= !strcmp(bp.names[j], bp.names[k]);
                    if (dup) continue;
                    for (int j = k; j < bp.actors; j++) count += !strcmp(bp.names[j], bp.names[k]);
                    int w = snprintf(x->summary + used, sizeof x->summary - used, count > 1 ? "%s%s x%d" : "%s%s",
                                     used ? ", " : "", bp.names[k], count);
                    if (w < 0) break;
                    used += (size_t)w;
                }
            }
            n++;
        }
    plat_mutex_lock(&g_lock);
    memcpy(g_hist, e, sizeof e[0] * (size_t)n);
    g_nhist = n;
    plat_mutex_unlock(&g_lock);
}

// The camera a draft is pictured with, for a blueprint that came without one: on the build's centre line, above and
// in front of it, as the game's own drafts are (every one checked looked at the build from +z, 20-40 degrees up, with
// the look-at point on the line from the camera to the centre). The distance follows the bounding box.
static void synth_camera(const uint8_t *blob, float cam[6]) {
    float bb[6];
    memcpy(bb, blob + 6144, sizeof bb);
    float dx = bb[3] - bb[0], dy = bb[4] - bb[1], dz = bb[5] - bb[2];
    float r = 0.5f * sqrtf(dx * dx + dy * dy + dz * dz);
    if (!(r > 0.5f)) r = 0.5f;
    if (r > 200.0f) r = 200.0f;
    float cx = 0.5f * (bb[0] + bb[3]), cy = 0.5f * (bb[1] + bb[4]), cz = 0.5f * (bb[2] + bb[5]);
    float d = 16.0f * r, s = 0.42f, c = 0.91f;   // about 25 degrees up
    cam[0] = cx, cam[1] = cy + d * s, cam[2] = cz + d * c;
    cam[3] = cx, cam[4] = cy + 0.88f * d * s, cam[5] = cz + 0.88f * d * c;
}

// The game draws each draft's picture once and keeps it as <profile>/cache/<i>/icon/Draft_NNN.png, NNN the entry.
// The changed entry's picture is removed so the game draws it again from the new blob.
static void drop_picture(int entry) {
    const RtConfig *c = rt_config();
    if (!c || !c->profile) return;
    int removed = 0;
    for (int i = 0; i < 8; i++) {
        char path[PLAT_PATH_MAX];
        snprintf(path, sizeof path, "%s/cache/%d/icon/Draft_%03d.png", c->profile, i, entry);
        if (plat_fs_kind(path) == PLAT_FS_FILE && plat_fs_unlink(path) == 0) removed++;
    }
    if (removed) rt_log("autobuild: dropped %d cached picture(s) of entry %d, the game draws it again", removed, entry);
}

static void do_import(const uint8_t *full, int has_camera) {
    char detail[200] = "";
    BpcBlueprint bp;
    if (bpc_parse(full, BPC_BLOB_SIZE, &bp) != BPC_OK) {
        finish(AB_ERR_INPUT, "not a blueprint");
        return;
    }
    const char *bad = NULL;
    if (!autobuild_parts_ok(&bp, cfg_bool("TOTK_AUTOBUILD_ANY_PARTS"), romfs_file_exists, &bad)) {
        char rel[160];
        snprintf(rel, sizeof rel, "Pack/Actor/%s.pack.zs", bad);
        rt_log("autobuild: refused: part %s is %s", bad,
               romfs_file_exists(rel) ? "a character" : "not in this game's files");
        finish(AB_ERR_PARTS, bad);
        return;
    }
    if (frame_step_world_us() < 0) {
        finish(AB_ERR_NO_SAVE, "no save is loaded");
        return;
    }
    Hist h;
    int st = find_history(&h, detail, sizeof detail);
    if (st) {
        finish((enum AbStatus)st, detail);
        return;
    }
    int32_t ages[N], rotated[N];
    if (!guest_read(h.ages, ages, sizeof ages)) {
        finish(AB_ERR_NO_SAVE, "the history order cannot be read");
        return;
    }
    int target;
    if (h.nfilled < N) {
        target = autobuild_fill_ages(ages, rotated);
        // The game fills the lowest free entry; its size must agree that it is free.
        if (target < 0 || h.filled[target]) {
            finish(AB_ERR_NO_SAVE, "the history order does not fit its entries");
            return;
        }
    } else {
        uint32_t fav = 0;
        if (!favourites_from_save(ages, &fav)) {
            rt_log("autobuild: the history is full and no save file has its order; the favourites are unknown");
            finish(AB_ERR_NEEDS_SAVE, "");
            return;
        }
        target = autobuild_rotate_ages(ages, fav, rotated);
        if (target < 0) {
            finish(AB_ERR_ALL_FAVS, "");
            return;
        }
        rt_log("autobuild: history full, %d favourite(s); entry %d (the oldest free card) is replaced",
               __builtin_popcount(fav), target);
    }
    // A new entry needs a camera, or its picture is drawn from the origin looking at the origin. A replaced one keeps
    // its old camera when the arrays were not found, which is only a wrong framing.
    float cam[6];
    if (has_camera) memcpy(cam, full + BPC_BLOB_SIZE, sizeof cam);
    else synth_camera(full, cam);
    if (!h.pos && !h.filled[target]) {
        finish(AB_ERR_WRITE, "the camera arrays were not found");
        return;
    }

    // Keep everything that is about to change, then write: the two copies of the blob, its used size, the camera,
    // and the order last.
    static uint8_t old_par[PAR_STRIDE];
    uint8_t old_pos[2][12], old_at[2][12];
    uint32_t old_size[2] = {0, 0};
    const uint64_t par = h.par + (uint64_t)target * PAR_STRIDE;
    const uint64_t size_at[2] = {h.sizes + 4ull * (uint64_t)target, h.sizes + 4ull * (uint64_t)(N + target)};
    int kept = guest_read(par, old_par, PAR_STRIDE);
    for (int c = 0; c < h.size_copies; c++) kept &= guest_read(size_at[c], &old_size[c], 4);
    for (int c = 0; c < 2 && h.pos; c++)
        kept &= guest_read(h.pos + (uint64_t)c * CAM_BYTES + 12ull * (uint64_t)target, old_pos[c], 12) &&
                guest_read(h.at + (uint64_t)c * CAM_BYTES + 12ull * (uint64_t)target, old_at[c], 12);
    if (!kept) {
        finish(AB_ERR_WRITE, "the history cannot be read");
        return;
    }
    const uint32_t size = BPC_BLOB_SIZE;
    int ok = guest_write(par, full, BPC_BLOB_SIZE) && guest_write(par + BPC_BLOB_SIZE, full, BPC_BLOB_SIZE);
    for (int c = 0; ok && c < h.size_copies; c++) ok = guest_write(size_at[c], &size, 4);
    for (int c = 0; ok && c < 2 && h.pos; c++)
        ok = guest_write(h.pos + (uint64_t)c * CAM_BYTES + 12ull * (uint64_t)target, cam, 12) &&
             guest_write(h.at + (uint64_t)c * CAM_BYTES + 12ull * (uint64_t)target, cam + 3, 12);
    // The order last: the page draws by it, so it changes only once the entry it points at is complete.
    ok = ok && guest_write(h.ages, rotated, AGES_BYTES) && guest_write(h.ages + AGES_BYTES, rotated, AGES_BYTES);
    if (!ok) {
        guest_write(h.ages, ages, AGES_BYTES);
        guest_write(h.ages + AGES_BYTES, ages, AGES_BYTES);
        guest_write(par, old_par, PAR_STRIDE);
        for (int c = 0; c < h.size_copies; c++) guest_write(size_at[c], &old_size[c], 4);
        for (int c = 0; c < 2 && h.pos; c++) {
            guest_write(h.pos + (uint64_t)c * CAM_BYTES + 12ull * (uint64_t)target, old_pos[c], 12);
            guest_write(h.at + (uint64_t)c * CAM_BYTES + 12ull * (uint64_t)target, old_at[c], 12);
        }
        rt_log("autobuild: a write failed; entry %d and the order were put back", target);
        finish(AB_ERR_WRITE, "");
        return;
    }
    rt_log("autobuild: %s (%d parts) is the newest card, entry %d%s", bp.names[0], bp.actors, target,
           has_camera ? "" : " (camera made from its size)");
    drop_picture(target);
    h.filled[target] = 1;
    if (h.nfilled < N) h.nfilled++;
    list_history(&h);
    finish(AB_IMPORTED, bp.names[0]);
}

static void do_export(int entry, const char *cai_path) {
    char detail[200] = "";
    Hist h;
    int st = find_history(&h, detail, sizeof detail);
    if (st) {
        finish((enum AbStatus)st, detail);
        return;
    }
    if (entry < 0 || entry >= N || !h.filled[entry]) {
        finish(AB_ERR_INPUT, "that card is empty");
        return;
    }
    static uint8_t full[AB_FULL_SIZE];
    memset(full, 0, sizeof full);
    if (!guest_read(h.par + (uint64_t)entry * PAR_STRIDE, full, BPC_BLOB_SIZE)) {
        finish(AB_ERR_NO_SAVE, "the card cannot be read");
        return;
    }
    if (h.pos) {
        guest_read(h.pos + 12ull * (uint64_t)entry, full + BPC_BLOB_SIZE, 12);
        guest_read(h.at + 12ull * (uint64_t)entry, full + BPC_BLOB_SIZE + 12, 12);
    } else {
        float cam[6];
        synth_camera(full, cam);
        memcpy(full + BPC_BLOB_SIZE, cam, sizeof cam);
    }
    BpcBlueprint bp;
    if (bpc_parse(full, BPC_BLOB_SIZE, &bp) != BPC_OK) {
        finish(AB_ERR_INPUT, "the card is not a blueprint this port can share");
        return;
    }
    static char code[AB_CODE_MAX];
    size_t n = ab_encode(full, code, sizeof code);
    if (!n || !plat_clipboard_set(code)) {
        finish(AB_ERR_WRITE, "the clipboard cannot be set");
        return;
    }
    if (cai_path && *cai_path && !ab_write_cai(cai_path, full)) {
        rt_log("autobuild: cannot write %s", cai_path);
        finish(AB_ERR_WRITE, cai_path);
        return;
    }
    rt_log("autobuild: entry %d (%s, %d parts) copied as a %zu-character code%s%s", entry, bp.names[0], bp.actors, n,
           cai_path && *cai_path ? " and written to " : "", cai_path && *cai_path ? cai_path : "");
    list_history(&h);
    finish(AB_EXPORTED, cai_path && *cai_path ? cai_path : "");
}

static void worker(void *arg) {
    (void)arg;
    int kind = g_req.kind;
    if (kind == REQ_IMPORT_TEXT || kind == REQ_IMPORT_FILE) {
        static uint8_t full[AB_FULL_SIZE];
        int cam = 0;
        const char *why = "";
        int ok = kind == REQ_IMPORT_TEXT ? ab_decode(g_req.text, g_req.n, full, &cam, &why)
                                         : ab_read_file(g_req.path, full, &cam, &why);
        free(g_req.text);
        g_req.text = NULL;
        if (!ok) {
            rt_log("autobuild: %s: %s", kind == REQ_IMPORT_FILE ? g_req.path : "pasted text", why);
            finish(AB_ERR_INPUT, why);
            return;
        }
        do_import(full, cam);
    } else if (kind == REQ_EXPORT) {
        do_export(g_req.entry, g_req.path);
    } else {
        char detail[200] = "";
        Hist h;
        int st = find_history(&h, detail, sizeof detail);
        if (st) {
            finish((enum AbStatus)st, detail);
            return;
        }
        list_history(&h);
        finish(AB_LISTED, "");
    }
}

static int start(int kind, const char *text, size_t n, const char *path, int entry) {
    plat_mutex_lock(&g_lock);
    if (g_busy) {
        plat_mutex_unlock(&g_lock);
        return 0;
    }
    g_busy = 1;
    g_status = AB_BUSY;
    g_detail[0] = 0;
    plat_mutex_unlock(&g_lock);
    g_req.kind = kind;
    g_req.entry = entry;
    g_req.text = NULL;
    g_req.n = 0;
    snprintf(g_req.path, sizeof g_req.path, "%s", path ? path : "");
    if (text) {
        g_req.text = malloc(n ? n : 1);
        if (!g_req.text) {
            finish(AB_ERR_INPUT, "out of memory");
            return 1;
        }
        memcpy(g_req.text, text, n);
        g_req.n = n;
    }
    if (!plat_thread_spawn(worker, NULL, "autobuild", 1u << 20)) {
        free(g_req.text);
        g_req.text = NULL;
        finish(AB_ERR_WRITE, "no thread");
    }
    return 1;
}

int autobuild_request_import_text(const char *text, size_t n) {
    if (!text || !n || n > AB_FILE_MAX) {
        plat_mutex_lock(&g_lock);
        g_status = AB_ERR_INPUT;
        snprintf(g_detail, sizeof g_detail, "%s", n ? "the text is too long to be a code" : "the clipboard is empty");
        plat_mutex_unlock(&g_lock);
        return 1;
    }
    return start(REQ_IMPORT_TEXT, text, n, NULL, 0);
}
int autobuild_request_import_file(const char *path) { return start(REQ_IMPORT_FILE, NULL, 0, path, 0); }
int autobuild_request_export(int entry, const char *cai_path) { return start(REQ_EXPORT, NULL, 0, cai_path, entry); }
int autobuild_request_list(void) { return start(REQ_LIST, NULL, 0, NULL, 0); }

enum AbStatus autobuild_status(char *detail, size_t cap) {
    plat_mutex_lock(&g_lock);
    enum AbStatus st = g_status;
    if (detail && cap) snprintf(detail, cap, "%s", g_detail);
    plat_mutex_unlock(&g_lock);
    return st;
}

int autobuild_history_copy(AbEntry out[AB_SLOTS]) {
    plat_mutex_lock(&g_lock);
    int n = g_nhist;
    memcpy(out, g_hist, sizeof g_hist[0] * (size_t)n);
    plat_mutex_unlock(&g_lock);
    return n;
}

// ---- test hooks: TOTK_TEST_AUTOBUILD=<file> imports that file once the world has run 10 s;
// TOTK_TEST_AUTOBUILD_EXPORT=<path> then copies the newest card out to that .cai file (and the code to the log).

void autobuild_tick(void) {
    static int stage;   // 0 waiting, 1 importing, 2 listing, 3 exporting, 4 done
    if (stage >= 4) return;
    const char *in = cfg_get("TOTK_TEST_AUTOBUILD");
    const char *out = cfg_get("TOTK_TEST_AUTOBUILD_EXPORT");
    int has_in = in && *in, has_out = out && *out;
    if (!has_in && !has_out) {
        stage = 4;
        return;
    }
    if (frame_step_world_us() < 10000000) return;
    char detail[200];
    enum AbStatus st = autobuild_status(detail, sizeof detail);
    if (st == AB_BUSY) return;
    switch (stage) {
    case 0:
        stage = 1;
        if (has_in) {
            autobuild_request_import_file(in);
            return;
        }
        // fall through: nothing to import
    case 1:
        if (has_in) rt_log("autobuild test: import ended in %d (%s)", (int)st, detail);
        stage = has_out ? 2 : 4;
        if (has_out) autobuild_request_list();
        return;
    case 2: {
        AbEntry e[N];
        int n = autobuild_history_copy(e);
        stage = n ? 3 : 4;
        if (n) autobuild_request_export(e[0].entry, out);
        else rt_log("autobuild test: no card to export (%d, %s)", (int)st, detail);
        return;
    }
    default:
        stage = 4;
        rt_log("autobuild test: export ended in %d (%s)", (int)st, detail);
    }
}
