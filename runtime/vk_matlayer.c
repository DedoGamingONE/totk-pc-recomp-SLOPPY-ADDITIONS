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

enum { TAB = 16384 };   // slots, a power of two; fits thousands of outfit dye variants plus user overrides
static struct {
    uint64_t id[TAB];
    uint8_t mark[TAB], map[TAB];   // map: 1 + index in M, 0 none
    int n;
} L;

// The material maps (vk_matlayer.h), loaded and uploaded on first use under M.lock.
typedef struct {
    char *path;
    VkImage img;
    VmaAllocation alloc;
    VkImageView view;
    uint8_t state;   // 0 not tried, 1 ready, 2 failed
} MatMap;
static struct {
    MatMap m[VK_MATL_MAPS];
    int n;
    PlatMutex lock;
} M = {.lock = PLAT_MUTEX_INIT};
static PlatOnce once = PLAT_ONCE_INIT;
static int survey_min;   // TOTK_MATL_SURVEY, 0 off

static uint32_t slot_of(uint64_t id) { return (uint32_t)(id * 0x9E3779B97F4A7C15ull >> 50); }

static uint32_t row_of(uint64_t id) {   // the row of id, a new one when absent; TAB when the table is full
    uint32_t i = slot_of(id);
    while (L.id[i] && L.id[i] != id) i = (i + 1) & (TAB - 1);
    if (!L.id[i]) {
        if (L.n >= TAB / 2) return TAB;
        L.n++, L.id[i] = id;
    }
    return i;
}

static void add(uint64_t id, uint8_t mark) {
    if (!id) return;
    if (!mark) {
        for (uint32_t i = slot_of(id); L.id[i]; i = (i + 1) & (TAB - 1))
            if (L.id[i] == id) { L.mark[i] = 0; return; }
        return;
    }
    uint32_t i = row_of(id);
    if (i < TAB) L.mark[i] = mark;
}

// A map listed for several textures (a map list in material-maps/*.maps) is loaded once: the same path, the same map.
static void add_map(uint64_t id, const char *path) {
    uint32_t i = id ? row_of(id) : TAB;
    if (i >= TAB) return;
    for (int k = 0; k < M.n; k++)
        if (!strcmp(M.m[k].path, path)) {
            L.map[i] = (uint8_t)(k + 1);
            return;
        }
    char *copy = M.n < VK_MATL_MAPS ? strdup(path) : NULL;
    if (!copy) return;
    M.m[M.n] = (MatMap){.path = copy};
    L.map[i] = (uint8_t)++M.n;
}

static void init(void *unused) {
    (void)unused;
    matl_list_load(add);
    if (L.n) rt_log("vk_matlayer: %d textures on the list (marks / glossy.txt)", L.n);
    matl_list_maps(add_map);
    if (M.n) rt_log("vk_matlayer: %d material maps (material-maps)", M.n);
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
    return L.n > 0 || M.n > 0 || survey_min > 0;
}

uint8_t vk_matlayer_map(uint64_t id) {
    plat_once(&once, init, NULL);
    if (!M.n || !id) return 0;
    for (uint32_t i = slot_of(id); L.id[i]; i = (i + 1) & (TAB - 1))
        if (L.id[i] == id) return L.map[i];
    return 0;
}

// An uncompressed true-colour TGA as RGBA8, rows top first; NULL when it is not one. Alpha 255 without an alpha channel.
static uint8_t *read_tga(const char *path, uint32_t *w, uint32_t *h) {
    uint64_t size;
    uint8_t *f = plat_file_read(path, &size), *px = NULL;
    if (!f || size < 18 || f[1] || f[2] != 2 || (f[16] != 24 && f[16] != 32)) goto out;
    *w = f[12] | (uint32_t)f[13] << 8, *h = f[14] | (uint32_t)f[15] << 8;
    uint32_t bpp = f[16] / 8u;
    uint64_t start = 18ull + f[0], need = (uint64_t)*w * *h * bpp;
    if (!*w || !*h || *w > 8192 || *h > 8192 || start + need > size || !(px = malloc((size_t)*w * *h * 4))) goto out;
    int top = (f[17] & 0x20) != 0;
    for (uint32_t y = 0; y < *h; y++) {
        const uint8_t *src = f + start + (uint64_t)(top ? y : *h - 1 - y) * *w * bpp;
        uint8_t *dst = px + (size_t)y * *w * 4;
        for (uint32_t x = 0; x < *w; x++, src += bpp, dst += 4)
            dst[0] = src[2], dst[1] = src[1], dst[2] = src[0], dst[3] = bpp == 4 ? src[3] : 255;
    }
out:
    free(f);
    return px;
}

