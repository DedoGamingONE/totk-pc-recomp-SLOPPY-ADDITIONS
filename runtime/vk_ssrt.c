// Tier 1 Screen-Space Ray Tracing: Pre-HUD HDR Hi-Z SSR + SSGI + Edge-Aware A-Trous Denoiser (Milestone 5).
// Runs in VK_JOB_SCENE_FX right after XeGTAO and before Photo-Mode Bokeh DoF, in full linear HDR space.
#include "vk_ssrt.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "ssrt_apply_spv.h"
#include "ssrt_denoise_spv.h"
#include "ssrt_ssgi_spv.h"
#include "ssrt_ssr_spv.h"
#include "ssrt_ssr_temporal_spv.h"
#include "ssrt_temporal_spv.h"
#include "nvn_api.h"
#include "vk_exec.h"
#include "vk_matlayer.h"
#include "vk_scene.h"

typedef struct {
    int ssr_q;         // 0=off, 1=low, 2=medium, 3=high
    float ssr_str;     // 0..1.0
    int ssgi_q;        // 0=off, 1=low, 2=medium, 3=high
    float ssgi_bounce; // 0..2.0
    int debug;         // 0=composite, 1=SSR, 2=SSGI, 3=both
} SsrtSnap;

static struct {
    unsigned seen;
    int cur;
    SsrtSnap snap[2];
    PlatMutex lock;
} P = {.seen = ~0u, .lock = PLAT_MUTEX_INIT};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static int parse_q(const char *q) {
    if (!strcmp(q, "high")) return 3;
    if (!strcmp(q, "medium")) return 2;
    if (!strcmp(q, "low")) return 1;
    return 0;
}

static SsrtSnap read_snap(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            SsrtSnap *s = &P.snap[!P.cur];
            s->ssr_q = parse_q(cfg_value("TOTK_SSR_QUALITY"));
            s->ssr_str = clampf((float)cfg_double("TOTK_SSR_STRENGTH"), 0.0f, 100.0f) / 100.0f;
            s->ssgi_q = parse_q(cfg_value("TOTK_SSGI_QUALITY"));
            s->ssgi_bounce = clampf((float)cfg_double("TOTK_SSGI_BOUNCE"), 0.0f, 200.0f) / 100.0f;
            int dbg = (int)cfg_double("TOTK_SSRT_DEBUG");
            s->debug = dbg < 0 ? 0 : dbg > 4 ? 4 : dbg;
            __atomic_store_n(&P.cur, !P.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return P.snap[__atomic_load_n(&P.cur, __ATOMIC_ACQUIRE)];
}

int vk_ssrt_wanted(void) {
    SsrtSnap s = read_snap();
    return (s.ssr_q > 0 && (s.ssr_str > 0.0f || s.debug)) ||
           (s.ssgi_q > 0 && (s.ssgi_bounce > 0.0f || s.debug));
}

static struct {
    PlatMutex lock;
    int tried, ok, logged, logged_env;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl_trace, dsl_den, dsl_apply;
    VkPipelineLayout l_trace, l_den, l_apply;
    VkPipeline p_ssr, p_ssgi, p_temporal, p_stemp, p_den, p_apply;
    VkSampler lin_samp, near_samp;

    // Persistent images: full-res HDR scene copy (B10G11R11) + half-res SSR/SSGI/ping-pong (RGBA16F)
    VkImage sc_copy, ssr_a, ssr_b, gi_a, gi_b;
    VmaAllocation sc_alloc, ssr_a_alloc, ssr_b_alloc, gi_a_alloc, gi_b_alloc;
    VkImageView sc_view, ssr_a_view, ssr_b_view, gi_a_view, gi_b_view;
    // SSGI's history (ssrt_temporal.comp): the pass reads gi_h[hist] and writes the other one. hist_frame: the frame
    // (gfx_counters.frames) gi_h[hist] was written in, 0: no history (new images, or the pass has not run yet).
    VkImage gi_h[2];
    VmaAllocation gi_h_alloc[2];
    VkImageView gi_h_view[2];
    int hist;
    uint64_t hist_frame;
    // SSR's history (ssrt_ssr_temporal.comp), kept the same way, and the ray lengths of this frame's trace
    VkImage ssr_h[2], ssr_len;
    VmaAllocation ssr_h_alloc[2], ssr_len_alloc;
    VkImageView ssr_h_view[2], ssr_len_view;
    int shist;
    uint64_t shist_frame;
    // A black 1x1 cube for the SSR trace's environment binding in a frame without the game's cube
    VkImage env_none;
    VmaAllocation env_none_alloc;
    VkImageView env_none_view;
    int env_none_ready;                // cleared and in its layout
    uint32_t fw, fh, hw, hh;
    uint32_t frame;
} R = {.lock = PLAT_MUTEX_INIT};

static void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                        VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = new_l,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

static int make_pipe(VkCtx *c, VkPipelineLayout layout, const uint32_t *code, size_t bytes, VkPipeline *out) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) return 0;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, out);
    vkDestroyShaderModule(c->device, m, NULL);
    return r == VK_SUCCESS;
}

