// Shared per-frame scene tracker, Hi-Z depth pyramid, pass classifier, and Phase 1.0 audit logger.
#include "vk_scene.h"
#include "vk_color_grade.h"
#include "vk_dof.h"
#include "vk_gtao.h"
#include "vk_hwrt.h"
#include "vk_msaa.h"
#include "vk_prof.h"
#include "vk_ssrt.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "hiz_depth_spv.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_pass.h"
#include "vk_beams.h"
#include "vk_mblur.h"
#include "vk_shafts.h"

#define HIZ_MAX_LEVELS 5

static struct {
    int tried, ok;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline hiz_pipe;
    VkSampler sampler;
    VkImage hiz_img;
    VmaAllocation hiz_alloc;
    VkImageView hiz_full;
    VkImageView hiz_mip[HIZ_MAX_LEVELS];
    uint32_t hiz_w, hiz_h, hiz_levels;

    // Tracked frame targets (updated in replay / scan order)
    VkExecTarget scene, albedo, normal, obj_id, depth, hw_depth, sun, sky_cube;
    uint64_t sky_frame;                // the frame (gfx_counters.frames) sky_cube was rendered in, and its image's
    uint32_t sky_levels;               // level count
    VkExecTarget shadow;               // the shadow cascades' depth array, and the frame it was last rendered in
    uint64_t shadow_frame;
    VkSceneCam cam;
    uint64_t c4;
    int pending;
    uint64_t late_c4;   // sun shafts or motion blur are due at this frame's bloom start: the scene's c4
                        // (vk_scene_plan); 0: not due
    float reproj[16];   // VkExecJob.reproj as the scene effects' plan worked it out, kept for the late job
    uint64_t reproj_frame;   // the frame (gfx_counters.frames) it belongs to
    int reproj_near;         // 1: the camera of the scene before was close to this one's (no cut, no warp)
    int after_tonemap;
    int gbuf_this_frame;   // a G-buffer pass since the last present (vk_scene_plan): the world was drawn
    uint32_t tm_w, tm_h;

    // One-time Phase 1.0 audit flags
    int logged_gbuf, logged_light, logged_comp, logged_tm_draw, logged_shadow, logged_sky, logged_cam;
} S;

const VkSceneCam *vk_scene_camera(void) { return &S.cam; }

int vk_scene_needs_storage(void) {
    // Always request STORAGE_BIT on full-res B10G11R11 scene targets (checked against format features
    // in vk_texture.c) so live toggling of Photo-Mode DoF, GTAO, SSR/SSGI, and HWRT works without restart.
    return 1;
}

static int vk_scene_any_fx_active(void);   // any row of stages (below) on

void vk_scene_mark_tonemap_done(uint32_t w, uint32_t h) {
    S.tm_w = w;
    S.tm_h = h;
    vk_hwrt_frame_reset();
    vk_msaa_frame_end();
    __atomic_store_n(&S.after_tonemap, 1, __ATOMIC_RELEASE);
}

// The game's menus tonemap too (the inventory a 1920x1080 picture and its item previews at about 216x216) in frames
// that draw no world.
int vk_scene_world_tonemap(uint32_t w, uint32_t h) {
    return __atomic_load_n(&S.gbuf_this_frame, __ATOMIC_ACQUIRE) && w && w == S.scene.width && h == S.scene.height;
}

void vk_scene_present(void) { __atomic_store_n(&S.gbuf_this_frame, 0, __ATOMIC_RELEASE); }

// The tonemap mark's draw hook (vk_pass.c): the game's tonemap draw ends the scene (vk_scene_mark_tonemap_done).
int vk_scene_tonemap_draw(VkExec *ex, VkFxDraw *d) {
    if (!d->has_fs || !d->fs) return 0;
    vk_scene_audit_tonemap_draw(ex, d->fs);
    if (gfx_shader_is_tonemap(d->fs) && ex->pass_ncolor >= 1 && ex->color[0].img)
        vk_scene_mark_tonemap_done(ex->color[0].width, ex->color[0].height);
    return 0;
}

