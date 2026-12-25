// Rain on the lens (TOTK_RAIN_LENS, percent, 0 = off): beads and running drops of water in front of the finished
// picture while it rains, under the HUD. shaders/rain_lens.frag draws them; how wet the lens is and the clock they
// live on come from vk_particles.c, which follows the weather: it wets in rain, dries after it, and is dry in caves, in
// the Depths and in houses (the picture's share of the game's interior mask, kept in the drips' buffer).
//
// Where: over the tonemapped picture, as the tonemap pass ends (after the colour grade's row in vk_pass.c). Drops stand
// still on the screen while the world moves behind them, so they must not pass through an upscaler, which would drag
// them along with the world: when DLSS or FSR scales the picture up after the tonemap, vk_dlaa.c calls
// vk_rain_lens_over on its output instead (vk_dlaa_scales).
#include "vk_rain_lens.h"

#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "msaa_fs_spv.h"
#include "platform/platform.h"
#include "rain_lens_spv.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "vk_exec.h"
#include "vk_particles.h"
#include "vk_pass.h"
#include "vk_prof.h"
#include "vk_scene.h"

enum { PC_BYTES = 32 };

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    struct { VkFormat fmt; VkPipeline p; } pipe[4];
    VkSampler samp;
    VkImage img;   // the copy the drops refract
    VmaAllocation mem;
    VkImageView view;
    VkFormat fmt;
    uint32_t w, h;
} G = {.lock = PLAT_MUTEX_INIT};

static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[2] = {
        {.binding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT},
        {.binding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT}};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, PC_BYTES};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
                              .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    G.ok = G.push && vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) == VK_SUCCESS &&
           vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) == VK_SUCCESS &&
           vkCreateSampler(c->device, &si, NULL, &G.samp) == VK_SUCCESS;
    if (!G.ok) rt_log("vk: rain on the lens off: its layout could not be created");
    return G.ok;
}

static VkPipeline pipe_for(VkCtx *c, VkFormat fmt) {
    size_t i = 0, n = sizeof G.pipe / sizeof G.pipe[0];
    while (i < n && G.pipe[i].p && G.pipe[i].fmt != fmt) i++;
    if (i == n) return VK_NULL_HANDLE;
    if (G.pipe[i].p || G.pipe[i].fmt == fmt) return G.pipe[i].p;   // a failed one is not tried again
    G.pipe[i].fmt = fmt;
    VkShaderModuleCreateInfo vmi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof msaa_fs_spv,
                                    .pCode = msaa_fs_spv};
    VkShaderModuleCreateInfo fmi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof rain_lens_spv,
                                    .pCode = rain_lens_spv};
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &vmi, NULL, &vm) == VK_SUCCESS &&
        vkCreateShaderModule(c->device, &fmi, NULL, &fm) == VK_SUCCESS) {
        VkPipelineShaderStageCreateInfo st[2] = {
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
             .module = vm, .pName = "main"},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
             .module = fm, .pName = "main"}};
        VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                     .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                     .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
                                                     .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f};
        VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                   .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        // colour only: the alpha of the picture (the colour grade's stand-in keeps it at 1) stays as it is
        VkPipelineColorBlendAttachmentState ba = {
            .blendEnable = VK_TRUE, .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
            .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT};
        VkPipelineColorBlendStateCreateInfo bs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                  .attachmentCount = 1, .pAttachments = &ba};
        VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT};
        VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                               .dynamicStateCount = 2, .pDynamicStates = dyn};
        VkPipelineRenderingCreateInfo ri = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                            .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt};
        VkGraphicsPipelineCreateInfo gi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri,
                                           .stageCount = 2, .pStages = st, .pVertexInputState = &vi,
                                           .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
                                           .pMultisampleState = &ms, .pColorBlendState = &bs, .pDynamicState = &dy,
                                           .layout = G.layout};
        if (vkCreateGraphicsPipelines(c->device, VK_NULL_HANDLE, 1, &gi, NULL, &G.pipe[i].p) != VK_SUCCESS)
            G.pipe[i].p = VK_NULL_HANDLE;
    }
    if (vm) vkDestroyShaderModule(c->device, vm, NULL);
    if (fm) vkDestroyShaderModule(c->device, fm, NULL);
    if (!G.pipe[i].p) rt_log("vk: rain on the lens: no pipeline for format %d", (int)fmt);
    return G.pipe[i].p;
}

static void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                        VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da, .oldLayout = old_l,
                               .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static VkImageView view_of(VkCtx *c, VkImage img, VkFormat fmt) {
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView v = VK_NULL_HANDLE;
    return vkCreateImageView(c->device, &vi, NULL, &v) == VK_SUCCESS ? v : VK_NULL_HANDLE;
}