static int init_ssrt(VkCtx *c) {
    R.tried = 1;
    R.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    // The trace layout: SSR, SSGI and their temporal passes. Binding 4 is the G-buffer normal for SSGI, the G-buffer
    // object classes for SSR and the ray lengths for SSR's temporal pass; 5 (the ray lengths as the trace writes them)
    // and 6 (the environment cube) are SSR's alone.
    VkDescriptorSetLayoutBinding bt[7] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 4, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 5, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 6, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutBinding bd[3] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutBinding ba[8] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 4, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 5, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 6, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 7, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo dt = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 7, .pBindings = bt};
    VkDescriptorSetLayoutCreateInfo dd = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 3, .pBindings = bd};
    VkDescriptorSetLayoutCreateInfo da = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 8, .pBindings = ba};

    VkPushConstantRange pr48 = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 112};  // the temporal passes: two vec4, a 4x4 and the
                                                                       // depth vec4; the SSR trace: three vec4 and the
                                                                       // view's three rows
    VkPushConstantRange pr32 = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};   // two vec4 and the depth vec4
    VkPipelineLayoutCreateInfo lt = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &R.dsl_trace, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr48};
    VkPipelineLayoutCreateInfo ld = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &R.dsl_den, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr32};
    VkPipelineLayoutCreateInfo la = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &R.dsl_apply, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr32};

    VkSamplerCreateInfo ns = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 8.0f};
    VkSamplerCreateInfo ls = ns;
    ls.magFilter = VK_FILTER_LINEAR;
    ls.minFilter = VK_FILTER_LINEAR;
    ls.maxLod = 0.0f;

    if (!R.push || vkCreateDescriptorSetLayout(c->device, &dt, NULL, &R.dsl_trace) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &dd, NULL, &R.dsl_den) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &da, NULL, &R.dsl_apply) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &lt, NULL, &R.l_trace) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &ld, NULL, &R.l_den) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &la, NULL, &R.l_apply) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ns, NULL, &R.near_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ls, NULL, &R.lin_samp) != VK_SUCCESS ||
        !make_pipe(c, R.l_trace, ssrt_ssr_spv, sizeof ssrt_ssr_spv, &R.p_ssr) ||
        !make_pipe(c, R.l_trace, ssrt_ssgi_spv, sizeof ssrt_ssgi_spv, &R.p_ssgi) ||
        !make_pipe(c, R.l_trace, ssrt_temporal_spv, sizeof ssrt_temporal_spv, &R.p_temporal) ||
        !make_pipe(c, R.l_trace, ssrt_ssr_temporal_spv, sizeof ssrt_ssr_temporal_spv, &R.p_stemp) ||
        !make_pipe(c, R.l_den, ssrt_denoise_spv, sizeof ssrt_denoise_spv, &R.p_den) ||
        !make_pipe(c, R.l_apply, ssrt_apply_spv, sizeof ssrt_apply_spv, &R.p_apply)) {
        rt_log("vk_ssrt: init failed");
        return 0;
    }
    return R.ok = 1;
}

