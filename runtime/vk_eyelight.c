// Eye light (TOTK_EYE_LIGHT, percent, 0 = off): gives the eyes of characters a catchlight and keeps the iris from
// going darker than the face around it.
//
// In the world a character's eye shows no highlight: the eye is a nearly flat disc, so the specular term of the
// lighting composite lights all of it or none, and the only light it could reflect is the sun. The eye also sits in
// the socket, where the ambient occlusion and the lashes dim it. The pass (eye_light.comp) finds the eye pixels by
// the material type the game writes into G-buffer slot 0 (red 13 on a character), measures each eye's opening on
// screen, and draws a round highlight and a small second one in the light of the diffuse skin around the eye (or the
// eye's own bright sclera and iris when no diffuse face surrounds it, such as a slime face or metallic helmet), bright
// by day and faint at night. TOTK_EYE_LIGHT_FLOOR (percent) is the floor: the eye is at least its own albedo under
// that light times this. TOTK_EYE_LIGHT_SKY (percent) adds a soft reflection toward the top of the eye.
//
// Eye pixels are collected into a compact device-local list while reading the scene colour read-only, then scattered
// back by an indirect dispatch (eye_light_apply.comp) that launches zero workgroups on frames without eyes.
//
// A row of the scene stage (vk_scene.c stages[]) after the placed lights, so the light it reads holds the ray
// tracing's and the ambient occlusion's shade and the placed lights, and before the reflections. It needs the object
// classes (slot 0) at the scene's size and a scene colour without MSAA; without either it does nothing. It works with
// cel shading on and off, on every character whose eyes carry that material type.
#include "vk_eyelight.h"

#include <string.h>

#include "cfg.h"
#include "eye_light_apply_spv.h"
#include "eye_light_spv.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_frame.h"
#include "vk_prof.h"
#include "vk_scene.h"

enum { UBO_SLOTS = 8, UBO_STRIDE = 64, MAX_EYE_PX = 262144, PX_BUF_SIZE = 16 + MAX_EYE_PX * 3 * 4 };

typedef struct {
    float size[4];   // xy: the scene's size, zw: one over it
    float proj[4];   // x, y: the projection's scales, z: far (m), w: the near plane the linear depth starts at (m)
    float cfg[4];    // x: catchlight, y: floor, z: sky (1 = 100 %), w: debug view
} EyeUBO;

static struct {
    unsigned seen;
    int on, floor, sky, debug;
} P = {.seen = ~0u};

static void read_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    __atomic_store_n(&P.on, cfg_int("TOTK_EYE_LIGHT"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.floor, cfg_int("TOTK_EYE_LIGHT_FLOOR"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.sky, cfg_int("TOTK_EYE_LIGHT_SKY"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.debug, cfg_int("TOTK_EYE_LIGHT_DEBUG"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

int vk_eyelight_wanted(void) {
    read_cfg();
    return __atomic_load_n(&P.on, __ATOMIC_RELAXED) > 0 || __atomic_load_n(&P.debug, __ATOMIC_RELAXED) > 0;
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl, apply_dsl;
    VkPipelineLayout layout, apply_layout;
    VkPipeline pipe, apply_pipe;
    VkSampler near_samp;
    VkBuffer ubo_buf, px_buf;
    VmaAllocation ubo_alloc, px_alloc;
    uint8_t *ubo_ptr;
    uint32_t ubo_slot;
} G = {.lock = PLAT_MUTEX_INIT};

// Compute pass: depth, albedo, read-only scene colour, object classes, UBO, sparse eye-pixel buffer.
// Apply pass: write-only scene colour, sparse eye-pixel buffer.
static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[6];
    for (uint32_t i = 0; i < 6; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1,
                                              .descriptorType = i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                              : i == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
                                                                       : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                              .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 6, .pBindings = b};
    VkDescriptorSetLayoutBinding ab[2] = {
        {.binding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo adci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                            .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                            .bindingCount = 2, .pBindings = ab};
    VkSamplerCreateInfo ni = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = UBO_SLOTS * UBO_STRIDE,
                              .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                            VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo binfo = {0};
    VkBufferCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = PX_BUF_SIZE,
                              .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                       VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo pai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof eye_light_spv, .pCode = eye_light_spv};
    VkShaderModuleCreateInfo ami = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                    .codeSize = sizeof eye_light_apply_spv, .pCode = eye_light_apply_spv};
    VkShaderModule m = VK_NULL_HANDLE, am = VK_NULL_HANDLE;
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &adci, NULL, &G.apply_dsl) != VK_SUCCESS)
        goto fail;
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl};
    VkPipelineLayoutCreateInfo ali = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                      .pSetLayouts = &G.apply_dsl};
    if (vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &ali, NULL, &G.apply_layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ni, NULL, &G.near_samp) != VK_SUCCESS ||
        vmaCreateBuffer(c->vma, &bci, &bai, &G.ubo_buf, &G.ubo_alloc, &binfo) != VK_SUCCESS ||
        vmaCreateBuffer(c->vma, &pci, &pai, &G.px_buf, &G.px_alloc, NULL) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &ami, NULL, &am) != VK_SUCCESS)
        goto fail;
    VkComputePipelineCreateInfo ci[2] = {
        {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
         .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
         .layout = G.layout},
        {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
         .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = am, .pName = "main"},
         .layout = G.apply_layout},
    };
    VkPipeline pipes[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 2, ci, NULL, pipes);
    vkDestroyShaderModule(c->device, m, NULL);
    vkDestroyShaderModule(c->device, am, NULL);
    m = am = VK_NULL_HANDLE;
    if (r != VK_SUCCESS) goto fail;
    G.pipe = pipes[0];
    G.apply_pipe = pipes[1];
    G.ubo_ptr = (uint8_t *)binfo.pMappedData;
    return G.ok = 1;
