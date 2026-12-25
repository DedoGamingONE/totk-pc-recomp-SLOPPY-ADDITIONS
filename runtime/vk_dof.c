// Photo-Mode HDR Bokeh Depth of Field (Milestone 2).
// Copies the lit HDR scene into a persistent B10G11R11 scratch image, runs shaders/photo_dof.comp across five
// compute passes (half-res CoC-weighted prefilter, two CoC-weighted mip downsamples, deterministic concentric-ring
// bokeh gather, CoC-aware 3x3 tent post-filter, and full-res sharp/bokeh composite), and writes back in-place.
#include "vk_dof.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "menu_cam.h"
#include "photo_dof_spv.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "ui_text.h"
#include "vk_exec.h"
#include "vk_prof.h"

enum { DOF_PASS_PREFILTER = 0, DOF_PASS_DOWNSAMPLE = 1, DOF_PASS_GATHER = 2, DOF_PASS_POST = 3, DOF_PASS_COMPOSITE = 4, DOF_PASS_COUNT = 5 };

typedef struct {
    int mode;         // 0=off, 1=freecam, 2=always
    int style;        // 0=disc, 1=gaussian, 2=hex, 3=anamorphic, 4=ring
    int auto_focus;   // 1=center auto-focus, 0=manual
    int on_link;      // focus on Link while the free camera is on; the centre auto-focus otherwise
    float focus_dist; // metres (0.5..200)
    float aperture;   // f-stop (1.4..16)
    float max_blur;   // pixels at 1080p (4..32)
    float near_blur;  // 0..1
    float bokeh_gain; // 0..1
} DofSnap;