// The images of the scene's size, in one list for free_imgs and ensure_imgs
#define SSRT_IMGS 10
static void img_list(VkImage **is, VmaAllocation **as, VkImageView **vs) {
    VkImage *i[SSRT_IMGS] = {&R.sc_copy, &R.ssr_a, &R.ssr_b, &R.gi_a, &R.gi_b, &R.gi_h[0], &R.gi_h[1], &R.ssr_h[0],
                             &R.ssr_h[1], &R.ssr_len};
    VmaAllocation *a[SSRT_IMGS] = {&R.sc_alloc, &R.ssr_a_alloc, &R.ssr_b_alloc, &R.gi_a_alloc, &R.gi_b_alloc,
                                   &R.gi_h_alloc[0], &R.gi_h_alloc[1], &R.ssr_h_alloc[0], &R.ssr_h_alloc[1],
                                   &R.ssr_len_alloc};
    VkImageView *v[SSRT_IMGS] = {&R.sc_view, &R.ssr_a_view, &R.ssr_b_view, &R.gi_a_view, &R.gi_b_view, &R.gi_h_view[0],
                                 &R.gi_h_view[1], &R.ssr_h_view[0], &R.ssr_h_view[1], &R.ssr_len_view};
    memcpy(is, i, sizeof i), memcpy(as, a, sizeof a), memcpy(vs, v, sizeof v);
}

static void free_imgs(VkCtx *c) {
    VkImage *is[SSRT_IMGS];
    VmaAllocation *as[SSRT_IMGS];
    VkImageView *vs[SSRT_IMGS];
    img_list(is, as, vs);
    R.hist_frame = R.shist_frame = 0;
    for (int i = 0; i < SSRT_IMGS; i++) {
        if (*vs[i]) vkDestroyImageView(c->device, *vs[i], NULL), *vs[i] = VK_NULL_HANDLE;
        if (*is[i]) vmaDestroyImage(c->vma, *is[i], *as[i]), *is[i] = VK_NULL_HANDLE;
    }
    R.fw = R.fh = R.hw = R.hh = 0;
}

// The images at the scene's old size. A submitted command buffer may still read them, so they go once the GPU is past it
// (vk_memory.c vk_defer_image). The dynamic resolution changes the size in play; waiting for the GPU there is a hitch.
static void defer_imgs(void) {
    VkImage *is[SSRT_IMGS];
    VmaAllocation *as[SSRT_IMGS];
    VkImageView *vs[SSRT_IMGS];
    img_list(is, as, vs);
    R.hist_frame = R.shist_frame = 0;
    for (int i = 0; i < SSRT_IMGS; i++) {
        vk_defer_view(*vs[i]), *vs[i] = VK_NULL_HANDLE;
        vk_defer_image(*is[i], *as[i]), *is[i] = VK_NULL_HANDLE;
    }
    R.fw = R.fh = R.hw = R.hh = 0;
}

static int make_img2d(VkCtx *c, uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage,
                      VkImage *img, VmaAllocation *alloc, VkImageView *view) {
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = fmt, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, img, alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    return vkCreateImageView(c->device, &vi, NULL, view) == VK_SUCCESS;
}

static int make_env_none(VkCtx *c) {
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
                            .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {1, 1, 1},
                            .mipLevels = 1, .arrayLayers = 6, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &R.env_none, &R.env_none_alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = R.env_none,
                                .viewType = VK_IMAGE_VIEW_TYPE_CUBE, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6}};
    R.env_none_ready = 0;
    if (vkCreateImageView(c->device, &vi, NULL, &R.env_none_view) == VK_SUCCESS) return 1;
    vmaDestroyImage(c->vma, R.env_none, R.env_none_alloc), R.env_none = VK_NULL_HANDLE;
    return 0;
}

