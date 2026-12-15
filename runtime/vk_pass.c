// The pass layer: recognition of TotK's render passes and the table of effect hooks (vk_pass.h).
#include "vk_pass.h"
#include "vk_color_grade.h"
#include "vk_dlaa.h"
#include "vk_exec.h"
#include "vk_msaa.h"
#include "vk_scene.h"

// ---- Recognition

int vk_pass_gbuffer(const VkExec *ex, VkPassGbuf *g) {
    *g = (VkPassGbuf){0};
    if (ex->pass_noatt || ex->pass_w < 640 || ex->depth.format != VK_FORMAT_D32_SFLOAT || ex->depth.level) return 0;
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++) {
        const VkExecTarget *t = &ex->color[i];
        if (!t->image || t->level || t->width != ex->pass_w || t->height != ex->pass_h) continue;
        if (i == 0 && t->format == VK_FORMAT_R8G8B8A8_UNORM) g->obj_id = t;
        else if (i == 1 && t->format == VK_FORMAT_R8G8B8A8_SRGB) g->albedo = t;
        else if (i == 3 && t->format == VK_FORMAT_R8G8B8A8_UNORM) g->normal = t;
        else if (t->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && !g->scene) g->scene = t;
        else if (t->format == VK_FORMAT_R32_SFLOAT && !g->lin_depth) g->lin_depth = t;
    }
    return 1;
}

int vk_pass_is_lighting(const VkExec *ex, const VkExecTarget *scene) {
    const VkExecTarget *t = &ex->color[0];
    return scene->image && ex->pass_ncolor == 8 && t->image && t->img && !t->level &&
           t->format == VK_FORMAT_R8G8B8A8_UNORM && ex->pass_w * 2 == scene->width && ex->pass_h * 2 == scene->height;
}

int vk_pass_is_composite(const VkExec *ex, const VkExecTarget *scene) {
    return scene->image && ex->pass_ncolor >= 1 && ex->color[0].image == scene->image && !ex->color[0].level &&
           ex->depth.format == VK_FORMAT_D16_UNORM && ex->pass_w == scene->width && ex->pass_h == scene->height;
}

int vk_pass_is_linear_depth(const VkExec *ex, const VkExecTarget *scene) {
    const VkExecTarget *t = &ex->color[0];
    return scene->image && ex->pass_ncolor == 1 && !ex->depth.image && t->image && t->format == VK_FORMAT_R32_SFLOAT &&
           t->width == scene->width && t->height == scene->height && !t->level;
}

int vk_pass_is_shadow_cascade(const VkExec *ex) {
    return !ex->pass_noatt && ex->pass_ncolor == 0 && ex->depth.image && ex->depth.format == VK_FORMAT_D16_UNORM &&
           ex->pass_w >= 256 && ex->pass_w == ex->pass_h;
}

int vk_pass_is_sky_cube(const VkExec *ex) {
    if (ex->pass_noatt || ex->pass_ncolor != 1) return 0;
    const VkExecTarget *t = &ex->color[0];
    if (!t->image || !t->img || t->level || t->width < 16 || t->width > 128 || t->width != t->height) return 0;
    if (t->img->layers != 6) return 0;
    return t->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || t->format == VK_FORMAT_R16G16B16A16_SFLOAT;
}

int vk_pass_is_enclosure(const VkExec *ex) {
    const VkExecTarget *t = &ex->color[0];
    return ex->pass_ncolor == 1 && t->image && t->img && !t->level && t->format == VK_FORMAT_R16_SFLOAT &&
           t->width == 16 && t->height == 16 && t->img->layers == 6 && t->base_layer < 6;
}

// ---- Hooks

static int dlaa_plan(const VkExec *ex, int pass, VkExecJob *j) { return pass && vk_dlaa_plan(ex, j); }
// The game's FXAA draw with fxaa off, or its scaling draw while DLSS or FSR scales the scene (vk_dlaa.c).
static int dlaa_draw(VkExec *ex, VkFxDraw *d) { return vk_dlaa_skip_draw(ex, d->fs) ? VK_FX_DRAW_SKIP : 0; }
// Cel shading off (TOTK_CEL_SHADING=0): a cel-shaded fragment shader is swapped for its smooth companion after the
// shader memo and before the pipeline memo, so the toggle takes effect on the next draw (vk_cel.c vk_cel_select).
static int cel_draw(VkExec *ex, VkFxDraw *d) {
    (void)ex;
    if (d->has_fs && d->fs) d->fs = vk_cel_select(d->fs);
    return 0;
}

