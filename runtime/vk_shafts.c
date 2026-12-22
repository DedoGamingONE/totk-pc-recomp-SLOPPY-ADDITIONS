// Sun shafts (TOTK_SUN_SHAFTS, percent strength, 0 = off): beams of light and shade in the air where trees, cliffs and
// clouds stand in front of the sun or the moon.
//
// TotK draws its sky, clouds and transparents after the lighting composite and then starts its bloom chain. At the
// bloom chain's first pass (vk_scene.c vk_scene_plan, vk_pass.c vk_pass_is_bloom_start) the scene colour holds the
// whole picture before the tonemap, and the game's linear depth still says which pixels are sky. Three compute passes
// run there, after Kenny Mitchell's post-process light scattering (GPU Gems 3, chapter 13; our own code):
// 1. shafts_src.comp, a quarter of the scene's size: the scene's colour where the sky shows, black where anything
//    stands in front of it.
// 2. shafts_march.comp: each pixel adds up the sky that shines along its line toward the sun's place on the screen.
//    What shines is the sky well above the sky's mean luminance and near the sun's direction. The light is the game's
//    own sky, so the shafts take its colour and fade under an even sky, and where no sky shows (indoors, underground)
//    there are none, with no rule of ours for any of it.
// 3. shafts_apply.comp: the sum is added to the scene colour, scaled by how much air lies in front of the pixel.
// The sun's place comes from the direction the game's first shadow cascade looks along (c4[44], as vk_contact.c). With
// the sun behind the camera, or further outside the picture than half its size, there is nothing to smear and the
// passes are skipped. Checked on the Lurelin beach from 3:30 PM into the night with the camera toward the sun: the
// shafts take the sunset's orange and red, weaken as the sun leaves the picture and are gone by 8 PM, when the sky is
// even. At night the direction is the moon's and the passes run when the camera faces it; with the moon behind a
// cliff they add nothing. A moon in open sky has not been looked at.
//
// The shafts are added before DLSS or FSR takes the scene (vk_pass.c: the scene effects' row comes before DLSS's). The
// game has made its bloom's first reduction (640x360 of a 1600x900 scene) before the pass the shafts run at, so the
// shafts do not bloom.
#include "vk_shafts.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "shafts_apply_spv.h"
#include "shafts_march_spv.h"
#include "shafts_src_spv.h"
#include "vk_exec.h"
#include "vk_prof.h"

static struct {
    unsigned seen;
    int strength, debug;   // percent; TOTK_SHAFTS_DEBUG: 1 the shafts alone, 2 the light source
} P = {.seen = ~0u};

static void read_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    int s = (int)cfg_double("TOTK_SUN_SHAFTS");
    __atomic_store_n(&P.strength, s < 0 ? 0 : s > 100 ? 100 : s, __ATOMIC_RELAXED);
    __atomic_store_n(&P.debug, cfg_int("TOTK_SHAFTS_DEBUG"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

int vk_shafts_wanted(void) {
    read_cfg();
    return __atomic_load_n(&P.strength, __ATOMIC_RELAXED) > 0;
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline p_src, p_march, p_apply;
    VkSampler lin_samp;
    VkImage img[2];   // quarter size RGBA16F: the light source, the march's sum
    VmaAllocation alloc[2];
    VkImageView view[2];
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

// One layout for the three passes: two sampled images and the image written.
static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[3] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 3, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 64};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &si, NULL, &G.lin_samp) != VK_SUCCESS ||
        !make_pipe(c, shafts_src_spv, sizeof shafts_src_spv, &G.p_src) ||
        !make_pipe(c, shafts_march_spv, sizeof shafts_march_spv, &G.p_march) ||
        !make_pipe(c, shafts_apply_spv, sizeof shafts_apply_spv, &G.p_apply)) {
        rt_log("vk: sun shafts off: their pipelines could not be created");
        return 0;
    }
    return G.ok = 1;
}

static void free_imgs(VkCtx *c) {
    for (int i = 0; i < 2; i++) {
        if (G.view[i]) vkDestroyImageView(c->device, G.view[i], NULL), G.view[i] = VK_NULL_HANDLE;
        if (G.img[i]) vmaDestroyImage(c->vma, G.img[i], G.alloc[i]), G.img[i] = VK_NULL_HANDLE;
    }
    G.qw = G.qh = 0;
}

// The images at the scene's old size. A submitted command buffer may still read them, so they go once the GPU is past it
// (vk_memory.c vk_defer_image). The dynamic resolution changes the size in play; waiting for the GPU there is a hitch.
static void defer_imgs(void) {
    for (int i = 0; i < 2; i++) {
        vk_defer_view(G.view[i]), G.view[i] = VK_NULL_HANDLE;
        vk_defer_image(G.img[i], G.alloc[i]), G.img[i] = VK_NULL_HANDLE;
    }
    G.qw = G.qh = 0;
}

static int ensure_imgs(VkCtx *c, uint32_t qw, uint32_t qh) {
    if (G.img[0] && G.qw == qw && G.qh == qh) return 1;
    defer_imgs();
    for (int i = 0; i < 2; i++) {
        VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                                .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {qw, qh, 1}, .mipLevels = 1,
                                .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &ii, &ai, &G.img[i], &G.alloc[i], NULL) != VK_SUCCESS) return free_imgs(c), 0;
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = G.img[i],
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(c->device, &vi, NULL, &G.view[i]) != VK_SUCCESS) return free_imgs(c), 0;
    }
    VkCommandBuffer cb = vk_upload_begin();
    for (int i = 0; i < 2; i++)
        img_barrier(cb, G.img[i], VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                    VK_IMAGE_LAYOUT_UNDEFINED);
    vk_upload_end();
    G.qw = qw, G.qh = qh;
    return 1;
}