static int ensure_imgs(VkCtx *c, uint32_t fw, uint32_t fh) {
    if (R.sc_copy && R.fw == fw && R.fh == fh) return 1;
    defer_imgs();
    uint32_t hw = fw > 1 ? fw / 2 : 1, hh = fh > 1 ? fh / 2 : 1;
    VkImageUsageFlags u_half = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!make_img2d(c, fw, fh, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                    &R.sc_copy, &R.sc_alloc, &R.sc_view) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.ssr_a, &R.ssr_a_alloc, &R.ssr_a_view) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.ssr_b, &R.ssr_b_alloc, &R.ssr_b_view) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.gi_a, &R.gi_a_alloc, &R.gi_a_view) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.gi_b, &R.gi_b_alloc, &R.gi_b_view) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.gi_h[0], &R.gi_h_alloc[0], &R.gi_h_view[0]) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.gi_h[1], &R.gi_h_alloc[1], &R.gi_h_view[1]) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.ssr_h[0], &R.ssr_h_alloc[0], &R.ssr_h_view[0]) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, u_half, &R.ssr_h[1], &R.ssr_h_alloc[1], &R.ssr_h_view[1]) ||
        !make_img2d(c, hw, hh, VK_FORMAT_R16_SFLOAT, u_half, &R.ssr_len, &R.ssr_len_alloc, &R.ssr_len_view) ||
        (!R.env_none && !make_env_none(c))) {
        free_imgs(c);
        return 0;
    }
    VkImage *is[SSRT_IMGS];
    VmaAllocation *as[SSRT_IMGS];
    VkImageView *vs[SSRT_IMGS];
    img_list(is, as, vs);
    VkCommandBuffer cb = vk_upload_begin();
    for (int i = 0; i < SSRT_IMGS; i++)
        img_barrier(cb, *is[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    if (!R.env_none_ready) {   // once: the cube stays when the scene's size changes
        VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6};
        VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                   .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                                   .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                   .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                   .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                   .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                   .image = R.env_none, .subresourceRange = all};
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
        vkCmdPipelineBarrier2(cb, &di);
        VkClearColorValue black = {{0, 0, 0, 0}};
        vkCmdClearColorImage(cb, R.env_none, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &all);
        R.env_none_ready = 1;
    }
    vk_upload_end();
    R.fw = fw, R.fh = fh, R.hw = hw, R.hh = hh;
    return 1;
}

static void run_atrous(VkCommandBuffer cb, VkImage src_img, VkImageView src_v,
                       VkImage dst_img, VkImageView dst_v, VkImageView depth_v,
                       float step_sz, float zfar, float znear, float is_ssr) {
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    img_barrier(cb, src_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, dst_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    float pc[12] = {(float)R.hw, (float)R.hh, (float)R.fw, (float)R.fh, step_sz, zfar, is_ssr > 0.5f ? 0.025f : 0.04f, is_ssr,
                    znear};
    VkDescriptorImageInfo d0 = {R.near_samp, src_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo d1 = {R.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo d2 = {VK_NULL_HANDLE, dst_v, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[3] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d1},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &d2},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.p_den);
    rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.l_den, 0, 3, w);
    vkCmdPushConstants(cb, R.l_den, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (R.hw + 7) / 8, (R.hh + 7) / 8, 1);
}

