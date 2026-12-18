// Bone positions of a live actor's model; see skeleton.h for the walk.
#include "skeleton.h"

#include <math.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

static int read_guest(uint64_t a, void *out, size_t n) { return a && plat_mem_read(a, out, n); }
static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return read_guest(a, &p, 8) ? p : 0;
}
static int is_ptr(uint64_t p) { return p >= 0x100000000ull; }

// Index of every name in the bone-name dictionary (a sead/nn ResDic: u32 at +4 = entry count, 16-byte entries from
// +32 whose first 8 bytes point at a length-prefixed string), or -1.
static void lookup(uint64_t dict, uint32_t count, const char *const *names, int n, int32_t *idx) {
    for (int k = 0; k < n; k++) idx[k] = -1;
    if (!mem_guest_readable(dict + 32, (uint64_t)count * 16u)) return;
    size_t lens[SKEL_MAX_BONES];
    for (int k = 0; k < n; k++) lens[k] = strlen(names[k]);
    for (uint32_t i = 0; i < count; i++) {
        uint64_t key = 0;
        memcpy(&key, (const void *)(uintptr_t)(dict + 32 + 16ull * i), 8);
        if (!is_ptr(key) || !mem_guest_readable(key, 2)) continue;
        uint16_t len = 0;
        memcpy(&len, (const void *)(uintptr_t)key, 2);
        if (!len || len > 64 || !mem_guest_readable(key + 2, len)) continue;
        const char *s = (const char *)(uintptr_t)(key + 2);
        for (int k = 0; k < n; k++)
            if (idx[k] < 0 && lens[k] == len && !memcmp(s, names[k], len)) idx[k] = (int32_t)i;
    }
}

int skel_bones(uint64_t actor, const char *const *names, int n, SkelCache *cache, float out[][3], int *found) {
    if (n > SKEL_MAX_BONES) n = SKEL_MAX_BONES;
    for (int k = 0; k < n; k++) found[k] = 0;
    uint64_t components = is_ptr(actor) ? read_ptr(actor + 0x228) : 0;
    uint64_t component = is_ptr(components) ? read_ptr(components + 8) : 0;
    uint64_t model = is_ptr(component) ? read_ptr(component + 0x28) : 0;
    uint32_t mcount = 0;
    if (!is_ptr(model) || !read_guest(model + 0x20, &mcount, 4) || !mcount || mcount > 128) return 0;
    uint64_t list = read_ptr(model + 0x28);
    const uint32_t skel_off = RT_V143 ? 0x110u : 0x170u;
    for (uint32_t m = 0; is_ptr(list) && m < mcount; m++) {
        uint64_t entry = read_ptr(list + 8ull * m);
        uint64_t unit = is_ptr(entry) ? read_ptr(entry) : 0;
        uint64_t skel = is_ptr(unit) ? read_ptr(unit + skel_off) : 0;
        uint64_t res_skel = is_ptr(skel) ? read_ptr(skel) : 0;
        uint64_t dict = is_ptr(res_skel) ? read_ptr(res_skel + 8) : 0;
        uint32_t bcount = 0;
        if (!is_ptr(dict) || !read_guest(dict + 4, &bcount, 4) || bcount < 8 || bcount > 1024) continue;
        if (cache->dict != dict || cache->count != bcount || cache->names != names || cache->n != n) {
            int32_t idx[SKEL_MAX_BONES];
            lookup(dict, bcount, names, n, idx);
            int any = 0;
            for (int k = 0; k < n; k++) any |= idx[k] >= 0;
            if (!any) continue;   // another unit of the model (hair, gear): keep looking
            cache->dict = dict, cache->count = bcount, cache->names = names, cache->n = n;
            memcpy(cache->idx, idx, sizeof idx);
        }
        uint64_t matrices = read_ptr(skel + 0x20);
        if (!is_ptr(matrices)) return 0;
        int got = 0;
        for (int k = 0; k < n; k++) {
            int32_t i = cache->idx[k];
            float col[4];
            if (i < 0 || (uint32_t)i >= bcount || !read_guest(matrices + 64ull * (uint64_t)i + 48ull, col, 16)) continue;
            if (!isfinite(col[0]) || !isfinite(col[1]) || !isfinite(col[2])) continue;
            memcpy(out[k], col, 12);
            found[k] = 1;
            got++;
        }
        return got;
    }
    return 0;
}
