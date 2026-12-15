// The HUD hide (vk_hud_hide.h): the game's HUD is the draws after the world's tonemap into the tonemapped picture's
// canvas, so the hide leaves those out.
#include "vk_hud_hide.h"
#include "gfx.h"
#include "host.h"
#include "input.h"
#include "vk_exec.h"
#include "vk_pass.h"
#include "vk_scene.h"

// The world's tonemap draw marks the context's state with the frame and its size (VkExec.hud_frame): the draws after it
// in that frame are the post effects, the scaling to the output size and the HUD. Only while the hide is on, so the
// scan and the chunks agree with the sequential replay (TOTK_REPLAY_STATE_CHECK).
static void mark(VkExec *ex, const GfxShader *fs) {
    if (!fs || !gfx_shader_is_tonemap(fs) || ex->pass_ncolor < 1 || !freecam_hide_hud_active()) return;
    uint32_t w = ex->color[0].width, h = ex->color[0].height;
    if (!vk_scene_world_tonemap(w, h)) return;
    ex->hud_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1;
    ex->hud_w = w, ex->hud_h = h;
}

// A draw into a G-buffer (several targets and depth) begins another scene: the draws after it are not the HUD until
// that scene's own tonemap. As a menu opens the game renders the world a second time in the frame, after the HUD, to
// blur it behind the menu; with the first tonemap's mark kept, its draws were skipped and the backdrop came out black.
static void scene_again(VkExec *ex) {
    if (ex->hud_frame && ex->pass_ncolor >= 4 && ex->depth.image) ex->hud_frame = 0;
}

// The scan marks the tonemap where the sequential replay would. A shader not translated yet (its first frames) leaves
// the HUD of the chunks after it on screen for that frame.
void vk_hud_hide_scan_draw(VkExec *s, const GfxShader *fs) {
    scene_again(s);
    if (fs) mark(s, fs);
}

// After the world's tonemap in this frame, as this context's ops passed it (mark), a draw into a single target the size
// of the tonemapped picture or of the output, in a pass without depth, is the HUD, skipped unless it is a full-screen
// copy of the picture itself. The game tonemaps at the scene size and draws its HUD after scaling the picture to the
// output size (1600x900 and 1920x1080 at its own resolution), so the output size is the HUD's canvas whenever the two
// differ; the scaling draw is one of the full-screen copies. Its post effects after the tonemap (the bloom composite,
// FXAA) have the scene depth attached, and so has the scene it renders into the HUD's canvas as a menu opens, to blur
// behind the menu (skipped, the inventory's backdrop was black). The menus themselves draw no world and keep
// everything they draw.
int vk_hud_hide_draw(VkExec *ex, VkFxDraw *d) {
    int is_tm = d->has_fs && d->fs && gfx_shader_is_tonemap(d->fs);
    if (is_tm) mark(ex, d->fs);
    scene_again(ex);
    if (is_tm || !freecam_hide_hud_active()) return 0;
    if (ex->hud_frame != __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1) return 0;
    if (ex->pass_ncolor != 1 || !ex->color[0].image || ex->depth.image) return 0;
    unsigned out[2], scene[2];
    if (!(ex->pass_w == ex->hud_w && ex->pass_h == ex->hud_h) &&
        !(res_sizes(out, scene), ex->pass_w == out[0] && ex->pass_h == out[1]))
        return 0;
    int fs_copy = d->count <= 6 && !(ex->pipe.color.blend_en & 1) && d->scissor.extent.width * 2 >= ex->pass_w &&
                  d->scissor.extent.height * 2 >= ex->pass_h;
    return fs_copy ? 0 : VK_FX_DRAW_SKIP;
}