static struct {
    unsigned seen;
    int cur;
    DofSnap snap[2];
    PlatMutex lock;
} P = {.seen = ~0u, .lock = PLAT_MUTEX_INIT};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static DofSnap read_snap(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            DofSnap *s = &P.snap[!P.cur];
            const char *m = cfg_value("TOTK_DOF_ENABLE");
            s->mode = !strcmp(m, "always") ? 2 : !strcmp(m, "freecam") ? 1 : 0;
            const char *st = cfg_value("TOTK_DOF_STYLE");
            s->style = !strcmp(st, "gaussian") ? 1 : !strcmp(st, "hex") ? 2 : !strcmp(st, "anamorphic") ? 3 : !strcmp(st, "ring") ? 4 : 0;
            s->auto_focus = strcmp(cfg_value("TOTK_DOF_FOCUS_MODE"), "manual") != 0;
            s->on_link = !strcmp(cfg_value("TOTK_DOF_FOCUS_MODE"), "link");
            s->focus_dist = clampf((float)cfg_double("TOTK_DOF_FOCUS_DIST"), 0.5f, 200.0f);
            s->aperture = clampf((float)cfg_double("TOTK_DOF_APERTURE"), 1.4f, 16.0f);
            s->max_blur = clampf((float)cfg_double("TOTK_DOF_MAX_BLUR"), 4.0f, 32.0f);
            s->near_blur = clampf((float)cfg_double("TOTK_DOF_NEAR_BLUR"), 0.0f, 100.0f) / 100.0f;
            s->bokeh_gain = clampf((float)cfg_double("TOTK_DOF_BOKEH_GAIN"), 0.0f, 100.0f) / 100.0f;
            __atomic_store_n(&P.cur, !P.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    return P.snap[__atomic_load_n(&P.cur, __ATOMIC_ACQUIRE)];
}

int vk_dof_any_enabled(void) { return read_snap().mode != 0 || menu_cam_blur_set(); }

int vk_dof_wanted(void) {
    float focus;
    if (menu_cam_blur(&focus) > 0.0f) return 1;
    DofSnap s = read_snap();
    if (s.mode == 2) return 1;
    if (s.mode == 1) return freecam_state() != FREECAM_OFF;
    return 0;
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe[DOF_PASS_COUNT];
    VkSampler lin_samp, near_samp;
    VkBuffer focus_buf;            // photo_dof.comp u_focus: slots 0..1 auto-focus, slot 2 centre distance
    VmaAllocation focus_alloc;
    VkBuffer read_buf;             // host-visible copy of focus[2] for vk_dof_center_dist
    VmaAllocation read_alloc;
    void *read_map;
    uint64_t last_ns;              // when the pass last ran: after a pause the focus starts over instead of easing
    int last_auto;
    VkImage tmp_img;
    VmaAllocation tmp_alloc;
    VkImageView tmp_view;
    VkImage prefilter_img;         // half-res RGBA16F, 3 mips: CoC-weighted colour + half-res signed CoC
    VmaAllocation prefilter_alloc;
    VkImageView prefilter_view;    // all 3 mips (for trilinear gather sampling)
    VkImageView prefilter_mip[3];  // single-mip views for prefilter/downsample/postfilter
    VkImage bokeh_img;             // half-res RGBA16F: gathered bokeh colour + fg_alpha
    VmaAllocation bokeh_alloc;
    VkImageView bokeh_view;
    VkImage post_img;              // half-res RGBA16F: tent-filtered bokeh colour + fg_alpha
    VmaAllocation post_alloc;
    VkImageView post_view;
    uint32_t w, h, hw, hh;
    uint32_t frame;
} D = {.lock = PLAT_MUTEX_INIT};

static void img_barrier_mip(VkCommandBuffer cb, VkImage img, uint32_t base_mip, uint32_t mip_count,
                            VkImageLayout old_l, VkImageLayout new_l,
                            VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = new_l,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base_mip, mip_count, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

static void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                        VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    img_barrier_mip(cb, img, 0, 1, old_l, new_l, ss, sa, ds, da);
}

static int init_dof(VkCtx *c) {
    D.tried = 1;
    D.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[6] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 4, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 5, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 6, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 64};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                     .setLayoutCount = 1, .pSetLayouts = &D.dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .maxLod = 2.0f};
    VkSamplerCreateInfo ni = si;
    ni.magFilter = VK_FILTER_NEAREST;
    ni.minFilter = VK_FILTER_NEAREST;
    ni.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ni.maxLod = 0.0f;
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof photo_dof_spv, .pCode = photo_dof_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 3 * sizeof(float),
                             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkBufferCreateInfo rbi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sizeof(float),
                              .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo rbai = {.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
                                    .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST};
    VmaAllocationInfo rai = {0};
    if (!D.push || vmaCreateBuffer(c->vma, &bi, &bai, &D.focus_buf, &D.focus_alloc, NULL) != VK_SUCCESS ||
        vmaCreateBuffer(c->vma, &rbi, &rbai, &D.read_buf, &D.read_alloc, &rai) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &dci, NULL, &D.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &D.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &D.lin_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ni, NULL, &D.near_samp) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("vk_dof: init failed");
        return 0;
    }
    D.read_map = rai.pMappedData;

    int32_t modes[DOF_PASS_COUNT] = {0, 1, 2, 3, 4};
    VkSpecializationMapEntry me = {.constantID = 0, .offset = 0, .size = sizeof(int32_t)};
    VkSpecializationInfo spec[DOF_PASS_COUNT];
    VkComputePipelineCreateInfo ci[DOF_PASS_COUNT];
    for (int i = 0; i < DOF_PASS_COUNT; i++) {
        spec[i] = (VkSpecializationInfo){.mapEntryCount = 1, .pMapEntries = &me, .dataSize = sizeof(int32_t), .pData = &modes[i]};
        ci[i] = (VkComputePipelineCreateInfo){
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                      .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main",
                      .pSpecializationInfo = &spec[i]},
            .layout = D.layout};
    }
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, DOF_PASS_COUNT, ci, NULL, D.pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        for (int i = 0; i < DOF_PASS_COUNT; i++)
            if (D.pipe[i]) vkDestroyPipeline(c->device, D.pipe[i], NULL), D.pipe[i] = VK_NULL_HANDLE;
        rt_log("vk_dof: compute pipelines failed (%d)", (int)r);
        return 0;
    }
    return D.ok = 1;
}

