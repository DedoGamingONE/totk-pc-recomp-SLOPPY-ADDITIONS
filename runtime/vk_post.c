// Effects on the finished picture, after the tonemap and the colour grade and before the HUD, in SDR and HDR. Each is
// one compute pass (vk_cfx.h) and a row of `rows` below, run in that order:
//   watercolor                                                watercolor.comp  TOTK_WATERCOLOR, TOTK_WATERCOLOR_EDGES
//   sharpening                                                sharpen.comp     TOTK_SCENE_SHARPEN
//
// They run where the game's tonemap pass ends (the row after the colour grade's in vk_pass.c), so a colour set here
// reaches the screen as it was set: a green screen stays one green. The game's own FXAA comes later and softens the
// sharpening a little.
//
// With DLSS, FSR or TAA three orders occur (vk_dlaa.c). In place (DLAA) the upscaler has run by then. With a smaller
// scene it runs either before the tonemap, which then draws at the output's size, or after it. In the last case the
// picture here is still small and jittered: the depth effects run on it, and the upscaler smooths their edges like any
// other, while the watercolor and the sharpening wait for the upscaler's picture (vk_post_upscaled).
#include "vk_post.h"

#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "sharpen_spv.h"
#include "vk_cfx.h"
#include "vk_color_grade.h"
#include "vk_dlaa.h"
#include "vk_exec.h"
#include "vk_pass.h"
#include "vk_prof.h"
#include "vk_scene.h"
#include "watercolor_spv.h"

typedef struct {
    float sharpen;                                // 0..1
    float paint, paint_edges;                     // radius at 1080 lines; 0..1
} Snap;

static struct {
    PlatMutex lock;
    unsigned seen;
    Snap s;
} P = {.lock = PLAT_MUTEX_INIT, .seen = ~0u};

static struct {
    VkCfxPipe paint, sharp;
    VkCfxImg img[2];     // the picture between the passes
    int waiting;         // the upscaler comes after this frame's tonemap: the full-size effects are still due
    int logged;
} G;

static float num(const char *key, float lo, float hi) {
    float v = (float)cfg_double(key);
    return v < lo ? lo : v > hi ? hi : v;
}

static Snap snap(void) {
    unsigned v = cfg_version();
    plat_mutex_lock(&P.lock);
    if (P.seen != v) {
        Snap *s = &P.s;
        P.seen = v;
        s->sharpen = num("TOTK_SCENE_SHARPEN", 0, 100) / 100.0f;
        s->paint = num("TOTK_WATERCOLOR", 0, 16);
        s->paint_edges = num("TOTK_WATERCOLOR_EDGES", 0, 100) / 100.0f;
    }
    Snap s = P.s;
    plat_mutex_unlock(&P.lock);
    return s;
}

static int full_on(const Snap *s) { return s->paint > 0 || s->sharpen > 0; }

// ---------------------------------------------------------------- the passes

typedef struct {
    VkCommandBuffer cb;
    VkImageView from;        // the picture so far
    const VkCfxImg *held;    // the work image it is in; NULL: still in the target
    uint32_t w, h;
    int resolved;            // the upscaler ran before this picture: it is steady, the depth is not
} Chain;

// One pass over the picture, from where it is into the other work image.
static void step(Chain *c, VkPipeline p, VkImageView in1, VkBuffer buf, const void *pc, uint32_t bytes) {
    const VkCfxImg *to = c->held == &G.img[0] ? &G.img[1] : &G.img[0];
    VkCfxArgs a = {.src = {c->from, in1}, .dst = {to->view}, .buf = buf, .pc = pc, .pc_bytes = bytes};
    vk_cfx_barrier(c->cb);
    vk_cfx_run(c->cb, p, &a, (c->w + 7) / 8, (c->h + 7) / 8);
    c->held = to, c->from = to->view;
}

static void paint_pass(Chain *c, const Snap *s) {
    VkPipeline p;
    if (s->paint <= 0 || !(p = vk_cfx_pipe(&G.paint, watercolor_spv, sizeof watercolor_spv, "watercolor"))) return;
    VkProfSpan span = vk_prof_begin(c->cb, PROF_WATERCOLOR);
    float r = s->paint * (float)c->h / 1080.0f;   // the radius is set at 1080 lines
    float pc[4] = {(float)c->w, (float)c->h, r < 1.0f ? 1.0f : r, s->paint_edges};
    step(c, p, VK_NULL_HANDLE, VK_NULL_HANDLE, pc, sizeof pc);
    vk_prof_end(c->cb, &span, 1);
}