int vk_scene_after_tonemap(uint32_t *w, uint32_t *h) {
    if (!__atomic_load_n(&S.after_tonemap, __ATOMIC_ACQUIRE)) return 0;
    if (w) *w = S.tm_w;
    if (h) *h = S.tm_h;
    return 1;
}

static int init_hiz(VkCtx *c) {
    S.tried = 1;
    S.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &S.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = (float)HIZ_MAX_LEVELS};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof hiz_depth_spv, .pCode = hiz_depth_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!S.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &S.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &S.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &S.sampler) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("vk_scene: Hi-Z pipeline init failed");
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = S.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &S.hiz_pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        rt_log("vk_scene: Hi-Z compute pipeline creation failed (%d)", (int)r);
        return 0;
    }
    return S.ok = 1;
}

static void free_hiz(VkCtx *c) {
    if (S.hiz_full) vkDestroyImageView(c->device, S.hiz_full, NULL);
    for (int i = 0; i < HIZ_MAX_LEVELS; i++) {
        if (S.hiz_mip[i]) vkDestroyImageView(c->device, S.hiz_mip[i], NULL);
        S.hiz_mip[i] = VK_NULL_HANDLE;
    }
    if (S.hiz_img) vmaDestroyImage(c->vma, S.hiz_img, S.hiz_alloc);
    S.hiz_full = VK_NULL_HANDLE, S.hiz_img = VK_NULL_HANDLE;
    S.hiz_w = S.hiz_h = S.hiz_levels = 0;
}

static void defer_hiz(void) {
    vk_defer_view(S.hiz_full);
    for (int i = 0; i < HIZ_MAX_LEVELS; i++) {
        vk_defer_view(S.hiz_mip[i]);
        S.hiz_mip[i] = VK_NULL_HANDLE;
    }
    vk_defer_image(S.hiz_img, S.hiz_alloc);
    S.hiz_full = VK_NULL_HANDLE;
    S.hiz_img = VK_NULL_HANDLE;
    S.hiz_alloc = NULL;
    S.hiz_w = S.hiz_h = S.hiz_levels = 0;
}

static int ensure_hiz(VkCtx *c, uint32_t w, uint32_t h) {
    uint32_t hw = w > 1 ? w / 2 : 1, hh = h > 1 ? h / 2 : 1;
    if (S.hiz_img && S.hiz_w == hw && S.hiz_h == hh) return 1;
    uint32_t lv = 1, tw = hw, th = hh;
    while (lv < HIZ_MAX_LEVELS && (tw > 1 || th > 1)) {
        tw = tw > 1 ? tw / 2 : 1;
        th = th > 1 ? th / 2 : 1;
        lv++;
    }
    VkImage img = VK_NULL_HANDLE;
    VmaAllocation alloc = NULL;
    VkImageView full = VK_NULL_HANDLE;
    VkImageView mips[HIZ_MAX_LEVELS] = {0};
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R32_SFLOAT, .extent = {hw, hh, 1}, .mipLevels = lv, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &img, &alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R32_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, lv, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &full) != VK_SUCCESS) {
        vmaDestroyImage(c->vma, img, alloc);
        return 0;
    }
    for (uint32_t i = 0; i < lv; i++) {
        vi.subresourceRange.baseMipLevel = i;
        vi.subresourceRange.levelCount = 1;
        if (vkCreateImageView(c->device, &vi, NULL, &mips[i]) != VK_SUCCESS) {
            for (uint32_t j = 0; j < i; j++) vkDestroyImageView(c->device, mips[j], NULL);
            vkDestroyImageView(c->device, full, NULL);
            vmaDestroyImage(c->vma, img, alloc);
            return 0;
        }
    }
    if (S.hiz_img || S.hiz_full) defer_hiz();
    S.hiz_img = img;
    S.hiz_alloc = alloc;
    S.hiz_full = full;
    for (uint32_t i = 0; i < lv; i++) S.hiz_mip[i] = mips[i];
    S.hiz_w = hw, S.hiz_h = hh, S.hiz_levels = lv;
    return 1;
}

