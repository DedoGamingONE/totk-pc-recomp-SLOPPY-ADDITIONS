// The material layer's list (vk_matlayer.h): the mark of each listed texture, by content id.
//
// The list is glossy.txt beside totk.ini (matl_list.c), then the test switch TOTK_MATL_TEST=<content id, hex>=<mark,
// decimal>[,...], whose entries win; the ids as TOTK_TEXID_LOG=1 logs them (vk_texture.c upload) or as
// tools/matl_index.py lists them.
#include "vk_matlayer.h"

#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "matl_list.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_pass.h"

enum { TAB = 4096 };   // slots, a power of two; the list stays far below it
static struct {
    uint64_t id[TAB];
    uint8_t mark[TAB];
    int n;
} L;
static PlatOnce once = PLAT_ONCE_INIT;
static int survey_min;   // TOTK_MATL_SURVEY, 0 off

static uint32_t slot_of(uint64_t id) { return (uint32_t)(id * 0x9E3779B97F4A7C15ull >> 52); }

static void add(uint64_t id, uint8_t mark) {
    if (!id || !mark || L.n >= TAB / 2) return;
    uint32_t i = slot_of(id);
    while (L.id[i] && L.id[i] != id) i = (i + 1) & (TAB - 1);
    if (!L.id[i]) L.n++;
    L.id[i] = id, L.mark[i] = mark;
}

static void init(void *unused) {
    (void)unused;
    matl_list_load(add);
    if (L.n) rt_log("vk_matlayer: %d textures on the list (glossy.txt)", L.n);
    const char *e = cfg_get("TOTK_MATL_TEST");
    while (e && *e) {
        char *end;
        uint64_t id = strtoull(e, &end, 16);
        if (*end != '=') break;
        long mark = strtol(end + 1, &end, 10);
        if (mark > 0 && mark < 256) add(id, (uint8_t)mark);
        e = *end == ',' ? end + 1 : NULL;
    }
    if (e && *e) rt_log("vk_matlayer: %d textures on the list with TOTK_MATL_TEST", L.n);
    const char *sv = cfg_get("TOTK_MATL_SURVEY");
    survey_min = sv ? atoi(sv) : 0;
}

// Test switch TOTK_MATL_SURVEY=<least width>: instead of the list, every G-buffer draw gets a number for the texture
// in its lowest slot of 15..23 that is at least that wide, 1..254 by first use and then round again, and the log
// names each number's content id once. A frame capture then tells which textures a surface on screen is made of.
static uint8_t survey_mark(const VkTexImage *img) {
    static uint64_t ids[4096];
    static int n;
    static PlatMutex lock = PLAT_MUTEX_INIT;
    if (!img->content_id || (int)img->width < survey_min) return 0;
    plat_mutex_lock(&lock);
    int i = 0;
    while (i < n && ids[i] != img->content_id) i++;
    if (i == n && n < 4096) {
        ids[n++] = img->content_id;
        rt_log("vk_matlayer: survey %d = %016llx %ux%u", i % 254 + 1, (unsigned long long)img->content_id, img->width, img->height);
    }
    plat_mutex_unlock(&lock);
    return i < 4096 ? (uint8_t)(i % 254 + 1) : 0;
}

int vk_matlayer_on(void) {
    plat_once(&once, init, NULL);
    return L.n > 0 || survey_min > 0;
}

uint8_t vk_matlayer_mark(uint64_t id) {
    plat_once(&once, init, NULL);
    if (!L.n || !id) return 0;
    for (uint32_t i = slot_of(id); L.id[i]; i = (i + 1) & (TAB - 1))
        if (L.id[i] == id) return L.mark[i];
    return 0;
}

// ---- The marking copy of a fragment shader

enum {
    OP_ENTRY_POINT = 15, OP_TYPE_FLOAT = 22, OP_TYPE_VECTOR = 23, OP_TYPE_POINTER = 32, OP_CONSTANT = 43, OP_FUNCTION = 54,
    OP_FUNCTION_END = 56, OP_VARIABLE = 59, OP_LOAD = 61, OP_STORE = 62, OP_DECORATE = 71, OP_COMPOSITE_INSERT = 82,
    OP_RETURN = 253, DEC_LOCATION = 30, DEC_COMPONENT = 31, SC_OUTPUT = 3, EXEC_FRAGMENT = 4,
};

