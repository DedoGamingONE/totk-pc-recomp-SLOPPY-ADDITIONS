// Light beams (TOTK_LIGHT_BEAMS, percent, 0 = off): beams of sunlight in the air under trees, through doorways and
// past cliffs, made from the game's own shadow maps. Unlike the sun rays (vk_shafts.c), which smear the bright sky
// across the screen and need the sun in or near the picture, these know where the air is lit in the world: they
// stand between the shadows whichever way the camera looks.
//
// They run at the first pass of the game's bloom chain (vk_scene.c vk_scene_plan, VK_JOB_SCENE_LATE), before the sun
// rays and the motion blur. Two compute passes:
// 1. beams_march.comp, a quarter of the scene's size: each pixel walks its view ray (24 steps, at most 120 m) and
//    counts the sunlit metres, asking the game's four shadow cascades at every step. The cascades are one D16 array
//    the game renders each frame (vk_pass.c vk_pass_is_shadow_cascade); their matrices and split distances are rows
//    42..58 of the scene's c4, the same numbers the game's lighting shader reads (VkExecJob.shadow, shadow_m).
// 2. beams_apply.comp: the light is added to the scene colour, filtered over 3x3 quarter-size pixels with a weight
//    for equal distance, so a far background's light does not glow over the edges of something near.
// The light's colour is the game's environment cube toward the sun (VkExecJob.sky_cube, level ENV_LEVEL): without the
// cube or without this frame's cascades (indoors where the game draws none, menus) there are no beams.
#include "vk_beams.h"

#include <math.h>
#include <string.h>

#include "beams_apply_spv.h"
#include "beams_march_spv.h"
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_prof.h"

static struct {
    unsigned seen;
    int strength, debug;   // percent; TOTK_LIGHT_BEAMS_DEBUG: 1 the beams alone, 2 the maps' shadow at the surface
} P = {.seen = ~0u};

static void read_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    int s = (int)cfg_double("TOTK_LIGHT_BEAMS");
    __atomic_store_n(&P.strength, s < 0 ? 0 : s > 100 ? 100 : s, __ATOMIC_RELAXED);
    __atomic_store_n(&P.debug, cfg_int("TOTK_LIGHT_BEAMS_DEBUG"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

int vk_beams_wanted(void) {
    read_cfg();
    return __atomic_load_n(&P.strength, __ATOMIC_RELAXED) > 0;
}

// beams_march.comp's uniform block (std140)
typedef struct {
    float size[4], proj[4], cfg[4], sun[4], sun_cube[4], splits[4], m[64];
} BeamsUBO;
enum { UBO_SLOTS = 8, UBO_STRIDE = 512, PC_BYTES = 48 };
// The environment cube's level the colour is read from: 8x8 texels a face (vk_haze.c reads the same level)
enum { ENV_LEVEL = 3 };
// How far behind the map's depth a point may lie and still be lit, in the map's depth units
#define BEAMS_BIAS 0.002f
// The walk: its longest reach and step count, the distance over which further air fades to a third, and the light an
// endless sunlit ray toward the sun adds at full strength, as a share of the sun-side sky's brightness
#define BEAMS_REACH 160.0f
#define BEAMS_STEPS 24.0f
#define BEAMS_FALL 50.0f
#define BEAMS_GAIN 0.6f

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline p_march, p_apply;
    VkSampler lin_samp, near_samp;
    VkBuffer ubo_buf;
    VmaAllocation ubo_alloc;
    uint8_t *ubo_ptr;
    uint32_t ubo_slot;
    VkImage img;   // a quarter of the scene's size, RGBA16F: the march's light
    VmaAllocation alloc;
    VkImageView view;
    uint32_t qw, qh;
} G = {.lock = PLAT_MUTEX_INIT};

static void img_barrier(VkCommandBuffer cb, VkImage img, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                        VkPipelineStageFlags2 ds, VkAccessFlags2 da, VkImageLayout old_l) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa, .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &di);
}

static int make_pipe(VkCtx *c, const uint32_t *code, size_t bytes, VkPipeline *out) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) return 0;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = G.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, out);
    vkDestroyShaderModule(c->device, m, NULL);
    return r == VK_SUCCESS;
}