static void sharpen_pass(Chain *c, const Snap *s) {
    VkPipeline p;
    if (s->sharpen <= 0 || !(p = vk_cfx_pipe(&G.sharp, sharpen_spv, sizeof sharpen_spv, "sharpening"))) return;
    VkProfSpan span = vk_prof_begin(c->cb, PROF_SHARPEN);
    float pc[4] = {(float)c->w, (float)c->h, s->sharpen, 0};
    step(c, p, VK_NULL_HANDLE, VK_NULL_HANDLE, pc, sizeof pc);
    vk_prof_end(c->cb, &span, 1);
}

static const struct {
    void (*pass)(Chain *c, const Snap *s);
    int full;   // waits for the picture at the output's size
} rows[] = {
    {paint_pass, 1},
    {sharpen_pass, 1},
};

// what: bit 0 the rows that take the picture at any size, bit 1 those that want the output's
static int run(VkExec *ex, const Snap *s, VkImage img, VkImageView view, uint32_t level, uint32_t layer, uint32_t w,
               uint32_t h, int what, int resolved) {
    vk_exec_barrier(ex);
    vk_cfx_lock();
    Chain c = {.cb = ex->cb, .from = view, .w = w, .h = h, .resolved = resolved};
    if (vk_cfx_image(&G.img[0], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, NULL) &&
        vk_cfx_image(&G.img[1], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, NULL))
        for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++)
            if (what >> rows[i].full & 1) rows[i].pass(&c, s);
    if (c.held) {
        vk_cfx_copy(c.cb, c.held, img, level, layer);
        ex->recorded += 12;
    }
    if (c.held && !(G.logged >> resolved & 1)) {
        G.logged |= 1 << resolved;
        rt_log("vk: effects on the finished picture at %ux%u%s", w, h, resolved ? ", after the upscaler" : "");
    }
    vk_cfx_unlock();
    vk_exec_draw_new_cb(ex);
    return c.held != NULL;
}

int vk_post_draw(VkExec *ex, VkFxDraw *d) {
    const VkExecTarget *t = &ex->color[0];
    if (!d->has_fs || !gfx_shader_is_tonemap(d->fs) || ex->pass_ncolor < 1 || !t->img) return 0;
    Snap s = snap();
    return full_on(&s) && vk_scene_world_picture(t->width, t->height) ? VK_FX_DRAW_PASS_END : 0;
}

void vk_post_tonemap_end(VkExec *ex) {
    const VkExecTarget *t = &ex->color[0];
    if (!t->image || !t->img || t->samples > 1 || t->is3d) return;
    Snap s = snap();
    // In SDR the picture is in the colour grade's stand-in for the target (vk_color_grade.c)
    VkImage img = t->image;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t level = t->level, layer = t->base_layer;
    if (vk_color_is_alias(img)) {
        vk_color_alias_get_active(NULL, &view, &img);
        level = layer = 0;
    } else {
        view = vk_exec_target_view(t->img, t->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1, 0);
    }
    if (!view || !img) return;
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    G.waiting = vk_upscaler_running() && t->width < out[0];
    int what = full_on(&s) && !G.waiting ? 2 : 0;
    if (!what) return;
    if (run(ex, &s, img, view, level, layer, t->width, t->height, what, vk_dlaa_resolved_jitter(NULL)) && img == t->image)
        vk_texture_storage_written(t->img);   // a write-back snapshot made before is stale
}

void vk_post_upscaled(VkExec *ex, VkImage img, VkImageView view, uint32_t w, uint32_t h) {
    if (!G.waiting) return;
    G.waiting = 0;
    Snap s = snap();
    if (full_on(&s)) run(ex, &s, img, view, 0, 0, w, h, 2, 1);
}

void vk_post_release(void) {
    if (!vk_ctx()) return;
    vk_cfx_pipe_free(&G.paint), vk_cfx_pipe_free(&G.sharp);
    vk_cfx_image_free(&G.img[0]), vk_cfx_image_free(&G.img[1]);
    memset(&G, 0, sizeof G);
}
