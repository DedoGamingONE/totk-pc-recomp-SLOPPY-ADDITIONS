// Purah Pad photos. At the shutter the game draws the finished picture, before its HUD, into a 1280x720 RGB10A2 target
// with a plain one-texture copy, and that target becomes the album's JPEG. The copy takes one bilinear sample per photo
// pixel: from a 1920x1080 picture edges come out rough, and from 3840x2160 eight of nine pixels are left out (frame
// dumps of 1.2.1 at both sizes, 2026-12-23). The JPEG itself is at quality 98 already. So that one draw gets a fragment
// shader that weighs all the pixels it covers (shaders/pad_photo.frag). The photo keeps its size and format, which the
// album, the compendium and the photo quests read.
#include "vk_pad_photo.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_exec.h"

#include "pad_photo_spv.h"
static const char PAD_PHOTO_RES[] =
    "{\"key\":\"pad_photo\",\"stage\":\"ps\",\"notes\":[],\"cbufs\":[],\"sbufs\":[],\"textures\":["
    "{\"binding\":1,\"type\":3,\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":8,\"array\":1,\"separate\":false,"
    "\"flags\":0}],\"images\":[]}";
static const GfxShader *photo_fs;

static void photo_init(void *arg) {
    (void)arg;
    if (!rt_knob("PAD_PHOTO_FILTER", "1")) return;   // 0 (test): the game's own copy
    photo_fs = gfx_shader_own(pad_photo_spv, sizeof pad_photo_spv / 4, PAD_PHOTO_RES);
    if (!photo_fs) rt_log("pad photo: the filter shader failed validation: photos keep the game's copy");
}

// The game's copy reads fragment texture slot 0 and nothing else.
static int plain_copy(const GfxShader *fs) {
    const GfxShaderRes *r;
    return gfx_shader_resources(fs, GFX_RES_TEX, &r) == 1 && !r->separate && r->slot == 0 && r->count <= 1;
}

int vk_pad_photo_draw(VkExec *ex, VkFxDraw *d) {
    const VkExecTarget *c = &ex->color[0];
    if (ex->pass_ncolor != 1 || ex->pass_w != 1280 || ex->pass_h != 720 || ex->depth.image || !c->image ||
        c->format != VK_FORMAT_A2B10G10R10_UNORM_PACK32 || !d->has_fs || !d->fs || d->count > 6)
        return 0;
    uint64_t h = ex->tex[1][0];   // 1: NVN's fragment stage
    if (!h || !plain_copy(d->fs)) return 0;
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    vk_texture_lock();
    const VkTexImage *src = vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL);
    int picture = src && src->samples == 1 && vk_pass_scene_color(src->format) && src->width == out[0] &&
                  src->height == out[1] && src->width > ex->pass_w;
    vk_texture_unlock();
    if (!picture) return 0;
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, photo_init, NULL);
    if (!photo_fs) return 0;
    static int logged;
    if (!__atomic_exchange_n(&logged, 1, __ATOMIC_RELAXED))
        rt_log("pad photo: %ux%u picture filtered into a %ux%u photo", out[0], out[1], ex->pass_w, ex->pass_h);
    d->fs = photo_fs;
    return 0;
}