static void free_tmp(VkCtx *c) {
    if (D.post_view) vkDestroyImageView(c->device, D.post_view, NULL), D.post_view = VK_NULL_HANDLE;
    if (D.post_img) vmaDestroyImage(c->vma, D.post_img, D.post_alloc), D.post_img = VK_NULL_HANDLE;
    if (D.bokeh_view) vkDestroyImageView(c->device, D.bokeh_view, NULL), D.bokeh_view = VK_NULL_HANDLE;
    if (D.bokeh_img) vmaDestroyImage(c->vma, D.bokeh_img, D.bokeh_alloc), D.bokeh_img = VK_NULL_HANDLE;
    for (int i = 0; i < 3; i++)
        if (D.prefilter_mip[i]) vkDestroyImageView(c->device, D.prefilter_mip[i], NULL), D.prefilter_mip[i] = VK_NULL_HANDLE;
    if (D.prefilter_view) vkDestroyImageView(c->device, D.prefilter_view, NULL), D.prefilter_view = VK_NULL_HANDLE;
    if (D.prefilter_img) vmaDestroyImage(c->vma, D.prefilter_img, D.prefilter_alloc), D.prefilter_img = VK_NULL_HANDLE;
    if (D.tmp_view) vkDestroyImageView(c->device, D.tmp_view, NULL), D.tmp_view = VK_NULL_HANDLE;
    if (D.tmp_img) vmaDestroyImage(c->vma, D.tmp_img, D.tmp_alloc), D.tmp_img = VK_NULL_HANDLE;
    D.w = D.h = D.hw = D.hh = 0;
}

static int make_rgba16f(VkCtx *c, uint32_t w, uint32_t h, uint32_t mips,
                        VkImage *img, VmaAllocation *alloc, VkImageView *view) {
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {w, h, 1}, .mipLevels = mips, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, img, alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1}};
    return vkCreateImageView(c->device, &vi, NULL, view) == VK_SUCCESS;
}