VkImageView vk_scene_hiz_view(uint32_t *w, uint32_t *h, uint32_t *levels) {
    if (!S.hiz_full) return VK_NULL_HANDLE;
    if (w) *w = S.hiz_w;
    if (h) *h = S.hiz_h;
    if (levels) *levels = S.hiz_levels;
    return S.hiz_full;
}

// TotK's G-buffer passes (vk_pass_gbuffer): both six-slot primary opaque passes (Link and Zelda, cliffs, terrain,
// rocks, grass: slots 0 object id, 1 albedo, 3 normal and smoothness, a B10G11R11 scene colour, D32F) and eight-slot
// passes, which add an R32F linear depth. The scene colour and either the linear depth or albedo and normal.
static int is_gbuffer(const VkExec *ex, VkPassGbuf *g) {
    if (ex->pass_ncolor < 6 || !vk_pass_gbuffer(ex, g)) return 0;
    if (!g->scene || (!g->lin_depth && (!g->albedo || !g->normal))) return 0;
    if (!S.logged_gbuf && g->lin_depth) {
        S.logged_gbuf = 1;
        char buf[384];
        int o = snprintf(buf, sizeof buf, "vk_scene: audit G-buffer %ux%u ncolor=%u depth=%d:",
                         ex->pass_w, ex->pass_h, ex->pass_ncolor, (int)ex->depth.format);
        for (uint32_t i = 0; i < ex->pass_ncolor && i < 8 && o < (int)sizeof buf - 32; i++)
            o += snprintf(buf + o, sizeof buf - (size_t)o, " [%u]=fmt:%d", i, (int)ex->color[i].format);
        rt_log("%s", buf);
    }
    return 1;
}

static int is_lighting(const VkExec *ex) {
    int ok = vk_pass_is_lighting(ex, &S.scene);
    if (ok && !S.logged_light) {
        S.logged_light = 1;
        rt_log("vk_scene: audit half-res lighting pass %ux%u (8 targets, [0]=fmt:%d)", ex->pass_w, ex->pass_h,
               (int)ex->color[0].format);
    }
    return ok;
}

static int is_composite(const VkExec *ex) {
    int ok = vk_pass_is_composite(ex, &S.scene);
    if (ok && !S.logged_comp) {
        S.logged_comp = 1;
        rt_log("vk_scene: audit lighting composite %ux%u scene_fmt=%d depth_fmt=%d",
               ex->pass_w, ex->pass_h, (int)ex->color[0].format, (int)ex->depth.format);
    }
    return ok;
}

static int is_shadow_cascade(const VkExec *ex) {
    int ok = vk_pass_is_shadow_cascade(ex);
    if (ok && !S.logged_shadow) {
        S.logged_shadow = 1;
        rt_log("vk_scene: audit shadow cascade pass %ux%u layers=%u depth_fmt=%d",
               ex->pass_w, ex->pass_h, ex->pass_layers, (int)ex->depth.format);
    }
    return ok;
}

VkScenePassKind vk_scene_classify_pass(const VkExec *ex) {
    VkPassGbuf g;
    if (is_gbuffer(ex, &g)) return SCENE_PASS_GBUF;
    if (is_shadow_cascade(ex)) return SCENE_PASS_SHADOW;
    if (is_lighting(ex)) return SCENE_PASS_LIGHTING;
    if (is_composite(ex)) return SCENE_PASS_COMPOSITE;
    return SCENE_PASS_OTHER;
}