static int ensure_img(VkCtx *c, uint32_t w, uint32_t h, VkFormat fmt) {
    if (G.img && G.w == w && G.h == h && G.fmt == fmt) return 1;
    vk_defer_view(G.view), G.view = VK_NULL_HANDLE;
    vk_defer_image(G.img, G.mem), G.img = VK_NULL_HANDLE;
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt,
                            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &G.img, &G.mem, NULL) != VK_SUCCESS) return G.img = VK_NULL_HANDLE, 0;
    G.view = view_of(c, G.img, fmt);
    G.w = w, G.h = h, G.fmt = fmt;
    return G.view != VK_NULL_HANDLE;
}

void vk_rain_lens_over(VkExec *ex, const VkExecTarget *t) {
    float wet, clock;
    int in_houses;
    if (!t->image || t->level || t->base_layer || t->is3d || t->samples > 1 || !vk_particles_lens(&wet, &clock, &in_houses))
        return;
    VkBuffer drips = vk_particles_drips();
    if (!drips) return;   // the particles' first frame makes it
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init(c);
    VkPipeline p = G.ok ? pipe_for(c, t->format) : VK_NULL_HANDLE;
    // A view of its own, dropped once the GPU is past it: the target can be the colour grade's stand-in
    VkImageView tv = p && ensure_img(c, t->width, t->height, t->format) ? view_of(c, t->image, t->format) : VK_NULL_HANDLE;
    if (!tv) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    vk_exec_barrier(ex);
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, XF = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                FS = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    const VkAccessFlags2 RW = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkProfSpan span = vk_prof_begin(cb, PROF_RAIN_LENS);
    img_barrier(cb, G.img, VK_IMAGE_LAYOUT_UNDEFINED, ALL, 0, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    img_barrier(cb, t->image, VK_IMAGE_LAYOUT_GENERAL, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, XF, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkImageCopy cp = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {t->width, t->height, 1}};
    vkCmdCopyImage(cb, t->image, VK_IMAGE_LAYOUT_GENERAL, G.img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    img_barrier(cb, G.img, VK_IMAGE_LAYOUT_GENERAL, XF, VK_ACCESS_2_TRANSFER_WRITE_BIT, FS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, t->image, VK_IMAGE_LAYOUT_GENERAL, XF, VK_ACCESS_2_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = tv,
                                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {t->width, t->height}},
                          .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    VkViewport vp = {0.0f, 0.0f, (float)t->width, (float)t->height, 0.0f, 1.0f};
    VkRect2D sc = {{0, 0}, {t->width, t->height}};
    vkCmdSetViewportWithCount(cb, 1, &vp);
    vkCmdSetScissorWithCount(cb, 1, &sc);
    VkDescriptorImageInfo ii = {G.samp, G.view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo bi = {drips, 0, 16};
    VkWriteDescriptorSet w[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi}};
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_GRAPHICS, G.layout, 0, 2, w);
    float pc[PC_BYTES / 4] = {(float)t->width, (float)t->height, 1.0f / (float)t->width, 1.0f / (float)t->height,
                              clock, wet, in_houses ? 0.0f : 1.0f};
    vkCmdPushConstants(cb, G.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, PC_BYTES, pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    vk_prof_end(cb, &span, 1);
    img_barrier(cb, t->image, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, ALL, RW);
    vk_defer_view(tv);
    ex->recorded += 14;
    vk_exec_draw_new_cb(ex);
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: rain on the lens over a %ux%u picture (format %d)", t->width, t->height, (int)t->format);
    }
    plat_mutex_unlock(&G.lock);
}

int vk_rain_lens_draw(VkExec *ex, VkFxDraw *d) {
    if (!d->has_fs || !d->fs || !gfx_shader_is_tonemap(d->fs) || ex->pass_ncolor < 1 || !ex->color[0].img) return 0;
    float wet, clock;
    int in_houses;
    if (!vk_particles_lens(&wet, &clock, &in_houses) || vk_dlaa_scales()) return 0;
    return vk_scene_world_tonemap(ex->color[0].width, ex->color[0].height) ? VK_FX_DRAW_PASS_END : 0;
}

void vk_rain_lens_pass_end(VkExec *ex) {
    if (ex->color[0].image) vk_rain_lens_over(ex, &ex->color[0]);
}

void vk_rain_lens_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    if (G.view) vkDestroyImageView(c->device, G.view, NULL), G.view = VK_NULL_HANDLE;
    if (G.img) vmaDestroyImage(c->vma, G.img, G.mem), G.img = VK_NULL_HANDLE;
    for (size_t i = 0; i < sizeof G.pipe / sizeof G.pipe[0]; i++)
        if (G.pipe[i].p) vkDestroyPipeline(c->device, G.pipe[i].p, NULL);
    memset(G.pipe, 0, sizeof G.pipe);
    if (G.samp) vkDestroySampler(c->device, G.samp, NULL), G.samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = 0;
    plat_mutex_unlock(&G.lock);
}