static void pass(VkCommandBuffer cb, VkPipeline p, VkImageView in0, VkImageView in1, VkImageView out, const float *pc,
                 uint32_t w, uint32_t h) {
    VkDescriptorImageInfo d0 = {G.lin_samp, in0, VK_IMAGE_LAYOUT_GENERAL}, d1 = {G.lin_samp, in1, VK_IMAGE_LAYOUT_GENERAL},
                          d2 = {VK_NULL_HANDLE, out, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wr[3] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d0},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &d1},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &d2}};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 3, wr);
    vkCmdPushConstants(cb, G.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 64, pc);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
}

void vk_shafts_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_shafts_wanted()) return;
    if (!j->scene.img || !j->depth.img || j->scene.samples != 1 ||
        !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT))
        return;
    float px = j->fr.px, py = j->fr.py, zfar = j->fr.zfar;
    const float *sv = j->fr.sun_view;
    // The sun's place on the screen. Behind the camera, or beyond half a picture outside it: no shafts, and they fade
    // in over that half picture so nothing pops as the camera turns.
    if (!j->fr.ok || !j->fr.sun_ok || !(sv[2] < -0.02f)) return;
    float sx = 0.5f + 0.5f * sv[0] * px / -sv[2], sy = 0.5f - 0.5f * sv[1] * py / -sv[2];
    float ox = fabsf(sx - 0.5f) - 0.5f, oy = fabsf(sy - 0.5f) - 0.5f, out = ox > oy ? ox : oy;
    float edge = out <= 0 ? 1.0f : out >= 0.5f ? 0.0f : 1.0f - out * 2.0f;
    edge *= edge;
    int debug = __atomic_load_n(&P.debug, __ATOMIC_RELAXED);
    float strength = (float)__atomic_load_n(&P.strength, __ATOMIC_RELAXED) / 100.0f * edge;
    if (!(strength > 0.002f) && !debug) return;

    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init(c);
    uint32_t fw = j->scene.width, fh = j->scene.height, qw = (fw + 3) / 4, qh = (fh + 3) / 4;
    if (!G.ok || !ensure_imgs(c, qw, qh)) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!depth_v || !scene_v) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    const VkAccessFlags2 WR = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, RD = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    VkProfSpan span = vk_prof_begin(cb, PROF_SHAFTS);
    // 1. the sky. A sky pixel is capped at a luminance of 8: the sky around the sun measured 1.5 to 4 at 3:30 PM on
    // the Lurelin beach (plain sky 0.9), so the cap only meets a sun disc or an effect many times brighter.
    img_barrier(cb, G.img[0], ALL, 0, CS, WR, VK_IMAGE_LAYOUT_GENERAL);
    float pc_src[16] = {(float)qw, (float)qh, 1.0f / (float)fw, 1.0f / (float)fh, 8.0f};
    pass(cb, G.p_src, scene_v, depth_v, G.view[0], pc_src, qw, qh);
    // 2. the march: 48 steps over the whole way to the sun, each step keeping 96 % of the weight of the one before
    img_barrier(cb, G.img[0], CS, WR, CS, RD, VK_IMAGE_LAYOUT_GENERAL);
    img_barrier(cb, G.img[1], ALL, 0, CS, WR, VK_IMAGE_LAYOUT_GENERAL);
    float pc_march[16] = {(float)qw, (float)qh, 1.0f / (float)qw, 1.0f / (float)qh, sx, sy, 48.0f, 0.96f,
                          1.0f, 1.0f / px, 1.0f / py, 0, sv[0], sv[1], sv[2], 0};
    pass(cb, G.p_march, G.view[0], G.view[0], G.view[1], pc_march, qw, qh);
    // 3. onto the scene colour: at full strength 1.6 times the gathered light, of which a pixel 30 m from the camera
    // gets 63 %. The gathered light is in the scene's own units, so the shafts keep their weight in the picture
    // whatever the game's exposure is.
    img_barrier(cb, G.img[1], CS, WR, CS, RD, VK_IMAGE_LAYOUT_GENERAL);
    float pc_apply[16] = {(float)fw, (float)fh, 1.0f / (float)fw, 1.0f / (float)fh,
                          debug ? 1.0f : strength * 1.6f, zfar, 30.0f, (float)debug,
                          vk_depth_near(j->fr.znear)};
    pass(cb, G.p_apply, G.view[debug == 2 ? 0 : 1], depth_v, scene_v, pc_apply, fw, fh);
    vk_prof_end(cb, &span, 3);
    vk_texture_storage_written(j->scene.img);   // a write-back snapshot of the scene colour made before is stale
    img_barrier(cb, j->scene.image, CS, WR, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_IMAGE_LAYOUT_GENERAL);
    ex->recorded += 18;
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: sun shafts on a %ux%u scene (march at %ux%u), strength %d%%%s", fw, fh, qw, qh,
               __atomic_load_n(&P.strength, __ATOMIC_RELAXED), debug ? " (debug view)" : "");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_shafts_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    free_imgs(c);
    if (G.p_src) vkDestroyPipeline(c->device, G.p_src, NULL), G.p_src = VK_NULL_HANDLE;
    if (G.p_march) vkDestroyPipeline(c->device, G.p_march, NULL), G.p_march = VK_NULL_HANDLE;
    if (G.p_apply) vkDestroyPipeline(c->device, G.p_apply, NULL), G.p_apply = VK_NULL_HANDLE;
    if (G.lin_samp) vkDestroySampler(c->device, G.lin_samp, NULL), G.lin_samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = 0;
    plat_mutex_unlock(&G.lock);
}