// w with one change: where the fragment entry point returns, blue of the output at Location 0 (a float vec4) is set
// to mark / 255. malloc'd, *out_n words; NULL when the module has no such output or no return to patch.
static uint32_t *mark_spirv(const uint32_t *w, uint64_t n, uint8_t mark, uint64_t *out_n) {
    if (n < 5 || w[0] != 0x07230203u || w[3] > (1u << 20)) return NULL;
    uint32_t bound = w[3], entry = 0, out_var = 0, ptr_t = 0, fn = 0, returns = 0;
    uint64_t first_fn = 0;
    // per id: Location + 1, a Component decoration, 32-bit float, vector component type and count, pointer pointee
    uint32_t *loc = calloc(bound, sizeof *loc), *vcomp = calloc(bound, sizeof *vcomp), *pointee = calloc(bound, sizeof *pointee);
    uint8_t *packed = calloc(bound, 1), *f32 = calloc(bound, 1), *vcount = calloc(bound, 1);
    uint32_t *o = NULL;
    if (!loc || !vcomp || !pointee || !packed || !f32 || !vcount) goto out;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) goto out;
        const uint32_t *a = w + i + 1;
        if (op == OP_ENTRY_POINT && len >= 3 && a[0] == EXEC_FRAGMENT) entry = a[1];
        else if (op == OP_DECORATE && len >= 4 && a[0] < bound && a[1] == DEC_LOCATION) loc[a[0]] = a[2] + 1;
        else if (op == OP_DECORATE && len >= 3 && a[0] < bound && a[1] == DEC_COMPONENT) packed[a[0]] = 1;
        else if (op == OP_TYPE_FLOAT && len >= 3 && a[0] < bound) f32[a[0]] = a[1] == 32;
        else if (op == OP_TYPE_VECTOR && len >= 4 && a[0] < bound) vcomp[a[0]] = a[1], vcount[a[0]] = (uint8_t)a[2];
        else if (op == OP_TYPE_POINTER && len >= 4 && a[0] < bound) pointee[a[0]] = a[2];
        else if (op == OP_VARIABLE && len >= 4 && a[1] < bound && a[2] == SC_OUTPUT && loc[a[1]] == 1 && !packed[a[1]]) out_var = a[1], ptr_t = a[0];
        else if (op == OP_FUNCTION && len >= 5) fn = a[1], first_fn = first_fn ? first_fn : i;
        else if (op == OP_FUNCTION_END) fn = 0;
        else if (op == OP_RETURN && fn && fn == entry) returns++;
        i += len;
    }
    uint32_t vec_t = ptr_t < bound ? pointee[ptr_t] : 0, flt_t = vec_t && vec_t < bound ? vcomp[vec_t] : 0;
    if (!entry || !out_var || !first_fn || !returns || !flt_t || flt_t >= bound || vcount[vec_t] != 4 || !f32[flt_t]) goto out;
    o = malloc((n + 4 + 13ull * returns) * 4);
    if (!o) goto out;
    uint64_t k = 0;
    uint32_t c_id = bound, next = bound + 1;
    float value = mark / 255.0f;
    memcpy(o, w, first_fn * 4), k = first_fn;
    o[3] = bound + 1 + 2 * returns;
    o[k++] = 4u << 16 | OP_CONSTANT, o[k++] = flt_t, o[k++] = c_id, memcpy(&o[k++], &value, 4);
    fn = 0;
    for (uint64_t i = first_fn; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (op == OP_FUNCTION) fn = w[i + 2];
        else if (op == OP_FUNCTION_END) fn = 0;
        else if (op == OP_RETURN && fn == entry) {
            uint32_t v = next++, m = next++;
            o[k++] = 4u << 16 | OP_LOAD, o[k++] = vec_t, o[k++] = v, o[k++] = out_var;
            o[k++] = 6u << 16 | OP_COMPOSITE_INSERT, o[k++] = vec_t, o[k++] = m, o[k++] = c_id, o[k++] = v, o[k++] = 2;
            o[k++] = 3u << 16 | OP_STORE, o[k++] = out_var, o[k++] = m;
        }
        memcpy(o + k, w + i, len * 4ull), k += len, i += len;
    }
    *out_n = k;
out:
    free(loc), free(vcomp), free(pointee), free(packed), free(f32), free(vcount);
    return o;
}

// The marking copy of fs for mark, made once and kept; NULL when fs cannot be patched (it is then left as it is).
static const GfxShader *variant(const GfxShader *fs, uint8_t mark) {
    enum { VN = 2048 };
    static struct { const GfxShader *fs, *v; uint8_t mark, used; } tab[VN];
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static int made, failed;
    uint32_t i = (uint32_t)(((uintptr_t)fs ^ (uint64_t)mark << 48) * 0x9E3779B97F4A7C15ull >> 53);
    plat_mutex_lock(&lock);
    while (tab[i].used && (tab[i].fs != fs || tab[i].mark != mark)) i = (i + 1) & (VN - 1);
    if (!tab[i].used && made + failed < VN / 2) {
        uint64_t n = 0, pn = 0;
        const uint32_t *w = gfx_shader_spirv(fs, &n);
        const char *res = gfx_shader_reflection(fs);
        uint32_t *p = w && res ? mark_spirv(w, n, mark, &pn) : NULL;
        tab[i].fs = fs, tab[i].mark = mark, tab[i].used = 1;
        tab[i].v = p ? gfx_shader_own(p, pn, res) : NULL;
        free(p);
        if (tab[i].v) made++;
        else if (!failed++) rt_log("vk_matlayer: a fragment shader could not be given its mark (no float vec4 at Location 0, or malformed)");
    }
    const GfxShader *v = tab[i].used ? tab[i].v : NULL;
    plat_mutex_unlock(&lock);
    return v;
}