void vk_ssrt_exec(VkExec *ex, const VkExecJob *j) {
    if (!ex || !j || !vk_ssrt_wanted()) return;
    if (!j->scene.img || !j->depth.img || !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT)) return;
    float px = j->pc[0], py = j->pc[1], zfar = j->pc[2];
    if (!(px > 0.0f) || !(py > 0.0f) || !(zfar > 1.0f)) return;
    float znear = vk_depth_near(j->fr.znear);

    VkCtx *c = vk_ctx();
    plat_mutex_lock(&R.lock);
    if (!R.tried) init_ssrt(c);
    if (!R.ok || !ensure_imgs(c, j->scene.width, j->scene.height)) {
        plat_mutex_unlock(&R.lock);
        return;
    }

    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView alb_v = j->albedo.img ? vk_exec_target_view(j->albedo.img, j->albedo.format, VK_IMAGE_VIEW_TYPE_2D,
                                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0)
                                      : VK_NULL_HANDLE;
    VkImageView hiz_v = vk_scene_hiz_view(NULL, NULL, NULL);
    if (!depth_v || !scene_v) { plat_mutex_unlock(&R.lock); return; }

    SsrtSnap s = read_snap();
    int do_ssr = s.ssr_q > 0 && (s.ssr_str > 0.0f || s.debug == 1 || s.debug == 3 || s.debug == 4);
    int do_gi  = s.ssgi_q > 0 && (s.ssgi_bounce > 0.0f || s.debug == 2 || s.debug == 3);
    // Only sample a matching, resolved G-buffer. Without material data leave the game's reflections alone; SSGI then
    // takes its normals from the depth.
    VkImageView normal_v = vk_scene_normal_view(&j->normal, &j->scene);
    if (!normal_v) do_ssr = 0;
    if (!do_ssr && !do_gi) { plat_mutex_unlock(&R.lock); return; }

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    uint32_t hgx = (R.hw + 7) / 8, hgy = (R.hh + 7) / 8;
    uint32_t fgx = (R.fw + 7) / 8, fgy = (R.fh + 7) / 8;

    // 1. Copy current lit HDR scene -> R.sc_copy so rays sample clean radiance
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, XF, VK_ACCESS_2_TRANSFER_READ_BIT);
    img_barrier(cb, R.sc_copy, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy cp = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .extent = {R.fw, R.fh, 1}};
    vkCmdCopyImage(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, R.sc_copy, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    img_barrier(cb, R.sc_copy, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    uint32_t fr = R.frame++;

    // 2. Pass 1: Hi-Z SSR -> ssr_a, the temporal pass into the history, then 2x A-Trous denoise (history -> ssr_b
    //    -> ssr_a)
    if (do_ssr) {
        VkProfSpan p_ssr = vk_prof_begin(cb, PROF_SSRT_SSR);
        static const float ssr_steps[4] = {0, 24.0f, 40.0f, 64.0f};
        img_barrier(cb, R.ssr_a, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        // The game's environment cube, where a ray that finds nothing on screen ends (ssrt_ssr.comp). Sampled as the
        // game samples it: a cube view of level 0 in the ray's world direction.
        // Only with the G-buffer's object classes at the scene's size, which tell the trace where water is: water
        // takes no cube.
        const VkTexImage *env = j->sky_cube.img;
        // (vk_scene_normal_view's conditions are those of any RGBA8 G-buffer slot)
        VkImageView env_v = VK_NULL_HANDLE, class_v = vk_scene_normal_view(&j->obj_id, &j->scene);
        if (class_v && env && env->view_type == VK_IMAGE_VIEW_TYPE_CUBE && env->layers == 6 && env->samples == 1 &&
            (env->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
            env_v = vk_exec_target_view(env, env->format, VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 6, 0);
        if (env_v && !R.logged_env) {
            R.logged_env = 1;
            rt_log("vk_ssrt: reflections end in the game's environment cube");
        }
        float pc[24] = {px, py, zfar, s.ssr_str,
                        (float)R.hw, (float)R.hh, 1.0f / (float)R.hw, 1.0f / (float)R.hh,
                        ssr_steps[s.ssr_q], (float)R.fw, (float)R.fh, (float)(fr & 63),
                        j->view[0], j->view[1], j->view[2], env_v ? 1.0f : 0.0f,
                        j->view[4], j->view[5], j->view[6], s.debug == 4 && env_v ? 1.0f : 0.0f,
                        j->view[8], j->view[9], j->view[10], znear};
        VkDescriptorImageInfo d0 = {R.lin_samp, R.sc_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d1 = {R.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d2 = {R.near_samp, hiz_v ? hiz_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d3 = {VK_NULL_HANDLE, R.ssr_a_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d4 = {R.near_samp, class_v ? class_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};   // not read without a cube
        VkDescriptorImageInfo d5 = {VK_NULL_HANDLE, R.ssr_len_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d6 = {R.lin_samp, env_v ? env_v : R.env_none_view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[7] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d0},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d1},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d2},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &d3},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d4},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &d5},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 6, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d6},
        };
        img_barrier(cb, R.ssr_len, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.p_ssr);
        rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.l_trace, 0, 7, w);
        vkCmdPushConstants(cb, R.l_trace, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cb, hgx, hgy, 1);
        vk_prof_end(cb, &p_ssr, 1);

        // The temporal pass: ssr_a and the history ssr_h[shist] into ssr_h[!shist], which the spatial filter then
        // reads. A history older than the previous frame is not used, as for SSGI below.
        VkProfSpan p_sd = vk_prof_begin(cb, PROF_SSRT_DENOISE);
        uint64_t now = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1;
        int hist_ok = j->reproj_ok && R.shist_frame && now - R.shist_frame <= 2;
        int dst = !R.shist;
        img_barrier(cb, R.ssr_a, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_barrier(cb, R.ssr_len, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_barrier(cb, R.ssr_h[R.shist], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_barrier(cb, R.ssr_h[dst], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        float pt[28] = {px, py, zfar, hist_ok ? 1.0f : 0.0f, (float)R.hw, (float)R.hh, (float)R.fw, (float)R.fh};
        memcpy(pt + 8, j->reproj, 16 * sizeof(float));
        pt[24] = znear;
        VkDescriptorImageInfo t0 = {R.near_samp, R.ssr_a_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo t2 = {R.lin_samp, R.ssr_h_view[R.shist], VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo t3 = {VK_NULL_HANDLE, R.ssr_h_view[dst], VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo t4 = {R.near_samp, R.ssr_len_view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wt[5] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &t0},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d1},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &t2},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &t3},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &t4},
        };
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.p_stemp);
        rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.l_trace, 0, 5, wt);
        vkCmdPushConstants(cb, R.l_trace, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pt, pt);
        vkCmdDispatch(cb, hgx, hgy, 1);
        R.shist = dst, R.shist_frame = now;

        run_atrous(cb, R.ssr_h[dst], R.ssr_h_view[dst], R.ssr_b, R.ssr_b_view, depth_v, 1.0f, zfar, znear, 1.0f);
        run_atrous(cb, R.ssr_b, R.ssr_b_view, R.ssr_a, R.ssr_a_view, depth_v, 2.0f, zfar, znear, 1.0f);
        vk_prof_end(cb, &p_sd, 3);
        img_barrier(cb, R.ssr_a, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    // 3. Pass 2: SSGI -> gi_a, the temporal pass into the history, then 3x A-Trous denoise (history -> gi_b -> gi_a
    //    -> gi_b)
    VkImageView gi_final_v = R.gi_a_view;
    if (do_gi) {
        VkProfSpan p_gi = vk_prof_begin(cb, PROF_SSRT_SSGI);
        static const float gi_rays[4]  = {0, 2.0f, 4.0f, 6.0f};
        static const float gi_steps[4] = {0, 10.0f, 14.0f, 18.0f};
        img_barrier(cb, R.gi_a, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        float pc[16] = {px, py, zfar, s.ssgi_bounce,
                        (float)R.hw, (float)R.hh, 1.0f / (float)R.hw, 1.0f / (float)R.hh,
                        gi_rays[s.ssgi_q], gi_steps[s.ssgi_q], (float)R.fw, (float)R.fh,
                        (float)(fr & 63), normal_v ? 1.0f : 0.0f, znear, 0};
        VkDescriptorImageInfo d0 = {R.lin_samp, R.sc_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d1 = {R.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d2 = {R.near_samp, hiz_v ? hiz_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d3 = {VK_NULL_HANDLE, R.gi_a_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo d4 = {R.near_samp, normal_v ? normal_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};   // not read without one
        VkWriteDescriptorSet w[5] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d0},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d1},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d2},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &d3},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d4},
        };
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.p_ssgi);
        rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.l_trace, 0, 5, w);
        vkCmdPushConstants(cb, R.l_trace, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cb, hgx, hgy, 1);
        vk_prof_end(cb, &p_gi, 1);

        // The temporal pass: gi_a and the history gi_h[hist] into gi_h[!hist], which the spatial filter then reads. A
        // history older than the previous frame is not used: the effect was off, or a menu was open, in between.
        VkProfSpan p_gd = vk_prof_begin(cb, PROF_SSRT_DENOISE);
        uint64_t now = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1;
        int hist_ok = j->reproj_ok && R.hist_frame && now - R.hist_frame <= 2;
        int dst = !R.hist;
        img_barrier(cb, R.gi_a, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_barrier(cb, R.gi_h[R.hist], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_barrier(cb, R.gi_h[dst], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        float pt[28] = {px, py, zfar, hist_ok ? 1.0f : 0.0f, (float)R.hw, (float)R.hh, (float)R.fw, (float)R.fh};
        memcpy(pt + 8, j->reproj, 16 * sizeof(float));
        pt[24] = znear;
        VkDescriptorImageInfo t0 = {R.near_samp, R.gi_a_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo t2 = {R.lin_samp, R.gi_h_view[R.hist], VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo t3 = {VK_NULL_HANDLE, R.gi_h_view[dst], VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wt[4] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &t0},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d1},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &t2},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &t3},
        };
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.p_temporal);
        rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.l_trace, 0, 4, wt);
        vkCmdPushConstants(cb, R.l_trace, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pt, pt);
        vkCmdDispatch(cb, hgx, hgy, 1);
        R.hist = dst, R.hist_frame = now;

        run_atrous(cb, R.gi_h[dst], R.gi_h_view[dst], R.gi_b, R.gi_b_view, depth_v, 1.0f, zfar, znear, 0.0f);
        run_atrous(cb, R.gi_b, R.gi_b_view, R.gi_a, R.gi_a_view, depth_v, 2.0f, zfar, znear, 0.0f);
        run_atrous(cb, R.gi_a, R.gi_a_view, R.gi_b, R.gi_b_view, depth_v, 4.0f, zfar, znear, 0.0f);
        vk_prof_end(cb, &p_gd, 4);
        img_barrier(cb, R.gi_b, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        gi_final_v = R.gi_b_view;
    }

    // 4. Pass 4: Full-res joint-bilateral upsample & energy-conserving HDR composite onto j->scene
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkProfSpan p_ap = vk_prof_begin(cb, PROF_SSRT_APPLY);
    float pc_a[12] = {(float)R.fw, (float)R.fh, (float)R.hw, (float)R.hh,
                      do_ssr ? 1.0f : 0.0f, do_gi ? s.ssgi_bounce : 0.0f, zfar, (float)s.debug, znear};
    VkDescriptorImageInfo a0 = {R.near_samp, R.ssr_a_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo a1 = {R.near_samp, gi_final_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo a2 = {R.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo a3 = {R.near_samp, alb_v ? alb_v : R.sc_view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo a4 = {VK_NULL_HANDLE, scene_v, VK_IMAGE_LAYOUT_GENERAL};
    // Keep the descriptor valid for SSGI-only dispatches, which skip the material fetch.
    VkDescriptorImageInfo a5 = {R.near_samp, normal_v ? normal_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
    // The object classes, for the character test on the smoothness (ssrt_apply.comp main); without them the depth
    // view, whose green reads 0: no pixel counts as a character
    VkImageView cls_v = vk_scene_normal_view(&j->obj_id, &j->scene);
    VkDescriptorImageInfo a6 = {R.near_samp, cls_v ? cls_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkImageView lut_v = VK_NULL_HANDLE;
    vk_matlayer_lut_view(&lut_v);
    VkDescriptorImageInfo a7 = {R.near_samp, lut_v ? lut_v : depth_v, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wa[8] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a1},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a2},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a3},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &a4},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a5},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 6, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a6},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 7, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &a7},
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.p_apply);
    rec_push(R.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.l_apply, 0, 8, wa);
    vkCmdPushConstants(cb, R.l_apply, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc_a, pc_a);
    vkCmdDispatch(cb, fgx, fgy, 1);
    vk_prof_end(cb, &p_ap, 1);

    vk_texture_storage_written(j->scene.img);
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    ex->recorded += 40;
    if (!R.logged) {
        R.logged = 1;
        static const char *const qn[4] = {"off", "low", "medium", "high"};
        rt_log("vk_ssrt: Tier 1 Screen-Space RT active (%ux%u half-res trace %ux%u: SSR=%s %.0f%%, SSGI=%s %.0f%%%s)",
               R.fw, R.fh, R.hw, R.hh, qn[s.ssr_q], s.ssr_str * 100.0f, qn[s.ssgi_q], s.ssgi_bounce * 100.0f,
               s.debug ? ", DEBUG" : "");
    }
    plat_mutex_unlock(&R.lock);
}