// Creates and uploads map k into an RGBA8 image left in GENERAL, the layout the texture descriptors name. M.lock held.
static void load_map(MatMap *m) {
    VkCtx *c = vk_ctx();
    uint32_t w = 0, h = 0;
    uint8_t *px = c ? read_tga(m->path, &w, &h) : NULL;
    m->state = 2;
    if (!px) {
        rt_log("vk_matlayer: %s is not an uncompressed 24- or 32-bit TGA", m->path);
        return;
    }
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vmaCreateImage(c->vma, &ci, &ai, &m->img, &m->alloc, NULL) != VK_SUCCESS) {
        free(px);
        return;
    }
    vi.image = m->img;
    if (vkCreateImageView(c->device, &vi, NULL, &m->view) != VK_SUCCESS) {
        vmaDestroyImage(c->vma, m->img, m->alloc);
        free(px);
        return;
    }
    VkCommandBuffer cb = vk_upload_begin();
    VkBuffer buf;
    void *dst = vk_staging((VkDeviceSize)w * h * 4, &buf, NULL);
    if (dst) {
        memcpy(dst, px, (size_t)w * h * 4);
        VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                   .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                                   .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                   .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                   .image = m->img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
        vkCmdPipelineBarrier2(cb, &di);
        VkBufferImageCopy r = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {w, h, 1}};
        vkCmdCopyBufferToImage(cb, buf, m->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, b.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        vkCmdPipelineBarrier2(cb, &di);
        m->state = 1;
    }
    vk_upload_end();
    free(px);
    if (m->state == 1) rt_log("vk_matlayer: material map %s, %ux%u", m->path, w, h);
}