// The fragment stage's material texture slots: its textures in slots 15 to 23, at most nine (TotK's material shaders
// put a surface's own maps there, the base colour first; the slots below hold the targets a decal reads, the ones far
// above the terrain's arrays). A draw is on the list when one of them is; the lowest slot decides.
typedef struct { const GfxShader *fs; uint8_t n, slot[9]; } Slots;
static const Slots *slots_of(const GfxShader *fs) {
    static _Thread_local Slots memo[1024];
    Slots *m = &memo[(uint32_t)((uintptr_t)fs * 0x9E3779B97F4A7C15ull >> 54)];
    if (m->fs == fs) return m;
    const GfxShaderRes *r;
    int n = gfx_shader_resources(fs, GFX_RES_TEX, &r);
    m->fs = fs, m->n = 0;
    for (int s = 15; s < 24; s++)
        for (int k = 0; k < n && m->n < 9; k++)
            if (!r[k].separate && r[k].slot == s) {
                m->slot[m->n++] = (uint8_t)s;
                break;
            }
    return m;
}

// A chunk can record the composite before another chunk has recorded the G-buffer. Carry the pair of
// images through the scan in draw order, including unmarked passes. Image handles are compared only.
static int gbuffer(VkExec *ex) {
    VkPassGbuf g;
    if (ex->pass_ncolor < 4 || !vk_pass_gbuffer(ex, &g) || !g.obj_id || !g.albedo || !g.normal) return 0;
    ex->matl_classes = g.obj_id->image;
    ex->matl_normal = g.normal->image;
    ex->matl_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1;
    return 1;
}

void vk_matlayer_scan_draw(VkExec *ex, const GfxShader *fs) {
    (void)fs;
    if (vk_matlayer_on()) gbuffer(ex);
}

static int matches(int slot, VkImage image) {
    if (slot < 0) return 0;
    view_t v;
    int has_view;
    const VkTexImage *img = vk_texture_by_id_locked(slot, &v, &has_view);
    return img && img->image == image && !has_view;
}

// CEL_OFF_RES uses combined handle 10 for the normal and 70 for the extra texture. gfx_shader.c handle_slot
// converts these to fragment slots 1 and 31. Reuse the normal's sampler. If the scene or texture changed,
// leave the original smooth composite in place.
static void bind_marks(VkExec *ex, VkFxDraw *d) {
    if (survey_min || !ex->matl_classes || ex->matl_frame != __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1)
        return;
    const GfxShader *shader = vk_cel_with_marks(d->fs);
    uint64_t normal = ex->tex[1][1];
    if (!shader || !normal) return;
    static _Thread_local int slot = -1;
    static _Thread_local VkImage last;
    static _Thread_local uint32_t generation;
    vk_texture_lock();
    const VkTexImage *n = vk_texture_by_id_locked((int)(normal & 0xfffff), NULL, NULL);
    if (n && n->image == ex->matl_normal) {
        if (last != ex->matl_classes || (slot >= 0 ? !matches(slot, last) : generation != vk_texture_slots_gen())) {
            last = ex->matl_classes;
            generation = vk_texture_slots_gen();
            slot = vk_texture_slot_of_locked(last);
            if (!matches(slot, last)) slot = -1;
        }
        if (slot >= 0) {
            d->fs = shader;
            d->texture_slot = 31;
            d->texture = (normal & ~0xfffffull) | (uint64_t)slot;
        }
    }
    vk_texture_unlock();
}

int vk_matlayer_draw(VkExec *ex, VkFxDraw *d) {
    if (!vk_matlayer_on()) return 0;
    int geometry = gbuffer(ex);
    if (!d->has_fs || !d->fs) return 0;
    if (!geometry) {
        if (ex->depth.format == VK_FORMAT_D16_UNORM && ex->pass_ncolor == 1) bind_marks(ex, d);
        return 0;
    }
    const Slots *m = slots_of(d->fs);
    if (!m->n) return 0;
    uint8_t mark = 0;
    vk_texture_lock();
    for (int i = 0; i < m->n && !mark; i++) {
        uint64_t h = ex->tex[1][m->slot[i]];   // 1: NVN's fragment stage (vk_exec_draw.c NVN_STAGE_FS)
        const VkTexImage *img = h ? vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL) : NULL;
        if (img) mark = survey_min ? survey_mark(img) : img->matl_mark;
    }
    vk_texture_unlock();
    const GfxShader *v = mark ? variant(d->fs, mark) : NULL;
    if (v) d->fs = v;
    return 0;
}