void vk_ssrt_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !R.tried) return;
    plat_mutex_lock(&R.lock);
    free_imgs(c);
    if (R.env_none_view) vkDestroyImageView(c->device, R.env_none_view, NULL), R.env_none_view = VK_NULL_HANDLE;
    if (R.env_none) vmaDestroyImage(c->vma, R.env_none, R.env_none_alloc), R.env_none = VK_NULL_HANDLE;
    if (R.p_ssr) vkDestroyPipeline(c->device, R.p_ssr, NULL), R.p_ssr = VK_NULL_HANDLE;
    if (R.p_ssgi) vkDestroyPipeline(c->device, R.p_ssgi, NULL), R.p_ssgi = VK_NULL_HANDLE;
    if (R.p_temporal) vkDestroyPipeline(c->device, R.p_temporal, NULL), R.p_temporal = VK_NULL_HANDLE;
    if (R.p_stemp) vkDestroyPipeline(c->device, R.p_stemp, NULL), R.p_stemp = VK_NULL_HANDLE;
    if (R.p_den) vkDestroyPipeline(c->device, R.p_den, NULL), R.p_den = VK_NULL_HANDLE;
    if (R.p_apply) vkDestroyPipeline(c->device, R.p_apply, NULL), R.p_apply = VK_NULL_HANDLE;
    if (R.lin_samp) vkDestroySampler(c->device, R.lin_samp, NULL), R.lin_samp = VK_NULL_HANDLE;
    if (R.near_samp) vkDestroySampler(c->device, R.near_samp, NULL), R.near_samp = VK_NULL_HANDLE;
    if (R.l_trace) vkDestroyPipelineLayout(c->device, R.l_trace, NULL), R.l_trace = VK_NULL_HANDLE;
    if (R.l_den) vkDestroyPipelineLayout(c->device, R.l_den, NULL), R.l_den = VK_NULL_HANDLE;
    if (R.l_apply) vkDestroyPipelineLayout(c->device, R.l_apply, NULL), R.l_apply = VK_NULL_HANDLE;
    if (R.dsl_trace) vkDestroyDescriptorSetLayout(c->device, R.dsl_trace, NULL), R.dsl_trace = VK_NULL_HANDLE;
    if (R.dsl_den) vkDestroyDescriptorSetLayout(c->device, R.dsl_den, NULL), R.dsl_den = VK_NULL_HANDLE;
    if (R.dsl_apply) vkDestroyDescriptorSetLayout(c->device, R.dsl_apply, NULL), R.dsl_apply = VK_NULL_HANDLE;
    R.tried = R.ok = R.logged = R.logged_env = 0;
    plat_mutex_unlock(&R.lock);
}