fail:
    if (m) vkDestroyShaderModule(c->device, m, NULL);
    if (am) vkDestroyShaderModule(c->device, am, NULL);
    rt_log("vk: eye light off: its pipeline could not be created");
    return 0;
}

void vk_eyelight_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_eyelight_wanted()) return;
    const VkImageUsageFlags need = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!j->fr.ok || !j->scene.img || !j->depth.img || !j->albedo.img || j->scene.samples != 1 ||
        (j->scene.img->usage & need) != need)
        return;
    uint32_t fw = j->scene.width, fh = j->scene.height;
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init(c);
    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView alb_v = vk_exec_target_view(j->albedo.img, j->albedo.format, VK_IMAGE_VIEW_TYPE_2D,
                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    // the eyes are found by the object classes alone: without them at the scene's size there is nothing to do
    VkImageView cls_v = vk_scene_normal_view(&j->obj_id, &j->scene);
    if (!G.ok || !depth_v || !scene_v || !alb_v || !cls_v || j->albedo.width != fw || j->albedo.height != fh) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    int on = __atomic_load_n(&P.on, __ATOMIC_RELAXED), debug = __atomic_load_n(&P.debug, __ATOMIC_RELAXED);
    EyeUBO u = {.size = {(float)fw, (float)fh, 1.0f / (float)fw, 1.0f / (float)fh},
                .proj = {j->fr.px, j->fr.py, j->fr.zfar, vk_depth_near(j->fr.znear)},
                .cfg = {(float)on / 100.0f, (float)__atomic_load_n(&P.floor, __ATOMIC_RELAXED) / 100.0f,
                        (float)__atomic_load_n(&P.sky, __ATOMIC_RELAXED) / 100.0f, (float)debug}};
    uint32_t slot = G.ubo_slot++ % UBO_SLOTS;
    memcpy(G.ubo_ptr + slot * UBO_STRIDE, &u, sizeof u);
    vmaFlushAllocation(c->vma, G.ubo_alloc, slot * UBO_STRIDE, sizeof u);

    VkDescriptorImageInfo d[4] = {{G.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL},
                                  {G.near_samp, alb_v, VK_IMAGE_LAYOUT_GENERAL},
                                  {G.near_samp, scene_v, VK_IMAGE_LAYOUT_GENERAL},
                                  {G.near_samp, cls_v, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo bi = {G.ubo_buf, slot * UBO_STRIDE, sizeof(EyeUBO)};
    VkDescriptorBufferInfo pbi = {G.px_buf, 0, PX_BUF_SIZE};
    VkWriteDescriptorSet wr[6];
    for (uint32_t i = 0; i < 6; i++) {
        wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                       .descriptorCount = 1,
                                       .descriptorType = i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                       : i == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
                                                                : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
        if (i == 4) wr[i].pBufferInfo = &bi;
        else if (i == 5) wr[i].pBufferInfo = &pbi;
        else wr[i].pImageInfo = &d[i];
    }
    VkDescriptorImageInfo store_d = {VK_NULL_HANDLE, scene_v, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet awr[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &store_d},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &pbi},
    };
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                IND = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                                XFER = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkMemoryBarrier2 pre_clr = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                .srcStageMask = CS | IND,
                                .srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT |
                                                 VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
                                .dstStageMask = XFER, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkDependencyInfo pre_clr_di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1,
                                   .pMemoryBarriers = &pre_clr};
    VkMemoryBarrier2 post_clr = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                 .srcStageMask = XFER, .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                 .dstStageMask = CS,
                                 .dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT};
    VkDependencyInfo post_clr_di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1,
                                    .pMemoryBarriers = &post_clr};
    VkMemoryBarrier2 mid_mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                               .srcStageMask = CS, .srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT,
                               .dstStageMask = IND | CS,
                               .dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT};
    VkImageMemoryBarrier2 mid_ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                    .srcStageMask = CS, .srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                    .dstStageMask = CS, .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = j->scene.image,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo mid_di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1,
                               .pMemoryBarriers = &mid_mb, .imageMemoryBarrierCount = 1,
                               .pImageMemoryBarriers = &mid_ib};
    VkImageMemoryBarrier2 post_ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                     .srcStageMask = CS, .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                     .dstStageMask = ALL,
                                     .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                     .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                     .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                     .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = j->scene.image,
                                     .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo post_di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                                .pImageMemoryBarriers = &post_ib};

    VkProfSpan span = vk_prof_begin(cb, PROF_EYELIGHT);
    vkCmdPipelineBarrier2(cb, &pre_clr_di);
    // Reset indirect header {gx=0, gy=1, gz=1, count=0} via vkCmdFillBuffer (wrapped by vk_rec.h) in disjoint ranges.
    vkCmdFillBuffer(cb, G.px_buf, 0, 4, 0);
    vkCmdFillBuffer(cb, G.px_buf, 4, 8, 1);
    vkCmdFillBuffer(cb, G.px_buf, 12, 4, 0);
    vkCmdPipelineBarrier2(cb, &post_clr_di);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.pipe);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 6, wr);
    vkCmdDispatch(cb, (fw + 7) / 8, (fh + 7) / 8, 1);
    vkCmdPipelineBarrier2(cb, &mid_di);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.apply_pipe);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.apply_layout, 0, 2, awr);
    vkCmdDispatchIndirect(cb, G.px_buf, 0);
    vk_prof_end(cb, &span, 2);
    vk_texture_storage_written(j->scene.img);   // a write-back snapshot of the scene colour made before is stale
    vkCmdPipelineBarrier2(cb, &post_di);
    ex->recorded += 13;
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: eye light on a %ux%u scene: catchlight %d %%, floor %d %%, sky %d %%%s", fw, fh, on,
               __atomic_load_n(&P.floor, __ATOMIC_RELAXED), __atomic_load_n(&P.sky, __ATOMIC_RELAXED),
               debug ? " (debug view)" : "");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_eyelight_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    if (G.px_buf) vmaDestroyBuffer(c->vma, G.px_buf, G.px_alloc), G.px_buf = VK_NULL_HANDLE, G.px_alloc = NULL;
    if (G.ubo_buf) vmaDestroyBuffer(c->vma, G.ubo_buf, G.ubo_alloc), G.ubo_buf = VK_NULL_HANDLE, G.ubo_ptr = NULL;
    if (G.apply_pipe) vkDestroyPipeline(c->device, G.apply_pipe, NULL), G.apply_pipe = VK_NULL_HANDLE;
    if (G.pipe) vkDestroyPipeline(c->device, G.pipe, NULL), G.pipe = VK_NULL_HANDLE;
    if (G.near_samp) vkDestroySampler(c->device, G.near_samp, NULL), G.near_samp = VK_NULL_HANDLE;
    if (G.apply_layout) vkDestroyPipelineLayout(c->device, G.apply_layout, NULL), G.apply_layout = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.apply_dsl) vkDestroyDescriptorSetLayout(c->device, G.apply_dsl, NULL), G.apply_dsl = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = 0;
    plat_mutex_unlock(&G.lock);
}