// One layout for both passes: two sampled images, the image written, the cube, the uniform block.
static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[5];
    for (uint32_t i = 0; i < 5; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1,
                                              .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                              : i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                                       : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                              .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 5, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, PC_BYTES};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkSamplerCreateInfo ni = si;
    ni.magFilter = ni.minFilter = VK_FILTER_NEAREST;
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = UBO_SLOTS * UBO_STRIDE,
                              .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                            VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo binfo = {0};
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &G.lin_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ni, NULL, &G.near_samp) != VK_SUCCESS ||
        vmaCreateBuffer(c->vma, &bci, &bai, &G.ubo_buf, &G.ubo_alloc, &binfo) != VK_SUCCESS ||
        !make_pipe(c, beams_march_spv, sizeof beams_march_spv, &G.p_march) ||
        !make_pipe(c, beams_apply_spv, sizeof beams_apply_spv, &G.p_apply)) {
        rt_log("vk: light beams off: their pipelines could not be created");
        return 0;
    }
    G.ubo_ptr = (uint8_t *)binfo.pMappedData;
    return G.ok = 1;
}

static void free_img(VkCtx *c) {
    if (G.view) vkDestroyImageView(c->device, G.view, NULL), G.view = VK_NULL_HANDLE;
    if (G.img) vmaDestroyImage(c->vma, G.img, G.alloc), G.img = VK_NULL_HANDLE;
    G.qw = G.qh = 0;
}

// The image at the scene's old size. A submitted command buffer may still read it, so it goes once the GPU is past it
// (vk_memory.c vk_defer_image). The dynamic resolution changes the size in play; waiting for the GPU there is a hitch.
static void defer_img(void) {
    vk_defer_view(G.view), G.view = VK_NULL_HANDLE;
    vk_defer_image(G.img, G.alloc), G.img = VK_NULL_HANDLE;
    G.qw = G.qh = 0;
}

static int ensure_img(VkCtx *c, uint32_t qw, uint32_t qh) {
    if (G.img && G.qw == qw && G.qh == qh) return 1;
    defer_img();
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {qw, qh, 1}, .mipLevels = 1,
                            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &G.img, &G.alloc, NULL) != VK_SUCCESS) return free_img(c), 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = G.img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &G.view) != VK_SUCCESS) return free_img(c), 0;
    VkCommandBuffer cb = vk_upload_begin();
    img_barrier(cb, G.img, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                VK_IMAGE_LAYOUT_UNDEFINED);
    vk_upload_end();
    G.qw = qw, G.qh = qh;
    return 1;
}

static void pass(VkCommandBuffer cb, VkPipeline p, VkImageView in0, VkSampler s1, VkImageView in1, VkImageView out,
                 VkImageView cube, uint32_t slot, const float *pc, uint32_t w, uint32_t h) {
    VkDescriptorImageInfo d[4] = {{G.lin_samp, in0, VK_IMAGE_LAYOUT_GENERAL}, {s1, in1, VK_IMAGE_LAYOUT_GENERAL},
                                  {VK_NULL_HANDLE, out, VK_IMAGE_LAYOUT_GENERAL},
                                  {G.lin_samp, cube, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo bi = {G.ubo_buf, slot * UBO_STRIDE, sizeof(BeamsUBO)};
    VkWriteDescriptorSet wr[5];
    for (uint32_t i = 0; i < 4; i++)
        wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                       .descriptorCount = 1,
                                       .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       .pImageInfo = &d[i]};
    wr[4] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4,
                                   .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                   .pBufferInfo = &bi};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 5, wr);
    vkCmdPushConstants(cb, G.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, PC_BYTES, pc);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
}