int vk_matlayer_own_view(int id, VkImageView *view, VkImage *image) {
    int k = id - VK_MATL_OWN_ID;
    if (k < 0 || k >= M.n) return 0;
    plat_mutex_lock(&M.lock);
    if (!M.m[k].state) load_map(&M.m[k]);
    int ok = M.m[k].state == 1;
    if (ok) *view = M.m[k].view, *image = M.m[k].img;
    plat_mutex_unlock(&M.lock);
    return ok;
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

enum {
    OP_EXT_INST_IMPORT = 11, OP_EXT_INST = 12, OP_TYPE_BOOL = 20, OP_CONSTANT_NULL = 46, OP_COMPOSITE_EXTRACT = 81,
    OP_IMAGE_SAMPLE_IMPLICIT = 87, OP_IMAGE_SAMPLE_EXPLICIT = 88, OP_FADD = 129, OP_FMUL = 133, OP_SELECT = 169,
    OP_FORD_LESS_THAN = 184, DEC_BINDING = 33, DEC_DESCRIPTOR_SET = 34, SC_UNIFORM_CONSTANT = 0, SC_PRIVATE = 6,
    GLSL_ROUND = 1,
};

// The marking copy with a material map: like mark_spirv, but wherever the shader samples the texture at binding base,
// it samples a new texture at binding nb (set 0) the same way and keeps the result; at each return blue becomes the
// map's mark there ((round(r * 7) * 32 + round(g * 31)) / 255), or mark where the map's alpha is below a half or the
// sample never ran. SPIR-V 1.3 or older (the entry point lists only inputs and outputs). malloc'd; NULL when it cannot.
static uint32_t *map_spirv(const uint32_t *w, uint64_t n, uint8_t mark, uint32_t base, uint32_t nb, uint64_t *out_n) {
    if (n < 5 || w[0] != 0x07230203u || w[1] > 0x00010300u || w[3] > (1u << 20)) return NULL;
    uint32_t bound = w[3], entry = 0, out_var = 0, ptr_t = 0, fn = 0, returns = 0, samples = 0, sample_words = 0;
    uint32_t glsl = 0, bool_t = 0, base_var = 0, uc_ptr = 0, si_t = 0;
    uint64_t first_fn = 0, first_dec = 0;
    uint32_t *loc = calloc(bound, sizeof *loc), *vcomp = calloc(bound, sizeof *vcomp), *pointee = calloc(bound, sizeof *pointee);
    uint32_t *binding = calloc(bound, sizeof *binding);
    uint8_t *packed = calloc(bound, 1), *f32 = calloc(bound, 1), *vcount = calloc(bound, 1), *loaded = calloc(bound, 1);
    uint32_t *o = NULL;
    if (!loc || !vcomp || !pointee || !binding || !packed || !f32 || !vcount || !loaded) goto out;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) goto out;
        const uint32_t *a = w + i + 1;
        if (op == OP_EXT_INST_IMPORT && len >= 3 && !strncmp((const char *)(a + 1), "GLSL.std.450", (len - 2) * 4)) glsl = a[0];
        else if (op == OP_ENTRY_POINT && len >= 3 && a[0] == EXEC_FRAGMENT) entry = a[1];
        else if (op == OP_DECORATE && len >= 3) {
            if (!first_dec) first_dec = i;
            if (a[0] < bound && a[1] == DEC_LOCATION && len >= 4) loc[a[0]] = a[2] + 1;
            else if (a[0] < bound && a[1] == DEC_COMPONENT) packed[a[0]] = 1;
            else if (a[0] < bound && a[1] == DEC_BINDING && len >= 4) {
                binding[a[0]] = a[2] + 1;
                if (a[2] == nb) goto out;   // taken
            }
        } else if (op == OP_TYPE_BOOL && len >= 2) bool_t = a[0];
        else if (op == OP_TYPE_FLOAT && len >= 3 && a[0] < bound) f32[a[0]] = a[1] == 32;
        else if (op == OP_TYPE_VECTOR && len >= 4 && a[0] < bound) vcomp[a[0]] = a[1], vcount[a[0]] = (uint8_t)a[2];
        else if (op == OP_TYPE_POINTER && len >= 4 && a[0] < bound) pointee[a[0]] = a[2];
        else if (op == OP_VARIABLE && len >= 4 && a[1] < bound) {
            if (a[2] == SC_OUTPUT && loc[a[1]] == 1 && !packed[a[1]]) out_var = a[1], ptr_t = a[0];
            if (a[2] == SC_UNIFORM_CONSTANT && binding[a[1]] == base + 1 && a[0] < bound)
                base_var = a[1], uc_ptr = a[0], si_t = pointee[a[0]];
        } else if (op == OP_FUNCTION && len >= 5) fn = a[1], first_fn = first_fn ? first_fn : i;
        else if (op == OP_FUNCTION_END) fn = 0;
        else if (op == OP_RETURN && fn && fn == entry) returns++;
        else if (op == OP_LOAD && len >= 4 && base_var && a[2] == base_var && a[1] < bound) loaded[a[1]] = 1;
        else if ((op == OP_IMAGE_SAMPLE_IMPLICIT || op == OP_IMAGE_SAMPLE_EXPLICIT) && len >= 5 && a[2] < bound && loaded[a[2]])
            samples++, sample_words += len;
        i += len;
    }
    uint32_t vec_t = ptr_t < bound ? pointee[ptr_t] : 0, flt_t = vec_t && vec_t < bound ? vcomp[vec_t] : 0;
    if (!entry || !out_var || !first_fn || !first_dec || !returns || !samples || !glsl || !base_var || !si_t || !flt_t ||
        flt_t >= bound || vcount[vec_t] != 4 || !f32[flt_t])
        goto out;
    o = malloc((n + 64 + 80ull * returns + 7ull * samples + sample_words) * 4);
    if (!o) goto out;
    uint32_t next = bound;
    uint32_t new_var = next++, priv_ptr = next++, null4 = next++, priv = next++, c_mark = next++, c7 = next++, c31 = next++,
             c32 = next++, c_inv = next++, c_half = next++, b_t = bool_t ? bool_t : next++;
    uint64_t k = first_dec;
    memcpy(o, w, first_dec * 4);
    o[k++] = 4u << 16 | OP_DECORATE, o[k++] = new_var, o[k++] = DEC_DESCRIPTOR_SET, o[k++] = 0;
    o[k++] = 4u << 16 | OP_DECORATE, o[k++] = new_var, o[k++] = DEC_BINDING, o[k++] = nb;
    memcpy(o + k, w + first_dec, (first_fn - first_dec) * 4), k += first_fn - first_dec;
    float cv[6] = {mark / 255.0f, 31.0f, 7.0f, 8.0f, 1.0f / 255.0f, 0.5f};
    uint32_t cid[6] = {c_mark, c7, c31, c32, c_inv, c_half};
    if (!bool_t) o[k++] = 2u << 16 | OP_TYPE_BOOL, o[k++] = b_t;
    o[k++] = 4u << 16 | OP_TYPE_POINTER, o[k++] = priv_ptr, o[k++] = SC_PRIVATE, o[k++] = vec_t;
    o[k++] = 3u << 16 | OP_CONSTANT_NULL, o[k++] = vec_t, o[k++] = null4;
    for (int c = 0; c < 6; c++) o[k++] = 4u << 16 | OP_CONSTANT, o[k++] = flt_t, o[k++] = cid[c], memcpy(&o[k++], &cv[c], 4);
    o[k++] = 5u << 16 | OP_VARIABLE, o[k++] = priv_ptr, o[k++] = priv, o[k++] = SC_PRIVATE, o[k++] = null4;
    o[k++] = 4u << 16 | OP_VARIABLE, o[k++] = uc_ptr, o[k++] = new_var, o[k++] = SC_UNIFORM_CONSTANT;
    fn = 0;
    for (uint64_t i = first_fn; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        const uint32_t *a = w + i + 1;
        if (op == OP_FUNCTION) fn = a[1];
        else if (op == OP_FUNCTION_END) fn = 0;
        else if (op == OP_RETURN && fn == entry) {
            uint32_t p = next++, r = next++, g = next++, al = next++, rk = next++, kk = next++, gg = next++, gr = next++,
                     km = next++, sum = next++, val = next++, lt = next++, sel = next++, v = next++, m = next++;
            o[k++] = 4u << 16 | OP_LOAD, o[k++] = vec_t, o[k++] = p, o[k++] = priv;
            o[k++] = 5u << 16 | OP_COMPOSITE_EXTRACT, o[k++] = flt_t, o[k++] = r, o[k++] = p, o[k++] = 0;
            o[k++] = 5u << 16 | OP_COMPOSITE_EXTRACT, o[k++] = flt_t, o[k++] = g, o[k++] = p, o[k++] = 1;
            o[k++] = 5u << 16 | OP_COMPOSITE_EXTRACT, o[k++] = flt_t, o[k++] = al, o[k++] = p, o[k++] = 3;
            o[k++] = 5u << 16 | OP_FMUL, o[k++] = flt_t, o[k++] = rk, o[k++] = r, o[k++] = c7;
            o[k++] = 6u << 16 | OP_EXT_INST, o[k++] = flt_t, o[k++] = kk, o[k++] = glsl, o[k++] = GLSL_ROUND, o[k++] = rk;
            o[k++] = 5u << 16 | OP_FMUL, o[k++] = flt_t, o[k++] = gg, o[k++] = g, o[k++] = c31;
            o[k++] = 6u << 16 | OP_EXT_INST, o[k++] = flt_t, o[k++] = gr, o[k++] = glsl, o[k++] = GLSL_ROUND, o[k++] = gg;
            o[k++] = 5u << 16 | OP_FMUL, o[k++] = flt_t, o[k++] = km, o[k++] = kk, o[k++] = c32;
            o[k++] = 5u << 16 | OP_FADD, o[k++] = flt_t, o[k++] = sum, o[k++] = km, o[k++] = gr;
            o[k++] = 5u << 16 | OP_FMUL, o[k++] = flt_t, o[k++] = val, o[k++] = sum, o[k++] = c_inv;
            o[k++] = 5u << 16 | OP_FORD_LESS_THAN, o[k++] = b_t, o[k++] = lt, o[k++] = al, o[k++] = c_half;
            o[k++] = 6u << 16 | OP_SELECT, o[k++] = flt_t, o[k++] = sel, o[k++] = lt, o[k++] = c_mark, o[k++] = val;
            o[k++] = 4u << 16 | OP_LOAD, o[k++] = vec_t, o[k++] = v, o[k++] = out_var;
            o[k++] = 6u << 16 | OP_COMPOSITE_INSERT, o[k++] = vec_t, o[k++] = m, o[k++] = sel, o[k++] = v, o[k++] = 2;
            o[k++] = 3u << 16 | OP_STORE, o[k++] = out_var, o[k++] = m;
        }
        memcpy(o + k, w + i, len * 4ull), k += len, i += len;
        if ((op == OP_IMAGE_SAMPLE_IMPLICIT || op == OP_IMAGE_SAMPLE_EXPLICIT) && a[2] < bound && loaded[a[2]] && a[0] == vec_t) {
            uint32_t l = next++, smp = next++;
            o[k++] = 4u << 16 | OP_LOAD, o[k++] = si_t, o[k++] = l, o[k++] = new_var;
            memcpy(o + k, w + i - len, len * 4ull);   // the same sample with the map: new result, new image
            o[k + 2] = smp, o[k + 3] = l, k += len;
            o[k++] = 3u << 16 | OP_STORE, o[k++] = priv, o[k++] = smp;
        }
    }
    o[3] = next;
    *out_n = k;