int vk_scene_plan(const VkExec *ex, int pass, VkExecJob *j) {
    if (pass) {
        VkPassGbuf g;
        const p_bind_buf *b = &ex->ubo[1][1];
        if (!b->addr || b->size != 0x940) b = &ex->ubo[0][1];
        if (b->addr && b->size == 0x940) S.c4 = b->addr;
        if (vk_pass_is_sky_cube(ex)) {
            // The environment cube: each frame the game filters two faces of a 64x64 cube with a mip chain from its
            // probe of the surroundings (terrain, walls and sky around the camera; all six faces are new every three
            // frames). Some frames also convolve cubes of one level in scratch memory, which match the recogniser
            // too: within a frame the cube with mips wins, whichever comes first.
            uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
            uint32_t levels = ex->color[0].img->levels;
            if (S.sky_frame != fr || levels >= S.sky_levels) {
                S.sky_cube = ex->color[0], S.sky_frame = fr, S.sky_levels = levels;
                if (!S.logged_sky) {
                    S.logged_sky = 1;
                    rt_log("vk_scene: the game's environment cube found (%ux%ux6, %u levels, fmt=%d)",
                           S.sky_cube.width, S.sky_cube.height, levels, (int)S.sky_cube.format);
                }
            }
            return 0;
        }
        if (is_gbuffer(ex, &g)) {
            vk_color_alias_begin_frame();
            __atomic_store_n(&S.after_tonemap, 0, __ATOMIC_RELEASE);
            S.pending = 0;
            S.late_c4 = 0;
            S.scene = *g.scene;
            __atomic_store_n(&S.gbuf_this_frame, 1, __ATOMIC_RELEASE);
            S.hw_depth = ex->depth;
            if (g.lin_depth) S.depth = *g.lin_depth;
            if (g.albedo) S.albedo = *g.albedo;
            // An eight-slot G-buffer pass can omit slot 3. Never reuse another pass's material.
            S.normal = g.normal ? *g.normal : (VkExecTarget){0};
            if (g.obj_id) S.obj_id = *g.obj_id;
            S.sun = (VkExecTarget){0};
            return 0;
        }
        // The standalone full-size R32F linearise pass right after a six-slot G-buffer pass
        if (vk_pass_is_linear_depth(ex, &S.scene)) {
            S.depth = ex->color[0];
            return 0;
        }
        if (is_shadow_cascade(ex)) {   // four passes a frame, a layer of one image each
            S.shadow = ex->depth;
            S.shadow_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        }
        if (is_lighting(ex)) {
            S.sun = ex->color[0];
            return 0;
        }
        if (is_composite(ex)) {
            // Motion blur needs the camera the plan below keeps, so it asks for that plan too
            S.pending = (S.c4 != 0 && S.depth.image != VK_NULL_HANDLE &&
                         (vk_scene_any_fx_active() || vk_mblur_wanted()));
            S.late_c4 = S.depth.image != VK_NULL_HANDLE &&
                        (vk_shafts_wanted() || vk_mblur_wanted() || vk_beams_wanted()) ? S.c4 : 0;
            return 0;
        }
        // The sun shafts and the motion blur wait for the sky, the clouds and the transparents the game draws after
        // the composite: they run where its bloom chain starts, with the camera of the composite (a later pass may
        // bind another c4).
        if (S.late_c4 && !S.pending && vk_pass_is_bloom_start(ex, S.scene.width)) {
            uint64_t c4 = S.late_c4;
            S.late_c4 = 0;
            const float *u = (const float *)(uintptr_t)c4;
            if (!mem_guest_readable(c4, 0x940)) return 0;
            float lx = -u[44 * 4 + 0], ly = -u[44 * 4 + 1], lz = -u[44 * 4 + 2];
            float ll = sqrtf(lx * lx + ly * ly + lz * lz);
            if (!(ll > 1e-6f)) lx = ly = lz = 0, ll = 1;   // no light direction: the shafts skip the frame
            memset(j, 0, sizeof *j);
            j->kind = VK_JOB_SCENE_LATE;
            j->scene = S.scene;
            j->depth = S.depth;
            j->obj_id = S.obj_id;
            // For the light beams: this frame's shadow cascades with their matrices and splits (c4 rows 42..58, as
            // the game's lighting shader reads them), the environment cube when it is fresh, and the view rows
            uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
            if (S.shadow.img && S.shadow_frame == fr) {
                j->shadow = S.shadow;
                memcpy(j->shadow_m, u + 42 * 4, sizeof j->shadow_m);
            }
            if (S.sky_cube.img && fr - S.sky_frame <= 3) j->sky_cube = S.sky_cube;
            memcpy(j->view, u, sizeof j->view);
            j->pc[0] = u[7 * 4 + 0], j->pc[1] = u[8 * 4 + 1], j->pc[2] = u[14 * 4 + 1];
            j->pc[4] = lx / ll, j->pc[5] = ly / ll, j->pc[6] = lz / ll;
            // The motion blur's line: this scene's reprojection, when the scene before it was seen from nearby
            if (S.reproj_near && S.reproj_frame == __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED)) {
                memcpy(j->reproj, S.reproj, sizeof j->reproj);
                j->reproj_ok = 1;
            }
            return 1;
        }
    }
    if (!S.pending) return 0;
    S.pending = 0;
    const float *u = (const float *)(uintptr_t)S.c4;
    if (!u || !mem_guest_readable(S.c4, 0x940)) return 0;
    float lx = -u[44 * 4 + 0], ly = -u[44 * 4 + 1], lz = -u[44 * 4 + 2];
    float ll = sqrtf(lx * lx + ly * ly + lz * lz);
    float px = u[7 * 4 + 0], py = u[8 * 4 + 1], znear = u[14 * 4 + 0], zfar = u[14 * 4 + 1];
    if (!(px > 0) || !(py > 0) || !(zfar > 1)) return 0;
    if (!(ll > 1e-6f)) lx = 0, ly = 1, lz = 0, ll = 1;
    float sv[3] = {lx / ll, ly / ll, lz / ll};

    // Update world-space camera snapshot (c4 rows 0..2 = View 3x4, rows 3..6 = VP 4x4, rows 7..10 = Proj 4x4)
    // For later light work: fragment uniform slot N of the composite's draws is the translated shaders' c(N+3)
    // (measured on 1.2.1: slot 1 is c4; slot 6, 0x11c0 bytes, is c9, whose row 4 is the sun's world direction, pointing
    // away from the sun, and row 5 its colour; slot 10, 0x3a0 bytes, is c13).
    if (S.cam.valid) {
        memcpy(S.cam.prev_vp, S.cam.vp, sizeof S.cam.prev_vp);
        memcpy(S.cam.prev_cam_world, S.cam.cam_world, sizeof S.cam.prev_cam_world);
        S.cam.prev_valid = 1;
    }
    memcpy(S.cam.view, u + 0, 12 * sizeof(float));
    memcpy(S.cam.vp,   u + 12, 16 * sizeof(float));
    memcpy(S.cam.proj, u + 28, 16 * sizeof(float));
    // Exact camera world position: cam_world = -R^T * t
    S.cam.cam_world[0] = -(u[0] * u[3] + u[4] * u[7] + u[8]  * u[11]);
    S.cam.cam_world[1] = -(u[1] * u[3] + u[5] * u[7] + u[9]  * u[11]);
    S.cam.cam_world[2] = -(u[2] * u[3] + u[6] * u[7] + u[10] * u[11]);
    // World forward = R^T * (0, 0, -1) = -row2(R)
    S.cam.cam_fwd[0] = -u[8];
    S.cam.cam_fwd[1] = -u[9];
    S.cam.cam_fwd[2] = -u[10];
    // World-space sun direction = R^T * sun_view
    S.cam.sun_view[0] = sv[0]; S.cam.sun_view[1] = sv[1]; S.cam.sun_view[2] = sv[2];
    float swx = u[0] * sv[0] + u[4] * sv[1] + u[8]  * sv[2];
    float swy = u[1] * sv[0] + u[5] * sv[1] + u[9]  * sv[2];
    float swz = u[2] * sv[0] + u[6] * sv[1] + u[10] * sv[2];
    float swl = sqrtf(swx * swx + swy * swy + swz * swz);
    if (swl > 1e-6f) swx /= swl, swy /= swl, swz /= swl;
    S.cam.sun_world[0] = swx; S.cam.sun_world[1] = swy; S.cam.sun_world[2] = swz;
    S.cam.px = px; S.cam.py = py; S.cam.znear = znear > 0.001f ? znear : 0.1f; S.cam.zfar = zfar;
    S.cam.valid = 1;
    if (!S.logged_cam && fabsf(S.cam.cam_world[0]) + fabsf(S.cam.cam_world[2]) > 1.0f) {
        S.logged_cam = 1;
        rt_log("vk_scene: world camera locked (pos=%.1f %.1f %.1f, fwd=%.2f %.2f %.2f, sun_w=%.2f %.2f %.2f)",
               S.cam.cam_world[0], S.cam.cam_world[1], S.cam.cam_world[2],
               S.cam.cam_fwd[0], S.cam.cam_fwd[1], S.cam.cam_fwd[2],
               S.cam.sun_world[0], S.cam.sun_world[1], S.cam.sun_world[2]);
    }

    float w = (float)S.scene.width, h = (float)S.scene.height;
    memset(j, 0, sizeof *j);
    j->kind = VK_JOB_SCENE_FX;
    j->scene = S.scene;
    j->depth = S.depth;
    j->hw_depth = S.hw_depth;
    j->sun = S.sun;
    j->albedo = S.albedo;
    j->normal = S.normal;
    j->obj_id = S.obj_id;
    // A cube last rendered more than a few frames ago may be freed by now (a loading screen): none then
    if (S.sky_cube.img && __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) - S.sky_frame <= 3)
        j->sky_cube = S.sky_cube;
    memcpy(j->view, S.cam.view, sizeof j->view);
    j->pc[0] = px;      j->pc[1] = py;      j->pc[2] = zfar;   j->pc[3] = 0.0f;
    j->pc[4] = sv[0];   j->pc[5] = sv[1];   j->pc[6] = sv[2];  j->pc[7] = 0.0f;
    j->pc[8] = w;       j->pc[9] = h;       j->pc[10] = 1.0f / w; j->pc[11] = 1.0f / h;
    // For the effects that keep a history (vk_ssrt.c): a view-space position of this scene in the clip space of the
    // scene before it, prev_vp * inverse(view). The view is a rotation R and a translation t (rows 0..2 of c4), so its
    // inverse is R^T and the camera's world position.
    if (S.cam.prev_valid) {
        const float *v = S.cam.view, *p = S.cam.prev_vp;
        float inv[16] = {v[0], v[4], v[8], S.cam.cam_world[0],
                         v[1], v[5], v[9], S.cam.cam_world[1],
                         v[2], v[6], v[10], S.cam.cam_world[2],
                         0, 0, 0, 1};
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                j->reproj[r * 4 + c] = p[r * 4] * inv[c] + p[r * 4 + 1] * inv[4 + c] + p[r * 4 + 2] * inv[8 + c] +
                                       p[r * 4 + 3] * inv[12 + c];
        j->reproj_ok = 1;
        // Kept for the late job (motion blur). A camera that jumped is no motion to blur along: more than 4 m
        // between two scenes, or the point straight ahead further than a quarter of the picture from the middle of
        // the previous one (behind that camera included).
        const float *r = j->reproj, *cw = S.cam.cam_world, *pw = S.cam.prev_cam_world;
        float fx = -100.0f * r[2] + r[3], fy = -100.0f * r[6] + r[7], fw = -100.0f * r[14] + r[15];
        float dx = cw[0] - pw[0], dy = cw[1] - pw[1], dz = cw[2] - pw[2];
        memcpy(S.reproj, r, sizeof S.reproj);
        S.reproj_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        S.reproj_near = fw > 0.05f && fabsf(fx) < 0.5f * fw && fabsf(fy) < 0.5f * fw &&
                        dx * dx + dy * dy + dz * dz < 16.0f;
    }
    return vk_scene_any_fx_active();   // asked for by the motion blur alone: the camera is kept, no job is due
}

