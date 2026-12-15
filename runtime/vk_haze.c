// Haze (TOTK_HAZE, percent, 0 = off): far terrain fades toward the colour of the horizon, as on a hazy day. The game
// has its own distance fog; this adds to it and never takes any away.
//
// It runs at the first pass of the game's bloom chain with the sun shafts and the motion blur (vk_scene.c
// vk_scene_plan, VK_JOB_SCENE_LATE), when the scene colour holds the water and the transparents too, so a lake and
// its shore fade alike. One compute pass in place (haze.comp): the amount follows the length of air between the
// camera and the pixel, thinner along lines that climb, and the colour is the game's environment cube near the
// horizon in the pixel's compass direction (VkExecJob.sky_cube, level HAZE_LEVEL), so the haze has the hour's
// colour. Without that cube (the first frames, some menus) there is no haze. The sky is left alone.
//
// At full strength level air hides 63 % of what lies 700 m away, and its density falls to 37 % every 250 m of height
// above the camera; from 16 degrees above the horizon on there is none. It comes before the shafts and the blur: both then work on the hazed picture.
#include "vk_haze.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "haze_spv.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_prof.h"

static struct {
    unsigned seen;
    int strength, debug;   // percent; TOTK_HAZE_DEBUG: 1 the amount of haze alone, white = all haze
} P = {.seen = ~0u};

static void read_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    int s = (int)cfg_double("TOTK_HAZE");
    __atomic_store_n(&P.strength, s < 0 ? 0 : s > 100 ? 100 : s, __ATOMIC_RELAXED);
    __atomic_store_n(&P.debug, cfg_int("TOTK_HAZE_DEBUG"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

int vk_haze_wanted(void) {
    read_cfg();
    return __atomic_load_n(&P.strength, __ATOMIC_RELAXED) > 0;
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkSampler lin_samp;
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

enum { PC_BYTES = 96 };   // haze.comp's push constants
// The cube's level the colour is read from: 8x8 texels a face of the 64x64 cube, the surroundings' colour without
// their detail. The image has one level more (4x4) that the game does not fill: it read as plain red.
enum { HAZE_LEVEL = 3 };

static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[3];
    for (uint32_t i = 0; i < 3; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1,
                                              .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                       : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                              .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 3, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, PC_BYTES};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &G.lin_samp) != VK_SUCCESS ||
        !make_pipe(c, haze_spv, sizeof haze_spv, &G.pipe)) {
        rt_log("vk: haze off: its pipeline could not be created");
        return 0;
    }
    return G.ok = 1;
}

void vk_haze_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_haze_wanted()) return;
    const VkTexImage *env = j->sky_cube.img;
    if (!env || env->view_type != VK_IMAGE_VIEW_TYPE_CUBE || env->layers != 6 || env->samples != 1 ||
        !(env->usage & VK_IMAGE_USAGE_SAMPLED_BIT) || !j->scene.img || !j->depth.img || j->scene.samples != 1 ||
        !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT))
        return;
    float px = j->pc[0], py = j->pc[1], zfar = j->pc[2];
    if (!(px > 0) || !(py > 0) || !(zfar > 1)) return;
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init(c);
    uint32_t w = j->scene.width, h = j->scene.height;
    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    uint32_t lvl = env->levels > HAZE_LEVEL ? HAZE_LEVEL : env->levels ? env->levels - 1 : 0;
    VkImageView env_v = vk_exec_target_view(env, env->format, VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_ASPECT_COLOR_BIT,
                                            lvl, 0, 6, 0);
    if (!G.ok || !depth_v || !scene_v || !env_v) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    int debug = __atomic_load_n(&P.debug, __ATOMIC_RELAXED);
    float pc[PC_BYTES / 4] = {(float)w, (float)h, 1.0f / (float)w, 1.0f / (float)h,
                              px, py, zfar, (float)__atomic_load_n(&P.strength, __ATOMIC_RELAXED) / 100.0f,
                              700.0f, 250.0f, debug ? 1.0f : 0.0f, 0.0f};
    memcpy(&pc[12], j->view, 12 * sizeof(float));

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkProfSpan span = vk_prof_begin(cb, PROF_HAZE);
    VkDescriptorImageInfo d[3] = {{G.lin_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL}, {G.lin_samp, env_v, VK_IMAGE_LAYOUT_GENERAL},
                                  {VK_NULL_HANDLE, scene_v, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet wr[3];
    for (uint32_t i = 0; i < 3; i++)
        wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                       .descriptorCount = 1,
                                       .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       .pImageInfo = &d[i]};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.pipe);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 3, wr);
    vkCmdPushConstants(cb, G.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, PC_BYTES, pc);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
    vk_prof_end(cb, &span, 1);
    vk_texture_storage_written(j->scene.img);   // a write-back snapshot of the scene colour made before is stale
    img_barrier(cb, j->scene.image, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT, ALL,
                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);
    ex->recorded += 8;
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: haze on a %ux%u scene, strength %d%%, colour from level %u of the environment cube%s", w, h,
               __atomic_load_n(&P.strength, __ATOMIC_RELAXED), lvl,
               debug ? " (debug view)" : "");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_haze_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    if (G.pipe) vkDestroyPipeline(c->device, G.pipe, NULL), G.pipe = VK_NULL_HANDLE;
    if (G.lin_samp) vkDestroySampler(c->device, G.lin_samp, NULL), G.lin_samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = 0;
    plat_mutex_unlock(&G.lock);
}