out:
    free(loc), free(vcomp), free(pointee), free(binding), free(packed), free(f32), free(vcount), free(loaded);
    return o;
}

// res with one more combined texture: binding nb at handle 70 (fragment slot 31, vk_cel.c MATL_RES does the same).
// malloc'd; NULL when res has no texture list.
static char *map_reflection(const char *res, uint32_t nb) {
    const char *t = strstr(res, "\"textures\"");
    const char *open = t ? strchr(t, '[') : NULL, *end = open ? strchr(open, ']') : NULL;
    if (!end) return NULL;
    const char *last = end - 1;   // the last character before ']' that is not white space: '[' when the list is empty
    while (last > open && (*last == ' ' || *last == '\n' || *last == '\r' || *last == '\t')) last--;
    char entry[200];
    int en = snprintf(entry, sizeof entry,
                      "%s{\"binding\":%u,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":70,\"array\":1,"
                      "\"separate\":false,\"flags\":0}",
                      last == open ? "" : ",", nb);
    size_t head = (size_t)(end - res), rn = strlen(res);
    char *o = malloc(rn + (size_t)en + 1);
    if (!o) return NULL;
    memcpy(o, res, head), memcpy(o + head, entry, (size_t)en), memcpy(o + head + en, end, rn - head + 1);
    return o;
}