void vk_beams_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_beams_wanted()) return;
    const VkTexImage *env = j->sky_cube.img, *sh = j->shadow.img;
    if (!env || env->view_type != VK_IMAGE_VIEW_TYPE_CUBE || env->layers != 6 || env->samples != 1 ||
        env->levels <= ENV_LEVEL || !(env->usage & VK_IMAGE_USAGE_SAMPLED_BIT) || !sh || sh->layers < 4 ||
        sh->samples != 1 || !(sh->usage & VK_IMAGE_USAGE_SAMPLED_BIT) || !j->scene.img || !j->depth.img ||
        j->scene.samples != 1 || !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT))
        return;
    // The depth must be this scene's. As the inventory opens the game renders the character's picture as a scene of
    // its own, at another size and with no linear depth, and the depth kept here is still the world's.
    if (j->depth.width != j->scene.width || j->depth.height != j->scene.height) return;
    float px = j->fr.px, py = j->fr.py, zfar = j->fr.zfar, znear = vk_depth_near(j->fr.znear);
    const float *sv = j->fr.sun_view;
    if (!j->fr.ok || !j->fr.sun_ok) return;
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init(c);
    uint32_t fw = j->scene.width, fh = j->scene.height, qw = (fw + 3) / 4, qh = (fh + 3) / 4;
    if (!G.ok || !ensure_img(c, qw, qh)) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView env_v = vk_exec_target_view(env, env->format, VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_ASPECT_COLOR_BIT,
                                            ENV_LEVEL, 0, 6, 0);
    VkImageView shadow_v = vk_exec_target_view(sh, sh->format, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_ASPECT_DEPTH_BIT,
                                               0, 0, 4, 0);
    if (!depth_v || !scene_v || !env_v || !shadow_v) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    int debug = __atomic_load_n(&P.debug, __ATOMIC_RELAXED);
    uint32_t slot = G.ubo_slot++ % UBO_SLOTS;
    BeamsUBO u = {.size = {(float)qw, (float)qh, 1.0f / (float)fw, 1.0f / (float)fh},
                  .proj = {px, py, zfar, (float)__atomic_load_n(&P.strength, __ATOMIC_RELAXED) / 100.0f * BEAMS_GAIN},
                  .cfg = {BEAMS_REACH, BEAMS_STEPS, (float)debug, BEAMS_BIAS},
                  .sun = {sv[0], sv[1], sv[2], znear}};
    memcpy(u.sun_cube, j->fr.sun_cube, sizeof j->fr.sun_cube);
    memcpy(u.m, j->fr.shadow_m, sizeof u.m);
    memcpy(u.splits, j->fr.shadow_split, sizeof j->fr.shadow_split);
    u.splits[3] = BEAMS_FALL;
    memcpy(G.ubo_ptr + slot * UBO_STRIDE, &u, sizeof u);
    vmaFlushAllocation(c->vma, G.ubo_alloc, slot * UBO_STRIDE, sizeof u);
    float pc[PC_BYTES / 4] = {(float)fw, (float)fh, (float)qw, (float)qh, px, py, zfar, debug ? 1.0f : 0.0f, znear};

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    const VkAccessFlags2 WR = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, RD = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    VkProfSpan span = vk_prof_begin(cb, PROF_BEAMS);
    img_barrier(cb, G.img, ALL, 0, CS, WR, VK_IMAGE_LAYOUT_GENERAL);
    pass(cb, G.p_march, depth_v, G.near_samp, shadow_v, G.view, env_v, slot, pc, qw, qh);
    img_barrier(cb, G.img, CS, WR, CS, RD, VK_IMAGE_LAYOUT_GENERAL);
    pass(cb, G.p_apply, G.view, G.lin_samp, depth_v, scene_v, env_v, slot, pc, fw, fh);
    vk_prof_end(cb, &span, 2);
    vk_texture_storage_written(j->scene.img);   // a write-back snapshot of the scene colour made before is stale
    img_barrier(cb, j->scene.image, CS, WR | VK_ACCESS_2_SHADER_STORAGE_READ_BIT, ALL,
                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);
    ex->recorded += 14;
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: light beams on a %ux%u scene (march at %ux%u), strength %d%%, cascades %ux%u, splits %.0f %.0f "
               "%.0f m%s", fw, fh, qw, qh, __atomic_load_n(&P.strength, __ATOMIC_RELAXED), sh->width, sh->height,
               u.splits[0], u.splits[1], u.splits[2], debug ? " (debug view)" : "");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_beams_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    free_img(c);
    if (G.ubo_buf) vmaDestroyBuffer(c->vma, G.ubo_buf, G.ubo_alloc), G.ubo_buf = VK_NULL_HANDLE, G.ubo_ptr = NULL;
    if (G.p_march) vkDestroyPipeline(c->device, G.p_march, NULL), G.p_march = VK_NULL_HANDLE;
    if (G.p_apply) vkDestroyPipeline(c->device, G.p_apply, NULL), G.p_apply = VK_NULL_HANDLE;
    if (G.lin_samp) vkDestroySampler(c->device, G.lin_samp, NULL), G.lin_samp = VK_NULL_HANDLE;
    if (G.near_samp) vkDestroySampler(c->device, G.near_samp, NULL), G.near_samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = 0;
    plat_mutex_unlock(&G.lock);
}