// In replay order, indexed by the VK_FX_HOOK_* names. At a pass start contact shadows come before the scene effects,
// which read the scene colour the march darkened, and DLAA's records last, as it copies the lit scene both finished. At
// a draw: DLSS's skip, then cel shading's swap, then the scene's tonemap mark (vk_scene.c), then the colour grade, which
// sees the tonemap draw with the shader it is recorded with.
const VkFxHook vk_fx_hooks[VK_FX_HOOKS] = {
    [VK_FX_HOOK_CONTACT] = {.name = "contact shadows", .plan = vk_contact_plan, .exec = vk_contact_exec, .at_flush = 1,
                            .revive = 1},
    [VK_FX_HOOK_SCENE] = {.name = "scene effects", .plan = vk_scene_plan, .exec = vk_scene_exec,
                          .flush_prep = vk_msaa_flush, .at_flush = 1, .revive = 1},
    [VK_FX_HOOK_DLSS] = {.name = "DLSS", .plan = dlaa_plan, .exec = vk_dlaa_exec, .pass_prep = vk_dlaa_pass_prep,
                         .draw = dlaa_draw},
    [VK_FX_HOOK_CEL] = {.name = "cel shading", .draw = cel_draw},
    [VK_FX_HOOK_TONEMAP] = {.name = "tonemap mark", .draw = vk_scene_tonemap_draw},
    // The game's tonemap draw renders into a stand-in, graded before the HUD once its pass ends (SDR only).
    [VK_FX_HOOK_COLOR_GRADE] = {.name = "colour grade", .draw = vk_color_grade_draw, .pass_end = vk_color_grade_exec},
};
const int vk_fx_nhooks = VK_FX_HOOKS;

void vk_fx_pass_begin(VkExec *ex) {
    for (int i = 0; i < vk_fx_nhooks; i++) {
        const VkFxHook *k = &vk_fx_hooks[i];
        if (k->pass_prep) k->pass_prep(ex);
        VkExecJob j;
        if (k->plan && !ex->chunked && k->plan(ex, 1, &j)) k->exec(ex, &j);
    }
}

void vk_fx_flush(VkExec *ex) {
    for (int i = 0; i < vk_fx_nhooks; i++) {
        const VkFxHook *k = &vk_fx_hooks[i];
        if (!k->at_flush || !k->plan) continue;
        if (k->flush_prep) k->flush_prep(ex);
        VkExecJob j;
        if (!ex->chunked && k->plan(ex, 0, &j)) k->exec(ex, &j);
    }
}

int vk_fx_draw(VkExec *ex, VkFxDraw *d) {
    for (int i = 0; i < vk_fx_nhooks; i++) {
        int r = vk_fx_hooks[i].draw ? vk_fx_hooks[i].draw(ex, d) : 0;
        if (r & VK_FX_DRAW_PASS_END) ex->fx_end |= 1u << i;
        if (r & VK_FX_DRAW_SKIP) return 1;
    }
    return 0;
}

void vk_fx_pass_end(VkExec *ex) {
    uint32_t m = ex->fx_end;
    ex->fx_end = 0;
    for (int i = 0; m; i++, m >>= 1)
        if (m & 1) vk_fx_hooks[i].pass_end(ex);
}

int vk_fx_end_due(const VkExec *ex, int hook) { return ex->fx_end >> hook & 1; }

static void revive_opt(VkExecTarget *t) {
    const VkTexImage *ti = t->img ? vk_texture_get(t->tex) : NULL;
    t->img = ti, t->image = ti ? ti->image : VK_NULL_HANDLE;
}

int vk_fx_revive(VkExecJob *j) {
    revive_opt(&j->sun);
    revive_opt(&j->albedo);
    revive_opt(&j->normal);
    revive_opt(&j->encl);
    const VkTexImage *si = vk_texture_get(j->scene.tex), *di = vk_texture_get(j->depth.tex);
    if (!si || !di) return 0;
    j->scene.img = si, j->scene.image = si->image, j->depth.img = di, j->depth.image = di->image;
    return 1;
}