// The marking copy of fs for mark, made once and kept; NULL when fs cannot be patched (it is then left as it is).
static const GfxShader *variant(const GfxShader *fs, uint8_t mark, uint32_t base, int *mapped) {   // base: binding + 1 of a mapped texture
    enum { VN = 2048 };
    static struct { const GfxShader *fs, *v; uint32_t base; uint8_t mark, used, mapped; } tab[VN];
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static int made, failed, failed_map;
    uint32_t i = (uint32_t)(((uintptr_t)fs ^ (uint64_t)mark << 48 ^ (uint64_t)base << 32) * 0x9E3779B97F4A7C15ull >> 53);
    plat_mutex_lock(&lock);
    while (tab[i].used && (tab[i].fs != fs || tab[i].mark != mark || tab[i].base != base)) i = (i + 1) & (VN - 1);
    if (!tab[i].used && made + failed < VN / 2) {
        uint64_t n = 0, pn = 0;
        const uint32_t *w = gfx_shader_spirv(fs, &n);
        const char *res = gfx_shader_reflection(fs);
        char *mres = NULL;
        uint32_t *p = NULL;
        if (w && res && base) {   // the new texture's binding: one past the highest the reflection names
            const GfxShaderRes *r;
            uint32_t nb = 0;
            for (int kind = 0; kind < GFX_RES_KINDS; kind++)
                for (int j = 0, c = gfx_shader_resources(fs, kind, &r); j < c; j++)
                    if (r[j].binding + 1u > nb) nb = r[j].binding + 1u;
            mres = map_reflection(res, nb);
            p = mres ? map_spirv(w, n, mark, base - 1, nb, &pn) : NULL;
            if (!p && !failed_map++) rt_log("vk_matlayer: a fragment shader could not sample its material map (marked as a whole instead)");
        }
        if (!p && w && res) free(mres), mres = NULL, p = mark ? mark_spirv(w, n, mark, &pn) : NULL;
        tab[i].fs = fs, tab[i].mark = mark, tab[i].base = base, tab[i].used = 1, tab[i].mapped = mres != NULL;
        tab[i].v = p ? gfx_shader_own(p, pn, mres ? mres : res) : NULL;
        free(p), free(mres);
        if (tab[i].v) made++;
        else if (!failed++) rt_log("vk_matlayer: a fragment shader could not be given its mark (no float vec4 at Location 0, or malformed)");
    }
    const GfxShader *v = tab[i].used ? tab[i].v : NULL;
    *mapped = v && tab[i].mapped;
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
    uint8_t mark = 0, map = 0;
    int at = -1;
    vk_texture_lock();
    for (int i = 0; i < m->n && at < 0; i++) {
        uint64_t h = ex->tex[1][m->slot[i]];   // 1: NVN's fragment stage (vk_exec_draw.c NVN_STAGE_FS)
        const VkTexImage *img = h ? vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL) : NULL;
        if (img) mark = survey_min ? survey_mark(img) : img->matl_mark, map = survey_min ? 0 : img->matl_map;
        if (mark || map) at = m->slot[i];
    }
    vk_texture_unlock();
    if (at < 0) return 0;
    // A map is sampled through the texture it belongs to: its binding in the shader, and fragment slot 31 for the map
    // (free in the game's material shaders; a shader that uses it keeps the whole-texture mark).
    uint32_t base = 0;
    VkImageView mv;
    VkImage mi;
    if (map && vk_matlayer_own_view(VK_MATL_OWN_ID + map - 1, &mv, &mi)) {
        const GfxShaderRes *r;
        int n = gfx_shader_resources(d->fs, GFX_RES_TEX, &r), free31 = 1;
        for (int k = 0; k < n; k++) {
            if (r[k].slot == 31) free31 = 0;
            if (!r[k].separate && r[k].slot == at) base = r[k].binding + 1u;
        }
        if (!free31) base = 0;
    }
    if (!mark && !base) return 0;
    int mapped = 0;
    const GfxShader *v = variant(d->fs, mark, base, &mapped);
    if (!v) return 0;
    d->fs = v;
    if (mapped) {
        d->texture_slot = 31;
        d->texture = (ex->tex[1][at] & ~0xfffffull) | (uint64_t)(VK_MATL_OWN_ID + map - 1);   // the texture's sampler
    }
    return 0;
}