VkImageView vk_scene_normal_view(const VkExecTarget *n, const VkExecTarget *scene) {
    if (!n->img || n->format != VK_FORMAT_R8G8B8A8_UNORM || n->width != scene->width || n->height != scene->height ||
        n->samples != 1 || n->layers != 1 || n->is3d || n->blocks || !(n->img->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        return VK_NULL_HANDLE;
    return vk_exec_target_view(n->img, n->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, n->level,
                               n->base_layer, 1, 0);
}

static void hiz_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                        uint32_t mip, uint32_t count, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                        VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = new_l,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, count, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static void build_hiz(VkExec *ex, const VkExecTarget *depth) {
    VkCtx *c = vk_ctx();
    if (!S.tried) init_hiz(c);
    if (!S.ok || !depth->img || !ensure_hiz(c, depth->width, depth->height)) return;
    VkImageView src0 = vk_exec_target_view(depth->img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                           VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!src0) return;
    VkCommandBuffer cb = ex->cb;
    VkProfSpan p_hiz = vk_prof_begin(cb, PROF_SCENE_HIZ);
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    hiz_barrier(cb, S.hiz_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, S.hiz_levels,
                ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.hiz_pipe);
    uint32_t sw = depth->width, sh = depth->height;
    for (uint32_t lv = 0; lv < S.hiz_levels; lv++) {
        uint32_t dw = sw > 1 ? sw / 2 : 1, dh = sh > 1 ? sh / 2 : 1;
        VkDescriptorImageInfo si = {S.sampler, lv == 0 ? src0 : S.hiz_mip[lv - 1], VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo di = {VK_NULL_HANDLE, S.hiz_mip[lv], VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[2] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &di}};
        rec_push(S.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 2, w);
        int32_t pc[4] = {(int32_t)sw, (int32_t)sh, (int32_t)dw, (int32_t)dh};
        vkCmdPushConstants(cb, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cb, (dw + 7) / 8, (dh + 7) / 8, 1);
        hiz_barrier(cb, S.hiz_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, lv, 1,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        sw = dw, sh = dh;
    }
    vk_prof_end(cb, &p_hiz, S.hiz_levels);
    ex->recorded += (int)(S.hiz_levels * 4 + 2);
}

// The scene-stage effects, recorded in this order after the lighting composite on the linear HDR scene colour, before
// the game's transparents and tonemap. Each exec returns at once when its setting is off. hiz: it reads the Hi-Z depth
// pyramid, built once before the first of them that is on.
static const struct {
    const char *name;
    void (*exec)(VkExec *ex, const VkExecJob *j);
    int (*wanted)(void);
    uint8_t hiz;
} stages[] = {
    {"MSAA edge resolve", vk_msaa_lit_edge_exec, vk_msaa_wanted, 0},   // deferred silhouette coverage resolve
    {"hardware ray tracing", vk_hwrt_exec, vk_hwrt_wanted, 0},         // sun shadows and RTAO
    {"ambient occlusion", vk_gtao_exec, vk_gtao_wanted, 1},            // XeGTAO
    {"screen-space reflections", vk_ssrt_exec, vk_ssrt_wanted, 1},     // Hi-Z SSR and SSGI
    {"depth of field", vk_dof_exec, vk_dof_wanted, 0},                 // photo-mode bokeh
};

static int vk_scene_any_fx_active(void) {
    for (size_t i = 0; i < sizeof stages / sizeof stages[0]; i++)
        if (stages[i].wanted()) return 1;
    return 0;
}

void vk_scene_exec(VkExec *ex, const VkExecJob *j) {
    if (j && j->kind == VK_JOB_SCENE_LATE) {
        vk_exec_barrier(ex);
        vk_beams_exec(ex, j);   // first: light in the air, which the shafts and the blur then work on
        vk_shafts_exec(ex, j);
        vk_mblur_exec(ex, j);   // after the shafts: their light is blurred with the rest
        vk_exec_draw_new_cb(ex);
        return;
    }
    if (!j || j->kind != VK_JOB_SCENE_FX) return;
    vk_exec_barrier(ex);
    int need_hiz = 0;
    for (size_t i = 0; i < sizeof stages / sizeof stages[0]; i++) need_hiz |= stages[i].hiz && stages[i].wanted();
    if (need_hiz) build_hiz(ex, &j->depth);
    for (size_t i = 0; i < sizeof stages / sizeof stages[0]; i++) stages[i].exec(ex, j);
    vk_exec_draw_new_cb(ex);
}

// ---- Phase 1.0 Audit (read-only diagnostics for Colour Grading Plan C)

enum { SPV_OP_NAME = 5, SPV_OP_TYPE_FLOAT = 22, SPV_OP_CONSTANT = 43 };
static int spv_name_is(const uint32_t *a, uint32_t len, const char *s) {
    size_t n = strlen(s);
    return (len - 2) * 4 >= n + 1 && !memcmp(a + 1, s, n + 1);
}

void vk_scene_audit_shader(const uint32_t *w, uint64_t n, int *is_tonemap_out) {
    if (is_tonemap_out) *is_tonemap_out = 0;
    if (!w || n < 5) return;
    static const float want[4] = {0.298900008f, -1.44269502f, 0.666666687f, 10000.0f};
    static const char *const names[5] = {"support_buffer", "fp_t_tcb_8", "fp_t_tcb_A", "fp_c1", "fp_c3"};
    uint32_t f32 = 0, c_found = 0, n_found = 0;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return;
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_TYPE_FLOAT && len == 3 && a[1] == 32) f32 = a[0];
        else if (op == SPV_OP_CONSTANT && len == 4 && f32 && a[0] == f32) {
            float f;
            memcpy(&f, &a[2], 4);
            for (int k = 0; k < 4; k++) if (f == want[k]) c_found |= 1u << k;
        } else if (op == SPV_OP_NAME && len >= 3) {
            for (int k = 0; k < 5; k++) if (spv_name_is(a, len, names[k])) n_found |= 1u << k;
        }
        i += len;
    }
    if (c_found == 15 && n_found == 31) {
        if (is_tonemap_out) *is_tonemap_out = 1;
        static volatile int32_t tm_matches;
        int32_t cnt = plat_inc32(&tm_matches);
        if (cnt <= 4) rt_log("vk_scene: audit tonemap shader matched in SDR/HDR (#%d)", cnt);
    }
}

void vk_scene_audit_tonemap_draw(const VkExec *ex, const GfxShader *fs) {
    if (!fs || S.logged_tm_draw || !gfx_shader_is_tonemap(fs)) return;
    S.logged_tm_draw = 1;
    const VkExecTarget *t = &ex->color[0];
    rt_log("vk_scene: audit tonemap draw -> target %ux%u fmt=%d nvn_fmt=%#x ncolor=%u depth_fmt=%d",
           t->width, t->height, (int)t->format, (unsigned)t->nvn_format, ex->pass_ncolor, (int)ex->depth.format);
}

void vk_scene_audit_swapchain_formats(const VkSurfaceFormatKHR *fmts, uint32_t n) {
    static int logged;
    if (logged) return;
    logged = 1;
    int has_10bit_sdr = 0, has_hdr10 = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (fmts[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 &&
            fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) has_10bit_sdr = 1;
        if (fmts[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 &&
            fmts[i].colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) has_hdr10 = 1;
    }
    rt_log("vk_scene: audit swapchain surface (%u formats): 10bit_sdr(A2B10G10R10+SRGB)=%d hdr10=%d",
           n, has_10bit_sdr, has_hdr10);
}

void vk_scene_release(void) {
    vk_prof_release();
    vk_msaa_release();
    vk_hwrt_release();
    vk_ssrt_release();
    vk_gtao_release();
    vk_shafts_release();
    vk_mblur_release();
    vk_beams_release();
    vk_dof_release();
    VkCtx *c = vk_ctx();
    if (!c || !S.tried) return;
    free_hiz(c);
    if (S.hiz_pipe) vkDestroyPipeline(c->device, S.hiz_pipe, NULL);
    if (S.sampler) vkDestroySampler(c->device, S.sampler, NULL);
    if (S.layout) vkDestroyPipelineLayout(c->device, S.layout, NULL);
    if (S.dsl) vkDestroyDescriptorSetLayout(c->device, S.dsl, NULL);
    memset(&S, 0, sizeof S);
}