static int ensure_tmp(VkCtx *c, uint32_t w, uint32_t h) {
    if (w < 8 || h < 8) return 0;
    if (D.tmp_img && D.w == w && D.h == h) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    free_tmp(c);

    uint32_t hw = (w + 1) / 2, hh = (h + 1) / 2;
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_B10G11R11_UFLOAT_PACK32, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &D.tmp_img, &D.tmp_alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = D.tmp_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_B10G11R11_UFLOAT_PACK32,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &D.tmp_view) != VK_SUCCESS ||
        !make_rgba16f(c, hw, hh, 3, &D.prefilter_img, &D.prefilter_alloc, &D.prefilter_view) ||
        !make_rgba16f(c, hw, hh, 1, &D.bokeh_img, &D.bokeh_alloc, &D.bokeh_view) ||
        !make_rgba16f(c, hw, hh, 1, &D.post_img, &D.post_alloc, &D.post_view)) {
        free_tmp(c);
        return 0;
    }
    for (uint32_t m = 0; m < 3; m++) {
        VkImageViewCreateInfo mvi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = D.prefilter_img,
                                     .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                     .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, 1}};
        if (vkCreateImageView(c->device, &mvi, NULL, &D.prefilter_mip[m]) != VK_SUCCESS) {
            free_tmp(c);
            return 0;
        }
    }

    VkCommandBuffer cb = vk_upload_begin();
    img_barrier(cb, D.tmp_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    img_barrier_mip(cb, D.prefilter_img, 0, 3, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    img_barrier(cb, D.bokeh_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    img_barrier(cb, D.post_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    vk_upload_end();
    D.w = w, D.h = h, D.hw = hw, D.hh = hh;
    return 1;
}

void vk_dof_exec(VkExec *ex, const VkExecJob *j) {
    if (!ex || !j || !vk_dof_wanted()) return;
    if (!j->scene.img || !j->depth.img || !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT)) return;
    float zfar = j->pc[2];
    if (!(zfar > 1.0f)) return;

    VkCtx *c = vk_ctx();
    plat_mutex_lock(&D.lock);
    if (!D.tried) init_dof(c);
    if (!D.ok || !ensure_tmp(c, j->scene.width, j->scene.height)) {
        plat_mutex_unlock(&D.lock);
        return;
    }

    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!depth_v || !scene_v) { plat_mutex_unlock(&D.lock); return; }

    DofSnap s = read_snap();
    // Focus on Link: his distance is known, so it is set like a manual one. Without it (the free camera off, Link
    // behind it) the centre auto-focus stands in.
    // Automatic focus does the same while the free camera is locked on to someone.
    float link_z = s.on_link || (s.auto_focus && freecam_subject_locked()) ? freecam_link_depth() : 0.0f;
    if (link_z > 0.0f) s.auto_focus = 0, s.focus_dist = clampf(link_z, 0.5f, 200.0f);
    // The settings menu's camera blurs what is behind Link by its own strength, whatever the photo settings say
    float menu_focus = 0.0f, menu_blur = menu_cam_blur(&menu_focus);
    if (menu_blur > 0.0f) {
        s.auto_focus = 0, s.style = 0, s.focus_dist = clampf(menu_focus, 0.5f, 200.0f);
        s.aperture = 1.4f + (1.0f - menu_blur) * 6.0f, s.max_blur = 4.0f + 28.0f * menu_blur, s.near_blur = 0.0f;
    }
    VkCommandBuffer cb = ex->cb;
    VkProfSpan p_dof = vk_prof_begin(cb, PROF_DOF_BOKEH);
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    // 1. Copy scene -> tmp_img (both B10G11R11, 1:1 GPU copy)
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, XF, VK_ACCESS_2_TRANSFER_READ_BIT);
    img_barrier(cb, D.tmp_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                ALL, 0, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy cp = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .extent = {j->scene.width, j->scene.height, 1}};
    vkCmdCopyImage(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, D.tmp_img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    img_barrier(cb, D.tmp_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                XF, VK_ACCESS_2_TRANSFER_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    img_barrier_mip(cb, D.prefilter_img, 0, 3, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    // 2. Push constants shared across passes; p2.xy carries the active pass's inverse destination extent.
    uint64_t now = plat_now_ns();
    int reset = !D.last_ns || now - D.last_ns > 500000000ull || (s.auto_focus && !D.last_auto);
    D.last_ns = now;
    D.last_auto = s.auto_focus;
    uint32_t slot = D.frame++ & 1;
    float scale_1080 = (float)j->scene.height / 1080.0f;
    float pcv[16] = {
        zfar, s.focus_dist, s.aperture, s.max_blur * scale_1080,
        s.near_blur, s.bokeh_gain, (float)j->scene.width, (float)j->scene.height,
        1.0f / (float)D.hw, 1.0f / (float)D.hh,
        (float)slot, (float)((s.auto_focus ? 1 : 0) | (reset ? 2 : 0) | ((s.style & 7) << 2)),
        vk_depth_near(j->fr.znear), 0.0f, 0.0f, 0.0f
    };

    VkDescriptorBufferInfo fi = {D.focus_buf, 0, VK_WHOLE_SIZE};
    VkDescriptorImageInfo si0, si1, si2, di_half, di_scene = {VK_NULL_HANDLE, scene_v, VK_IMAGE_LAYOUT_GENERAL};

    // All passes share one SPIR-V entry point. Bind every statically used descriptor
    // even when specialization removes its access in the current pass.
    si2 = (VkDescriptorImageInfo){D.lin_samp, D.tmp_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[6] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si1},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &di_scene},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &fi},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &di_half},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &si2},
    };

    // Pass 0: half-res CoC-weighted prefilter + auto-focus update -> prefilter_mip[0]
    si0 = (VkDescriptorImageInfo){D.lin_samp, D.tmp_view, VK_IMAGE_LAYOUT_GENERAL};
    si1 = (VkDescriptorImageInfo){D.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
    di_half = (VkDescriptorImageInfo){VK_NULL_HANDLE, D.prefilter_mip[0], VK_IMAGE_LAYOUT_GENERAL};
    {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.pipe[DOF_PASS_PREFILTER]);
        rec_push(D.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.layout, 0, 6, w);
        vkCmdPushConstants(cb, D.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pcv, pcv);
        vkCmdDispatch(cb, (D.hw + 7) / 8, (D.hh + 7) / 8, 1);
    }
    img_barrier_mip(cb, D.prefilter_img, 0, 1, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    {
        // the focus written this run is read by Pass 4 and the next frame, and focus[2] by the copy below
        VkMemoryBarrier2 fb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = CS,
                               .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, .dstStageMask = CS | XF,
                               .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                                                VK_ACCESS_2_TRANSFER_READ_BIT};
        VkDependencyInfo fdi = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &fb};
        vkCmdPipelineBarrier2(cb, &fdi);
        // the centre distance out to read_buf for vk_dof_center_dist; the next run's shader write waits for this read
        VkBufferCopy rc = {.srcOffset = 2 * sizeof(float), .dstOffset = 0, .size = sizeof(float)};
        vkCmdCopyBuffer(cb, D.focus_buf, D.read_buf, 1, &rc);
        VkMemoryBarrier2 rb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = XF,
                               .srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                               .dstStageMask = CS | VK_PIPELINE_STAGE_2_HOST_BIT,
                               .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT};
        VkDependencyInfo rdi = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &rb};
        vkCmdPipelineBarrier2(cb, &rdi);
    }

    // Pass 1: CoC-weighted mip downsample (mip 0 -> mip 1 -> mip 2)
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.pipe[DOF_PASS_DOWNSAMPLE]);
    uint32_t mw = D.hw, mh = D.hh;
    for (uint32_t m = 1; m < 3; m++) {
        mw = mw > 1 ? mw / 2 : 1;
        mh = mh > 1 ? mh / 2 : 1;
        si0 = (VkDescriptorImageInfo){D.near_samp, D.prefilter_mip[m - 1], VK_IMAGE_LAYOUT_GENERAL};
        di_half = (VkDescriptorImageInfo){VK_NULL_HANDLE, D.prefilter_mip[m], VK_IMAGE_LAYOUT_GENERAL};
        rec_push(D.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.layout, 0, 6, w);
        vkCmdDispatch(cb, (mw + 7) / 8, (mh + 7) / 8, 1);
        img_barrier_mip(cb, D.prefilter_img, m, 1, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                        CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    // Pass 2: half-res concentric-ring bokeh gather -> bokeh_img
    img_barrier(cb, D.bokeh_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    si0 = (VkDescriptorImageInfo){D.lin_samp, D.prefilter_view, VK_IMAGE_LAYOUT_GENERAL};
    di_half = (VkDescriptorImageInfo){VK_NULL_HANDLE, D.bokeh_view, VK_IMAGE_LAYOUT_GENERAL};
    {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.pipe[DOF_PASS_GATHER]);
        rec_push(D.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.layout, 0, 6, w);
        vkCmdPushConstants(cb, D.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pcv, pcv);
        vkCmdDispatch(cb, (D.hw + 7) / 8, (D.hh + 7) / 8, 1);
    }
    img_barrier(cb, D.bokeh_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, D.post_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    // Pass 3: half-res CoC-aware 3x3 tent post-filter -> post_img
    si0 = (VkDescriptorImageInfo){D.near_samp, D.bokeh_view, VK_IMAGE_LAYOUT_GENERAL};
    si1 = (VkDescriptorImageInfo){D.near_samp, D.prefilter_mip[0], VK_IMAGE_LAYOUT_GENERAL};
    di_half = (VkDescriptorImageInfo){VK_NULL_HANDLE, D.post_view, VK_IMAGE_LAYOUT_GENERAL};
    {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.pipe[DOF_PASS_POST]);
        rec_push(D.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.layout, 0, 6, w);
        vkCmdDispatch(cb, (D.hw + 7) / 8, (D.hh + 7) / 8, 1);
    }
    img_barrier(cb, D.post_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    // Pass 4: full-res composite -> j->scene.image
    pcv[8] = 1.0f / (float)j->scene.width;
    pcv[9] = 1.0f / (float)j->scene.height;
    si0 = (VkDescriptorImageInfo){D.near_samp, D.tmp_view, VK_IMAGE_LAYOUT_GENERAL};
    si1 = (VkDescriptorImageInfo){D.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL};
    si2 = (VkDescriptorImageInfo){D.lin_samp, D.post_view, VK_IMAGE_LAYOUT_GENERAL};
    {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.pipe[DOF_PASS_COMPOSITE]);
        rec_push(D.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, D.layout, 0, 6, w);
        vkCmdPushConstants(cb, D.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pcv, pcv);
        vkCmdDispatch(cb, (j->scene.width + 7) / 8, (j->scene.height + 7) / 8, 1);
    }

    vk_texture_storage_written(j->scene.img);
    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    vk_prof_end(cb, &p_dof, 1);
    ex->recorded += 30;
    if (!D.logged) {
        D.logged = 1;
        rt_log("vk_dof: photo-mode bokeh DoF active (%ux%u, half-res %ux%u, %s, f/%.1f)",
               j->scene.width, j->scene.height, D.hw, D.hh, s.auto_focus ? "auto-focus" : "manual", s.aperture);
    }
    plat_mutex_unlock(&D.lock);
}

float vk_dof_center_dist(void) {
    VkCtx *c = vk_ctx();
    float d = 0.0f;
    if (!c || !vk_dof_wanted()) return 0.0f;
    plat_mutex_lock(&D.lock);
    // The pass has to have run lately: the value is the frame on screen then. While the game is paused under the menu
    // no new frame comes, but the last one is still the one shown, so a second's gap is allowed.
    if (D.ok && D.read_map && D.last_ns && plat_now_ns() - D.last_ns < 1000000000ull) {
        vmaInvalidateAllocation(c->vma, D.read_alloc, 0, VK_WHOLE_SIZE);
        d = ((volatile float *)D.read_map)[0];
    }
    plat_mutex_unlock(&D.lock);
    return d > 0.0f ? clampf(d, 0.5f, 200.0f) : 0.0f;
}

float vk_dof_measure_lock(void) {
    float d = vk_dof_center_dist();
    if (d <= 0.0f) return 0.0f;
    char v[16];
    snprintf(v, sizeof v, "%.1f", d);
    cfg_set("TOTK_DOF_FOCUS_DIST", v);
    cfg_set("TOTK_DOF_FOCUS_MODE", "manual");
    return d;
}

void vk_dof_measure_hotkey(void) {
    float d = vk_dof_measure_lock();
    if (d > 0.0f) {
        cfg_save();   // no menu open to write totk.ini a moment later
        rt_log("vk_dof: focus locked at %.1f m (manual)", d);
        menu_toast_value(UI_MENU_DOF_MEASURE_DONE, d, 2500);
    } else {
        rt_log("vk_dof: focus lock pressed, nothing measured (DoF %s, last pass %s)", vk_dof_wanted() ? "on" : "off",
               D.last_ns ? "seen" : "never");
        menu_toast(UI_MENU_DOF_MEASURE_OFF, 2500);
    }
}

void vk_dof_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !D.tried) return;
    plat_mutex_lock(&D.lock);
    free_tmp(c);
    if (D.focus_buf) vmaDestroyBuffer(c->vma, D.focus_buf, D.focus_alloc), D.focus_buf = VK_NULL_HANDLE;
    if (D.read_buf) vmaDestroyBuffer(c->vma, D.read_buf, D.read_alloc), D.read_buf = VK_NULL_HANDLE;
    D.read_map = NULL;
    D.last_ns = 0;
    for (int i = 0; i < DOF_PASS_COUNT; i++)
        if (D.pipe[i]) vkDestroyPipeline(c->device, D.pipe[i], NULL), D.pipe[i] = VK_NULL_HANDLE;
    if (D.lin_samp) vkDestroySampler(c->device, D.lin_samp, NULL), D.lin_samp = VK_NULL_HANDLE;
    if (D.near_samp) vkDestroySampler(c->device, D.near_samp, NULL), D.near_samp = VK_NULL_HANDLE;
    if (D.layout) vkDestroyPipelineLayout(c->device, D.layout, NULL), D.layout = VK_NULL_HANDLE;
    if (D.dsl) vkDestroyDescriptorSetLayout(c->device, D.dsl, NULL), D.dsl = VK_NULL_HANDLE;
    D.tried = D.ok = D.logged = 0;
    plat_mutex_unlock(&D.lock);
}
