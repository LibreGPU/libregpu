/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Live-silicon Vulkan Desktop Composition Verification Suite
 * Target: PowerVR BXM-4-64 (Rogue MIPS) via LibreGPU / Mesa PVR Vulkan
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { \
    fprintf(stderr, "  VK FAIL %s -> %d (line %d)\n", #x, _r, __LINE__); return -1; } } while (0)

struct vk_ctx {
    VkInstance inst;
    VkPhysicalDevice gpu;
    VkDevice dev;
    VkQueue queue;
    VkCommandPool pool;
    VkPhysicalDeviceMemoryProperties mprops;
    VkBool32 has_dual_src_blend;
};

static uint32_t find_mem(const struct vk_ctx *c, uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < c->mprops.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (c->mprops.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    return 0;
}

static VkShaderModule load_spv(VkDevice dev, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return VK_NULL_HANDLE; }
    fseek(f, 0, SEEK_END);
    size_t sz = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint32_t *buf = malloc(sz);
    if (!buf || fread(buf, 1, sz, f) != sz) { fclose(f); free(buf); return VK_NULL_HANDLE; }
    fclose(f);
    VkShaderModuleCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sz,
        .pCode = buf,
    };
    VkShaderModule mod = VK_NULL_HANDLE;
    vkCreateShaderModule(dev, &ci, NULL, &mod);
    free(buf);
    return mod;
}

static int ctx_init(struct vk_ctx *c) {
    memset(c, 0, sizeof(*c));
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    CHECK(vkCreateInstance(&ici, NULL, &c->inst));
    uint32_t n = 1;
    CHECK(vkEnumeratePhysicalDevices(c->inst, &n, &c->gpu));
    vkGetPhysicalDeviceMemoryProperties(c->gpu, &c->mprops);
    VkPhysicalDeviceFeatures feats, enabled = { 0 };
    vkGetPhysicalDeviceFeatures(c->gpu, &feats);
    c->has_dual_src_blend = feats.dualSrcBlend;
    enabled.dualSrcBlend = feats.dualSrcBlend;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio,
    };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
        .pEnabledFeatures = &enabled,
    };
    CHECK(vkCreateDevice(c->gpu, &dci, NULL, &c->dev));
    vkGetDeviceQueue(c->dev, 0, 0, &c->queue);
    VkCommandPoolCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = 0,
    };
    CHECK(vkCreateCommandPool(c->dev, &pci, NULL, &c->pool));
    return 0;
}

static void ctx_fini(struct vk_ctx *c) {
    if (c->pool) vkDestroyCommandPool(c->dev, c->pool, NULL);
    if (c->dev) vkDestroyDevice(c->dev, NULL);
    if (c->inst) vkDestroyInstance(c->inst, NULL);
}

static int make_buf(const struct vk_ctx *c, VkDeviceSize sz, VkBufferUsageFlags usage,
                    VkBuffer *buf, VkDeviceMemory *mem, void **mapped) {
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sz, .usage = usage };
    CHECK(vkCreateBuffer(c->dev, &bi, NULL, buf));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(c->dev, *buf, &mr);
    VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = find_mem(c, mr.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
    };
    CHECK(vkAllocateMemory(c->dev, &ai, NULL, mem));
    CHECK(vkBindBufferMemory(c->dev, *buf, *mem, 0));
    if (mapped) CHECK(vkMapMemory(c->dev, *mem, 0, sz, 0, mapped));
    return 0;
}

static int make_img(const struct vk_ctx *c, uint32_t w, uint32_t h, VkFormat fmt,
                    VkImageUsageFlags usage, VkImageAspectFlags aspect,
                    VkImage *img, VkDeviceMemory *mem, VkImageView *view) {
    VkImageCreateInfo ii = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D, .format = fmt,
        .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    CHECK(vkCreateImage(c->dev, &ii, NULL, img));
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(c->dev, *img, &mr);
    VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = find_mem(c, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
    };
    CHECK(vkAllocateMemory(c->dev, &ai, NULL, mem));
    CHECK(vkBindImageMemory(c->dev, *img, *mem, 0));
    if (view) {
        VkImageViewCreateInfo vi = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = *img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
            .subresourceRange = { aspect, 0, 1, 0, 1 },
        };
        CHECK(vkCreateImageView(c->dev, &vi, NULL, view));
    }
    return 0;
}

static int submit_and_wait(const struct vk_ctx *c, VkCommandBuffer cmd) {
    VkFence fence;
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    CHECK(vkCreateFence(c->dev, &fci, NULL, &fence));
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1, .pCommandBuffers = &cmd,
    };
    CHECK(vkQueueSubmit(c->queue, 1, &si, fence));
    VkResult r = vkWaitForFences(c->dev, 1, &fence, VK_TRUE, 5000000000ULL);
    vkDestroyFence(c->dev, fence, NULL);
    if (r != VK_SUCCESS) { fprintf(stderr, "  GPU TIMEOUT/ERR (%d)\n", r); return -1; }
    return 0;
}

static int readback_img_raw(const struct vk_ctx *c, VkImage img, uint32_t w, uint32_t h,
                            uint32_t bpp, VkImageLayout cur_layout, void *out_buf) {
    VkBuffer rb; VkDeviceMemory rbm; void *ptr;
    VkDeviceSize sz = (VkDeviceSize)w * h * bpp;
    if (make_buf(c, sz, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb, &rbm, &ptr))
        return -1;
    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkImageMemoryBarrier b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = cur_layout, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy reg = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { w, h, 1 },
    };
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &reg);
    CHECK(vkEndCommandBuffer(cmd));
    int rc = submit_and_wait(c, cmd);
    if (rc == 0) memcpy(out_buf, ptr, (size_t)sz);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, rb, NULL);
    vkFreeMemory(c->dev, rbm, NULL);
    return rc;
}

static int readback_img(const struct vk_ctx *c, VkImage img, uint32_t w, uint32_t h,
                        VkImageLayout cur_layout, uint8_t *out_rgba) {
    return readback_img_raw(c, img, w, h, 4, cur_layout, out_rgba);
}

static int px_near(const uint8_t *rgba, uint32_t w, uint32_t x, uint32_t y,
                   int er, int eg, int eb, int tol, const char *tag) {
    const uint8_t *p = rgba + (y * w + x) * 4;
    if (abs((int)p[0] - er) > tol || abs((int)p[1] - eg) > tol || abs((int)p[2] - eb) > tol) {
        fprintf(stderr, "  %s px(%u,%u) got (%u,%u,%u) exp (%d,%d,%d) tol=%d\n",
                tag, x, y, p[0], p[1], p[2], er, eg, eb, tol);
        return -1;
    }
    return 0;
}

/*
 * C01_PORTER_DUFF_OVER_DAMAGE:
 * Clear blue (0,0,255) -> blend translucent red (alpha=0.5) -> (128,0,128) ->
 * apply green damage-rect scissor update on [32..95, 32..95] only.
 */
static int test_c01_porter_duff_damage(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage ci; VkDeviceMemory cm; VkImageView cv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv))
        return -1;

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp,
    };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));

    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &cv,
        .width = W, .height = H, .layers = 1,
    };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tri.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/tri.frag.spv");
    if (!vs || !fs) return -1;

    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));

    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 28, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = {
        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12 },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0, 1 };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkDynamicState dyn_sc = VK_DYNAMIC_STATE_SCISSOR;
    VkPipelineDynamicStateCreateInfo dyn = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 1, .pDynamicStates = &dyn_sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1,
    };
    VkPipelineColorBlendAttachmentState cba = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = 0xF,
    };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .pDynamicState = &dyn, .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    /* Quad 0 (verts 0..5): translucent red (alpha=0.5). Quad 1 (verts 6..11): opaque green. */
    const float verts[] = {
        -1,-1,0, 1,0,0,0.5f,  1,-1,0, 1,0,0,0.5f,  1,1,0, 1,0,0,0.5f,
        -1,-1,0, 1,0,0,0.5f,  1, 1,0, 1,0,0,0.5f, -1,1,0, 1,0,0,0.5f,
        -1,-1,0, 0,1,0,1.0f,  1,-1,0, 0,1,0,1.0f,  1,1,0, 0,1,0,1.0f,
        -1,-1,0, 0,1,0,1.0f,  1, 1,0, 0,1,0,1.0f, -1,1,0, 0,1,0,1.0f,
    };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr))
        return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkClearValue clear = { .color = {{ 0.0f, 0.0f, 1.0f, 1.0f }} };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {W, H}},
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);

    VkRect2D full_sc = { {0, 0}, {W, H} };
    vkCmdSetScissor(cmd, 0, 1, &full_sc);
    vkCmdDraw(cmd, 6, 1, 0, 0);

    VkRect2D dmg_sc = { {32, 32}, {64, 64} };
    vkCmdSetScissor(cmd, 0, 1, &dmg_sc);
    vkCmdDraw(cmd, 6, 1, 6, 0);

    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) {
        rc |= px_near(rgba, W, 64, 64, 0, 255, 0, 2, "C01_INSIDE_CENTER");
        rc |= px_near(rgba, W, 33, 33, 0, 255, 0, 2, "C01_INSIDE_TL");
        rc |= px_near(rgba, W, 94, 94, 0, 255, 0, 2, "C01_INSIDE_BR");
        rc |= px_near(rgba, W, 16, 16, 128, 0, 128, 4, "C01_OUTSIDE_TL");
        rc |= px_near(rgba, W, 112, 112, 128, 0, 128, 4, "C01_OUTSIDE_BR");
        rc |= px_near(rgba, W, 16, 64, 128, 0, 128, 4, "C01_OUTSIDE_L");
        rc |= px_near(rgba, W, 112, 64, 128, 0, 128, 4, "C01_OUTSIDE_R");
    }
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    return rc;
}

/*
 * C02_HIDPI_FRACTIONAL_SCALE:
 * 4x4 source texture bilinearly scaled to 128x128; verifies smooth interpolated
 * center pixel and accurate corner samples.
 */
static int test_c02_hidpi_scale(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage ci, ti; VkDeviceMemory cm, tm; VkImageView cv, tv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv))
        return -1;
    if (make_img(c, 4, 4, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &ti, &tm, &tv))
        return -1;

    VkBuffer sb; VkDeviceMemory smem; uint8_t *sp_ptr;
    if (make_buf(c, 4 * 4 * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &smem, (void **)&sp_ptr))
        return -1;
    for (uint32_t y = 0; y < 4; y++) {
        for (uint32_t x = 0; x < 4; x++) {
            uint8_t *p = sp_ptr + (y * 4 + x) * 4;
            p[0] = (x < 2) ? 255 : 0;
            p[1] = (y >= 2) ? 255 : 0;
            p[2] = (x >= 2) ? 255 : 0;
            p[3] = 255;
        }
    }

    VkSampler samp;
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    CHECK(vkCreateSampler(c->dev, &sci, NULL, &samp));

    VkDescriptorSetLayoutBinding bind = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &bind,
    };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, &ds));
    VkDescriptorImageInfo dii = { samp, tv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wds = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = ds, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii,
    };
    vkUpdateDescriptorSets(c->dev, 1, &wds, 0, NULL);

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp,
    };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &cv,
        .width = W, .height = H, .layers = 1,
    };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tex.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/tex.frag.spv");
    if (!vs || !fs) return -1;
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 16, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = {
        { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32_SFLOAT, 8 },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0, 1 };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    const float verts[] = {
        -1,-1,0,0,  1,-1,1,0,  1,1,1,1,
        -1,-1,0,0,  1, 1,1,1, -1,1,0,1,
    };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr))
        return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image = ti, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b1);
    VkBufferImageCopy reg = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { 4, 4, 1 },
    };
    vkCmdCopyBufferToImage(cmd, sb, ti, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    VkImageMemoryBarrier b2 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .image = ti, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b2);

    VkClearValue clear = { .color = {{ 0, 0, 0, 1 }} };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {W, H}},
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) {
        rc |= px_near(rgba, W, 16, 16, 255, 0, 0, 2, "C02_CORNER_TL");
        rc |= px_near(rgba, W, 112, 16, 0, 0, 255, 2, "C02_CORNER_TR");
        rc |= px_near(rgba, W, 16, 112, 255, 255, 0, 2, "C02_CORNER_BL");
        rc |= px_near(rgba, W, 112, 112, 0, 255, 255, 2, "C02_CORNER_BR");
        /* Center pixel (64,64) sits at u=v=64.5/128 -> bilinear mix of all 4 quadrants */
        rc |= px_near(rgba, W, 64, 64, 124, 132, 132, 8, "C02_BILINEAR_CENTER");
    }
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyBuffer(c->dev, sb, NULL); vkFreeMemory(c->dev, smem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyDescriptorPool(c->dev, dp, NULL); vkDestroyDescriptorSetLayout(c->dev, dsl, NULL);
    vkDestroySampler(c->dev, samp, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    vkDestroyImageView(c->dev, tv, NULL); vkDestroyImage(c->dev, ti, NULL); vkFreeMemory(c->dev, tm, NULL);
    return rc;
}

/*
 * C03_ROTATION_90_180_270:
 * 2x2 asymmetric colored quad (TL=R, TR=G, BL=B, BR=Y) rendered with 90, 180,
 * and 270 degree CW rotated UVs; verifies all 4 corners for each orientation.
 */
static int test_c03_rotation_90_180_270(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage ci, ti; VkDeviceMemory cm, tm; VkImageView cv, tv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv))
        return -1;
    if (make_img(c, 2, 2, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &ti, &tm, &tv))
        return -1;

    VkBuffer sb; VkDeviceMemory smem; uint8_t *sp_ptr;
    if (make_buf(c, 16, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &smem, (void **)&sp_ptr))
        return -1;
    /* (0,0)=Red, (1,0)=Green, (0,1)=Blue, (1,1)=Yellow */
    const uint8_t texels[16] = {
        255, 0, 0, 255,    0, 255, 0, 255,
        0, 0, 255, 255,    255, 255, 0, 255,
    };
    memcpy(sp_ptr, texels, 16);

    VkSampler samp;
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    CHECK(vkCreateSampler(c->dev, &sci, NULL, &samp));

    VkDescriptorSetLayoutBinding bind = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &bind,
    };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, &ds));
    VkDescriptorImageInfo dii = { samp, tv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wds = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = ds, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii,
    };
    vkUpdateDescriptorSets(c->dev, 1, &wds, 0, NULL);

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp,
    };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &cv,
        .width = W, .height = H, .layers = 1,
    };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tex.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/tex.frag.spv");
    if (!vs || !fs) return -1;
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 16, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = {
        { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32_SFLOAT, 8 },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0, 1 };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    /* Three 6-vertex quads: [0]=90 CW, [1]=180, [2]=270 CW */
    struct rot_case {
        const char *name;
        float uv_tl[2], uv_tr[2], uv_br[2], uv_bl[2];
        int exp_tl[3], exp_tr[3], exp_bl[3], exp_br[3];
    };
    const struct rot_case cases[3] = {
        {
            "C03_ROT90",
            {0, 1}, {0, 0}, {1, 0}, {1, 1},
            {0, 0, 255}, {255, 0, 0}, {255, 255, 0}, {0, 255, 0},
        },
        {
            "C03_ROT180",
            {1, 1}, {0, 1}, {0, 0}, {1, 0},
            {255, 255, 0}, {0, 0, 255}, {0, 255, 0}, {255, 0, 0},
        },
        {
            "C03_ROT270",
            {1, 0}, {1, 1}, {0, 1}, {0, 0},
            {0, 255, 0}, {255, 255, 0}, {255, 0, 0}, {0, 0, 255},
        },
    };

    VkBuffer vbuf; VkDeviceMemory vmem; float *vp_ptr;
    if (make_buf(c, sizeof(float) * 24, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, (void **)&vp_ptr))
        return -1;

    /* Upload 2x2 source texture once */
    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image = ti, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b1);
    VkBufferImageCopy reg = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { 2, 2, 1 },
    };
    vkCmdCopyBufferToImage(cmd, sb, ti, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    VkImageMemoryBarrier b2 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .image = ti, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b2);
    CHECK(vkEndCommandBuffer(cmd));
    int rc = submit_and_wait(c, cmd);

    uint8_t *rgba = malloc(W * H * 4);
    for (int k = 0; k < 3 && rc == 0; k++) {
        const struct rot_case *rcase = &cases[k];
        float q[24] = {
            -1, -1, rcase->uv_tl[0], rcase->uv_tl[1],
             1, -1, rcase->uv_tr[0], rcase->uv_tr[1],
             1,  1, rcase->uv_br[0], rcase->uv_br[1],
            -1, -1, rcase->uv_tl[0], rcase->uv_tl[1],
             1,  1, rcase->uv_br[0], rcase->uv_br[1],
            -1,  1, rcase->uv_bl[0], rcase->uv_bl[1],
        };
        memcpy(vp_ptr, q, sizeof(q));

        CHECK(vkResetCommandBuffer(cmd, 0));
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        VkClearValue clear = { .color = {{ 0, 0, 0, 1 }} };
        VkRenderPassBeginInfo rpbi = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {W, H}},
            .clearValueCount = 1, .pClearValues = &clear,
        };
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
        vkCmdDraw(cmd, 6, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
        CHECK(vkEndCommandBuffer(cmd));

        rc = submit_and_wait(c, cmd);
        if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
        if (rc == 0) {
            rc |= px_near(rgba, W, 32, 32, rcase->exp_tl[0], rcase->exp_tl[1], rcase->exp_tl[2], 2, rcase->name);
            rc |= px_near(rgba, W, 96, 32, rcase->exp_tr[0], rcase->exp_tr[1], rcase->exp_tr[2], 2, rcase->name);
            rc |= px_near(rgba, W, 32, 96, rcase->exp_bl[0], rcase->exp_bl[1], rcase->exp_bl[2], 2, rcase->name);
            rc |= px_near(rgba, W, 96, 96, rcase->exp_br[0], rcase->exp_br[1], rcase->exp_br[2], 2, rcase->name);
        }
    }

    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyBuffer(c->dev, sb, NULL); vkFreeMemory(c->dev, smem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyDescriptorPool(c->dev, dp, NULL); vkDestroyDescriptorSetLayout(c->dev, dsl, NULL);
    vkDestroySampler(c->dev, samp, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    vkDestroyImageView(c->dev, tv, NULL); vkDestroyImage(c->dev, ti, NULL); vkFreeMemory(c->dev, tm, NULL);
    return rc;
}

/*
 * C04_SRGB_LINEAR_BLEND:
 * Renders into VK_FORMAT_R8G8B8A8_SRGB: clears black, draws white at alpha=0.5.
 * Linear blend yields 0.5; hardware sRGB encode MUST produce ~188 (within +/-3),
 * NOT linear 128.
 */
static int test_c04_srgb_linear_blend(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage ci; VkDeviceMemory cm; VkImageView cv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_SRGB,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv))
        return -1;

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_SRGB, .samples = 1,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp,
    };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &cv,
        .width = W, .height = H, .layers = 1,
    };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tri.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/comp_srgb.frag.spv");
    if (!vs || !fs) return -1;
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));

    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 28, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = {
        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12 },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0, 1 };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1,
    };
    VkPipelineColorBlendAttachmentState cba = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = 0xF,
    };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    const float verts[] = {
        -1,-1,0, 1,1,1,0.5f,  1,-1,0, 1,1,1,0.5f,  1,1,0, 1,1,1,0.5f,
        -1,-1,0, 1,1,1,0.5f,  1, 1,0, 1,1,1,0.5f, -1,1,0, 1,1,1,0.5f,
    };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr))
        return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkClearValue clear = { .color = {{ 0.0f, 0.0f, 0.0f, 1.0f }} };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {W, H}},
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) rc = px_near(rgba, W, 64, 64, 188, 188, 188, 3, "C04_SRGB_ENCODE");
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    return rc;
}

/*
 * C05_YUV_NV12_TO_RGB:
 * Two-plane NV12 (4x4 R8_UNORM Y plane + 2x2 R8G8_UNORM UV plane) sampled in
 * comp_yuv_nv12.frag with BT.709 matrix, verifying Red, Green, White, and Blue
 * quadrants within +/-4.
 */
static int test_c05_yuv_nv12_to_rgb(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage ci, yi, uvi;
    VkDeviceMemory cm, ym, uvm;
    VkImageView cv, yv, uvv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv))
        return -1;
    if (make_img(c, 4, 4, VK_FORMAT_R8_UNORM,
                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &yi, &ym, &yv))
        return -1;
    if (make_img(c, 2, 2, VK_FORMAT_R8G8_UNORM,
                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &uvi, &uvm, &uvv))
        return -1;

    /* BT.709 limited-range NV12 quadrants:
     * TL = Red   (Y=63,  Cb=102, Cr=240)
     * TR = Green (Y=173, Cb=42,  Cr=26)
     * BL = White (Y=235, Cb=128, Cr=128)
     * BR = Blue  (Y=32,  Cb=240, Cr=118)
     */
    const uint8_t y_plane[16] = {
         63,  63, 173, 173,
         63,  63, 173, 173,
        235, 235,  32,  32,
        235, 235,  32,  32,
    };
    const uint8_t uv_plane[8] = {
        102, 240,   42,  26,
        128, 128,  240, 118,
    };

    VkBuffer sby, sbuv; VkDeviceMemory smy, smuv; void *py, *puv;
    if (make_buf(c, sizeof(y_plane), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sby, &smy, &py)) return -1;
    if (make_buf(c, sizeof(uv_plane), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sbuv, &smuv, &puv)) return -1;
    memcpy(py, y_plane, sizeof(y_plane));
    memcpy(puv, uv_plane, sizeof(uv_plane));

    VkSampler samp;
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    CHECK(vkCreateSampler(c->dev, &sci, NULL, &samp));

    VkDescriptorSetLayoutBinding binds[2] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2, .pBindings = binds,
    };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, &ds));
    VkDescriptorImageInfo diis[2] = {
        { samp, yv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { samp, uvv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
    };
    VkWriteDescriptorSet ws[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &diis[0] },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &diis[1] },
    };
    vkUpdateDescriptorSets(c->dev, 2, ws, 0, NULL);

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp,
    };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &cv,
        .width = W, .height = H, .layers = 1,
    };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tex.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/comp_yuv_nv12.frag.spv");
    if (!vs || !fs) return -1;
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 16, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = {
        { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32_SFLOAT, 8 },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0, 1 };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    const float verts[] = {
        -1,-1,0,0,  1,-1,1,0,  1,1,1,1,
        -1,-1,0,0,  1, 1,1,1, -1,1,0,1,
    };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr))
        return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));

    VkImageMemoryBarrier pre[2] = {
        { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .image = yi, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } },
        { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .image = uvi, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 2, pre);

    VkBufferImageCopy reg_y = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { 4, 4, 1 } };
    VkBufferImageCopy reg_uv = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { 2, 2, 1 } };
    vkCmdCopyBufferToImage(cmd, sby, yi, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg_y);
    vkCmdCopyBufferToImage(cmd, sbuv, uvi, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg_uv);

    VkImageMemoryBarrier post[2] = {
        { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, .image = yi, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } },
        { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, .image = uvi, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 2, post);

    VkClearValue clear = { .color = {{ 0, 0, 0, 1 }} };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {W, H}},
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) {
        rc |= px_near(rgba, W, 32, 32, 255, 0, 0, 4, "C05_NV12_RED");
        rc |= px_near(rgba, W, 96, 32, 0, 255, 0, 4, "C05_NV12_GREEN");
        rc |= px_near(rgba, W, 32, 96, 255, 255, 255, 4, "C05_NV12_WHITE");
        rc |= px_near(rgba, W, 96, 96, 0, 0, 255, 4, "C05_NV12_BLUE");
    }
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyBuffer(c->dev, sby, NULL); vkFreeMemory(c->dev, smy, NULL);
    vkDestroyBuffer(c->dev, sbuv, NULL); vkFreeMemory(c->dev, smuv, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyDescriptorPool(c->dev, dp, NULL); vkDestroyDescriptorSetLayout(c->dev, dsl, NULL);
    vkDestroySampler(c->dev, samp, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    vkDestroyImageView(c->dev, yv, NULL); vkDestroyImage(c->dev, yi, NULL); vkFreeMemory(c->dev, ym, NULL);
    vkDestroyImageView(c->dev, uvv, NULL); vkDestroyImage(c->dev, uvi, NULL); vkFreeMemory(c->dev, uvm, NULL);
    return rc;
}

/* Helper: single 65536-element CDM compute dispatch with iteration-dependent seed */
static int run_cdm_dispatch(const struct vk_ctx *c, uint32_t seed) {
    const uint32_t N = 65536;
    VkBuffer ba, bb, bc; VkDeviceMemory ma, mb, mc;
    uint32_t *pa, *pb, *pc;
    if (make_buf(c, N * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &ba, &ma, (void **)&pa)) return -1;
    if (make_buf(c, N * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &bb, &mb, (void **)&pb)) return -1;
    if (make_buf(c, N * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &bc, &mc, (void **)&pc)) return -1;
    for (uint32_t i = 0; i < N; i++) {
        pa[i] = i + seed * 19u + 7u;
        pb[i] = i * 5u + seed * 31u + 13u;
        pc[i] = 0xDEADBEEFu;
    }

    VkDescriptorSetLayoutBinding binds[3] = {
        { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 3, .pBindings = binds,
    };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkShaderModule sm = load_spv(c->dev, "/tmp/comp_vec.spv");
    if (!sm) return -1;
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" },
        .layout = pl,
    };
    VkPipeline pipe;
    CHECK(vkCreateComputePipelines(c->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, &ds));
    VkDescriptorBufferInfo dbis[3] = { {ba, 0, N * 4}, {bb, 0, N * 4}, {bc, 0, N * 4} };
    VkWriteDescriptorSet ws[3] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[0] },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[1] },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[2] },
    };
    vkUpdateDescriptorSets(c->dev, 3, ws, 0, NULL);

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, N / 64, 1, 1);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    int errs = 0;
    if (rc == 0) {
        for (uint32_t i = 0; i < N; i++) {
            uint32_t exp = pa[i] * 3u + pb[i];
            if (pc[i] != exp) {
                if (errs < 3)
                    fprintf(stderr, "  C06_CDM(seed=%u) mismatch[%u]: got 0x%x exp 0x%x\n",
                            seed, i, pc[i], exp);
                errs++;
            }
        }
    }
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyDescriptorPool(c->dev, dp, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL);
    vkDestroyShaderModule(c->dev, sm, NULL);
    vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyDescriptorSetLayout(c->dev, dsl, NULL);
    vkDestroyBuffer(c->dev, ba, NULL); vkFreeMemory(c->dev, ma, NULL);
    vkDestroyBuffer(c->dev, bb, NULL); vkFreeMemory(c->dev, mb, NULL);
    vkDestroyBuffer(c->dev, bc, NULL); vkFreeMemory(c->dev, mc, NULL);
    return (rc == 0 && errs == 0) ? 0 : -1;
}

/*
 * C06_COMPOSITOR_UNDER_LOAD:
 * 10 iterations interleaving a 65536-element CDM compute dispatch with a
 * Porter-Duff composited 3D frame, verifying zero corruption on both engines.
 */
static int test_c06_compositor_under_load(const struct vk_ctx *c) {
    for (uint32_t iter = 0; iter < 10; iter++) {
        if (run_cdm_dispatch(c, iter) != 0) {
            fprintf(stderr, "  C06_LOAD compute failed at iter %u\n", iter);
            return -1;
        }
        if (test_c01_porter_duff_damage(c) != 0) {
            fprintf(stderr, "  C06_LOAD compositor failed at iter %u\n", iter);
            return -1;
        }
    }
    return 0;
}

/*
 * C07_SUBPIXEL_GLYPH_BLEND:
 * Subpixel LCD font rendering across RGB, BGR, VRGB, VBGR subpixel orders.
 * Uses hardware dualSrcBlend (SRC1_COLOR / ONE_MINUS_SRC1_COLOR) when
 * advertised by vkGetPhysicalDeviceFeatures, or explicit shader blend fallback.
 */
static int test_c07_subpixel_glyph_blend(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage ci, ti; VkDeviceMemory cm, tm; VkImageView cv, tv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv))
        return -1;
    if (make_img(c, 2, 2, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &ti, &tm, &tv))
        return -1;

    printf("    [C07] subpixel blend path: %s\n",
           c->has_dual_src_blend ? "dualSrcBlend HW" : "shader fallback");

    /* 2x2 subpixel glyph coverage mask:
     * (0,0) = (255,128,0)   left edge
     * (1,0) = (0,128,255)   right edge
     * (0,1) = (255,255,255) interior
     * (1,1) = (0,0,0)       outside
     */
    const uint8_t mask_texels[16] = {
        255, 128,   0, 255,     0, 128, 255, 255,
        255, 255, 255, 255,     0,   0,   0, 255,
    };
    VkBuffer sb; VkDeviceMemory smem; void *sp_ptr;
    if (make_buf(c, sizeof(mask_texels), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &smem, &sp_ptr))
        return -1;
    memcpy(sp_ptr, mask_texels, sizeof(mask_texels));

    VkSampler samp;
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    CHECK(vkCreateSampler(c->dev, &sci, NULL, &samp));

    VkDescriptorSetLayoutBinding bind = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &bind,
    };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPushConstantRange pcr = { .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT, .offset = 0, .size = sizeof(uint32_t) };
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr,
    };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, &ds));
    VkDescriptorImageInfo dii = { samp, tv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wds = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = ds, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii,
    };
    vkUpdateDescriptorSets(c->dev, 1, &wds, 0, NULL);

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp,
    };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &cv,
        .width = W, .height = H, .layers = 1,
    };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tex.vert.spv");
    VkShaderModule fs = load_spv(c->dev, c->has_dual_src_blend
                                 ? "/tmp/comp_subpixel_dual.frag.spv"
                                 : "/tmp/comp_subpixel_fallback.frag.spv");
    if (!vs || !fs) return -1;

    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 16, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = {
        { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32_SFLOAT, 8 },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0, 1 };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    if (c->has_dual_src_blend) {
        cba.blendEnable = VK_TRUE;
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC1_COLOR;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
        cba.colorBlendOp = VK_BLEND_OP_ADD;
        cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        cba.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    const float verts[] = {
        -1,-1,0,0,  1,-1,1,0,  1,1,1,1,
        -1,-1,0,0,  1, 1,1,1, -1,1,0,1,
    };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr))
        return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image = ti, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b1);
    VkBufferImageCopy reg = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { 2, 2, 1 },
    };
    vkCmdCopyBufferToImage(cmd, sb, ti, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    VkImageMemoryBarrier b2 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .image = ti, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b2);
    CHECK(vkEndCommandBuffer(cmd));
    int rc = submit_and_wait(c, cmd);

    struct subpixel_case {
        uint32_t order;
        const char *tag;
        int exp_tl[3];
        int exp_tr[3];
    };
    const struct subpixel_case cases[4] = {
        { 0, "C07_RGB",  {255, 128,   0}, {  0, 128, 255} },
        { 1, "C07_BGR",  {  0, 128, 255}, {255, 128,   0} },
        { 2, "C07_VRGB", {255, 128,   0}, {255, 255, 255} },
        { 3, "C07_VBGR", {  0, 128, 255}, {255, 255, 255} },
    };

    uint8_t *rgba = malloc(W * H * 4);
    for (int k = 0; k < 4 && rc == 0; k++) {
        CHECK(vkResetCommandBuffer(cmd, 0));
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        VkClearValue clear = { .color = {{ 0.0f, 0.0f, 0.0f, 1.0f }} };
        VkRenderPassBeginInfo rpbi = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {W, H}},
            .clearValueCount = 1, .pClearValues = &clear,
        };
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
        vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(uint32_t), &cases[k].order);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
        vkCmdDraw(cmd, 6, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
        CHECK(vkEndCommandBuffer(cmd));

        rc = submit_and_wait(c, cmd);
        if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
        if (rc == 0) {
            rc |= px_near(rgba, W, 32, 32, cases[k].exp_tl[0], cases[k].exp_tl[1], cases[k].exp_tl[2], 3, cases[k].tag);
            rc |= px_near(rgba, W, 96, 32, cases[k].exp_tr[0], cases[k].exp_tr[1], cases[k].exp_tr[2], 3, cases[k].tag);
            rc |= px_near(rgba, W, 96, 96, 0, 0, 0, 2, cases[k].tag);
        }
    }

    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyBuffer(c->dev, sb, NULL); vkFreeMemory(c->dev, smem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyDescriptorPool(c->dev, dp, NULL); vkDestroyDescriptorSetLayout(c->dev, dsl, NULL);
    vkDestroySampler(c->dev, samp, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    vkDestroyImageView(c->dev, tv, NULL); vkDestroyImage(c->dev, ti, NULL); vkFreeMemory(c->dev, tm, NULL);
    return rc;
}

static float f16_to_f32(uint16_t h) {
    uint32_t sign = (uint32_t)(h >> 15) << 31;
    uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x3FFu;
    uint32_t f;
    if (exp == 0) {
        if (mant == 0) {
            f = sign;
        } else {
            exp = 1;
            while ((mant & 0x400u) == 0) { mant <<= 1; exp--; }
            mant &= 0x3FFu;
            f = sign | ((exp + 112u) << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        f = sign | 0x7F800000u | (mant << 13);
    } else {
        f = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float out;
    memcpy(&out, &f, sizeof(out));
    return out;
}

/*
 * C08_HDR_10BIT_3DLUT:
 * 10-bit A2B10G10R10_UNORM_PACK32 (or R16G16B16A16_SFLOAT fallback) render
 * target + 2x2x2 VK_IMAGE_TYPE_3D linear LUT (warm night-light scaling blue
 * channel to 50%).
 */
static int test_c08_hdr_10bit_3dlut(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(c->gpu, VK_FORMAT_A2B10G10R10_UNORM_PACK32, &fp);
    VkFormatFeatureFlags need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    int use_10bit = ((fp.optimalTilingFeatures & need) == need);
    VkFormat rt_fmt = use_10bit ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : VK_FORMAT_R16G16B16A16_SFLOAT;
    uint32_t rt_bpp = use_10bit ? 4 : 8;
    printf("    [C08] HDR RT format: %s\n",
           use_10bit ? "A2B10G10R10_UNORM_PACK32" : "R16G16B16A16_SFLOAT");

    VkImage ci; VkDeviceMemory cm; VkImageView cv;
    if (make_img(c, W, H, rt_fmt,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv))
        return -1;

    /* Create 2x2x2 3D LUT image */
    VkImage lut_img; VkDeviceMemory lut_mem; VkImageView lut_view;
    VkImageCreateInfo ii3d = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_3D, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { 2, 2, 2 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    CHECK(vkCreateImage(c->dev, &ii3d, NULL, &lut_img));
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(c->dev, lut_img, &mr);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = find_mem(c, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
    };
    CHECK(vkAllocateMemory(c->dev, &mai, NULL, &lut_mem));
    CHECK(vkBindImageMemory(c->dev, lut_img, lut_mem, 0));
    VkImageViewCreateInfo vi3d = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = lut_img, .viewType = VK_IMAGE_VIEW_TYPE_3D, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    CHECK(vkCreateImageView(c->dev, &vi3d, NULL, &lut_view));

    /* Night-light 3D LUT: R'=R, G'=G, B'=0.5*B */
    uint8_t lut_data[2 * 2 * 2 * 4];
    for (uint32_t z = 0; z < 2; z++) {
        for (uint32_t y = 0; y < 2; y++) {
            for (uint32_t x = 0; x < 2; x++) {
                uint8_t *p = lut_data + (z * 4 + y * 2 + x) * 4;
                p[0] = x ? 255 : 0;
                p[1] = y ? 255 : 0;
                p[2] = z ? 128 : 0;
                p[3] = 255;
            }
        }
    }
    VkBuffer sb; VkDeviceMemory smem; void *sp_ptr;
    if (make_buf(c, sizeof(lut_data), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &smem, &sp_ptr))
        return -1;
    memcpy(sp_ptr, lut_data, sizeof(lut_data));

    VkSampler samp;
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    CHECK(vkCreateSampler(c->dev, &sci, NULL, &samp));

    VkDescriptorSetLayoutBinding bind = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &bind,
    };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, &ds));
    VkDescriptorImageInfo dii = { samp, lut_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wds = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = ds, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii,
    };
    vkUpdateDescriptorSets(c->dev, 1, &wds, 0, NULL);

    VkAttachmentDescription att = {
        .format = rt_fmt, .samples = 1,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp,
    };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &cv,
        .width = W, .height = H, .layers = 1,
    };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tri.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/comp_3dlut.frag.spv");
    if (!vs || !fs) return -1;
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 28, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = {
        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12 },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)W, (float)H, 0, 1 };
    VkRect2D sc = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .layout = pl, .renderPass = rp,
    };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    /* Left half: white (1,1,1) -> LUT (1.0, 1.0, 0.502).
     * Right half: mid-grey (0.5,0.5,0.5) -> trilinear LUT (0.5, 0.5, 0.251). */
    const float verts[] = {
        -1,-1,0, 1,1,1,1,          0,-1,0, 1,1,1,1,          0,1,0, 1,1,1,1,
        -1,-1,0, 1,1,1,1,          0, 1,0, 1,1,1,1,         -1,1,0, 1,1,1,1,
         0,-1,0, 0.5f,0.5f,0.5f,1, 1,-1,0, 0.5f,0.5f,0.5f,1, 1,1,0, 0.5f,0.5f,0.5f,1,
         0,-1,0, 0.5f,0.5f,0.5f,1, 1, 1,0, 0.5f,0.5f,0.5f,1, 0,1,0, 0.5f,0.5f,0.5f,1,
    };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr))
        return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image = lut_img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b1);
    VkBufferImageCopy reg = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { 2, 2, 2 },
    };
    vkCmdCopyBufferToImage(cmd, sb, lut_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    VkImageMemoryBarrier b2 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .image = lut_img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b2);

    VkClearValue clear = { .color = {{ 0, 0, 0, 1 }} };
    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {W, H}},
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdDraw(cmd, 12, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *raw = malloc((size_t)W * H * rt_bpp);
    if (rc == 0) rc = readback_img_raw(c, ci, W, H, rt_bpp, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, raw);
    if (rc == 0) {
        const uint32_t pts[2][2] = { {32, 64}, {96, 64} };
        const float exp[2][3] = { {1.0f, 1.0f, 0.502f}, {0.5f, 0.5f, 0.251f} };
        for (int i = 0; i < 2; i++) {
            float r, g, b;
            size_t idx = (size_t)pts[i][1] * W + pts[i][0];
            if (use_10bit) {
                uint32_t v;
                memcpy(&v, raw + idx * 4, 4);
                r = (float)(v & 0x3FFu) / 1023.0f;
                g = (float)((v >> 10) & 0x3FFu) / 1023.0f;
                b = (float)((v >> 20) & 0x3FFu) / 1023.0f;
            } else {
                uint16_t h[4];
                memcpy(h, raw + idx * 8, 8);
                r = f16_to_f32(h[0]);
                g = f16_to_f32(h[1]);
                b = f16_to_f32(h[2]);
            }
            if (fabsf(r - exp[i][0]) > 0.025f ||
                fabsf(g - exp[i][1]) > 0.025f ||
                fabsf(b - exp[i][2]) > 0.025f) {
                fprintf(stderr, "  C08_3DLUT px(%u,%u) got (%.3f,%.3f,%.3f) exp (%.3f,%.3f,%.3f)\n",
                        pts[i][0], pts[i][1], r, g, b, exp[i][0], exp[i][1], exp[i][2]);
                rc = -1;
            }
        }
    }
    free(raw);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyBuffer(c->dev, sb, NULL); vkFreeMemory(c->dev, smem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyDescriptorPool(c->dev, dp, NULL); vkDestroyDescriptorSetLayout(c->dev, dsl, NULL);
    vkDestroySampler(c->dev, samp, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    vkDestroyImageView(c->dev, lut_view, NULL); vkDestroyImage(c->dev, lut_img, NULL); vkFreeMemory(c->dev, lut_mem, NULL);
    return rc;
}

/*
 * C09_KAWASE_BLUR_2PASS:
 * 2-pass Kawase bilinear downsample (128x128 -> 64x64) + upsample (64x64 -> 128x128)
 * backdrop blur of a bright white center square [32..95, 32..95] on black.
 */
static int test_c09_kawase_blur_2pass(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128, HW = 64, HH = 64;
    VkImage img_src, img_half, img_dst;
    VkDeviceMemory m_src, m_half, m_dst;
    VkImageView v_src, v_half, v_dst;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &img_src, &m_src, &v_src))
        return -1;
    if (make_img(c, HW, HH, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &img_half, &m_half, &v_half))
        return -1;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT, &img_dst, &m_dst, &v_dst))
        return -1;

    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref,
    };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp,
    };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));

    VkFramebuffer fb_src, fb_half, fb_dst;
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .layers = 1,
    };
    fbci.pAttachments = &v_src;  fbci.width = W;  fbci.height = H;  CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb_src));
    fbci.pAttachments = &v_half; fbci.width = HW; fbci.height = HH; CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb_half));
    fbci.pAttachments = &v_dst;  fbci.width = W;  fbci.height = H;  CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb_dst));

    /* Pipeline A: draw white center square into img_src */
    VkShaderModule tri_vs = load_spv(c->dev, "/tmp/tri.vert.spv");
    VkShaderModule tri_fs = load_spv(c->dev, "/tmp/tri.frag.spv");
    VkShaderModule tex_vs = load_spv(c->dev, "/tmp/tex.vert.spv");
    VkShaderModule kaw_fs = load_spv(c->dev, "/tmp/comp_kawase.frag.spv");
    if (!tri_vs || !tri_fs || !tex_vs || !kaw_fs) return -1;

    VkPipelineLayout pl_tri;
    VkPipelineLayoutCreateInfo plci_tri = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    CHECK(vkCreatePipelineLayout(c->dev, &plci_tri, NULL, &pl_tri));

    VkPipelineShaderStageCreateInfo st_tri[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = tri_vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = tri_fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb_tri = { 0, 28, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va_tri[2] = {
        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12 },
    };
    VkPipelineVertexInputStateCreateInfo vi_tri = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb_tri,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va_tri,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp_full = { 0, 0, (float)W, (float)H, 0, 1 };
    VkRect2D sc_full = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps_dyn = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp_full, .scissorCount = 1, .pScissors = &sc_full,
    };
    VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2, .pDynamicStates = dyn_states,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci_tri = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = st_tri, .pVertexInputState = &vi_tri, .pInputAssemblyState = &ia,
        .pViewportState = &vps_dyn, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .pDynamicState = &dyn, .layout = pl_tri, .renderPass = rp,
    };
    VkPipeline pipe_tri;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci_tri, NULL, &pipe_tri));

    /* Pipeline B: Kawase blur with linear sampler + push constants */
    VkSampler samp;
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    CHECK(vkCreateSampler(c->dev, &sci, NULL, &samp));

    VkDescriptorSetLayoutBinding bind = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &bind,
    };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPushConstantRange pcr = { .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT, .offset = 0, .size = 12 };
    VkPipelineLayout pl_kaw;
    VkPipelineLayoutCreateInfo plci_kaw = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr,
    };
    CHECK(vkCreatePipelineLayout(c->dev, &plci_kaw, NULL, &pl_kaw));

    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 2, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSetLayout dsls[2] = { dsl, dsl };
    VkDescriptorSet ds[2];
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dp, .descriptorSetCount = 2, .pSetLayouts = dsls,
    };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, ds));
    VkDescriptorImageInfo dii_src = { samp, v_src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo dii_half = { samp, v_half, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet ws[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds[0], .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii_src },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds[1], .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii_half },
    };
    vkUpdateDescriptorSets(c->dev, 2, ws, 0, NULL);

    VkPipelineShaderStageCreateInfo st_kaw[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = tex_vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = kaw_fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb_tex = { 0, 16, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va_tex[2] = {
        { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_R32G32_SFLOAT, 8 },
    };
    VkPipelineVertexInputStateCreateInfo vi_tex = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb_tex,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va_tex,
    };
    VkGraphicsPipelineCreateInfo gpci_kaw = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = st_kaw, .pVertexInputState = &vi_tex, .pInputAssemblyState = &ia,
        .pViewportState = &vps_dyn, .pRasterizationState = &rs, .pMultisampleState = &ms,
        .pColorBlendState = &cb, .pDynamicState = &dyn, .layout = pl_kaw, .renderPass = rp,
    };
    VkPipeline pipe_kaw;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci_kaw, NULL, &pipe_kaw));

    const float sq_verts[] = {
        -0.5f,-0.5f,0, 1,1,1,1,  0.5f,-0.5f,0, 1,1,1,1,  0.5f,0.5f,0, 1,1,1,1,
        -0.5f,-0.5f,0, 1,1,1,1,  0.5f, 0.5f,0, 1,1,1,1, -0.5f,0.5f,0, 1,1,1,1,
    };
    const float fs_verts[] = {
        -1,-1,0,0,  1,-1,1,0,  1,1,1,1,
        -1,-1,0,0,  1, 1,1,1, -1,1,0,1,
    };
    VkBuffer vb_sq, vb_fs; VkDeviceMemory vm_sq, vm_fs; void *psq, *pfs;
    if (make_buf(c, sizeof(sq_verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vb_sq, &vm_sq, &psq)) return -1;
    if (make_buf(c, sizeof(fs_verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vb_fs, &vm_fs, &pfs)) return -1;
    memcpy(psq, sq_verts, sizeof(sq_verts));
    memcpy(pfs, fs_verts, sizeof(fs_verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));

    VkClearValue clear = { .color = {{ 0, 0, 0, 1 }} };
    VkDeviceSize off = 0;

    /* Pass 0: render white center square into img_src (128x128) */
    VkRenderPassBeginInfo rp0 = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb_src, .renderArea = {{0, 0}, {W, H}},
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rp0, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_tri);
    vkCmdSetViewport(cmd, 0, 1, &vp_full);
    vkCmdSetScissor(cmd, 0, 1, &sc_full);
    vkCmdBindVertexBuffers(cmd, 0, 1, &vb_sq, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    VkImageMemoryBarrier b_src = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .image = img_src, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b_src);

    /* Pass 1: Kawase downsample 128x128 -> 64x64 */
    VkViewport vp_half = { 0, 0, (float)HW, (float)HH, 0, 1 };
    VkRect2D sc_half = { {0, 0}, {HW, HH} };
    float pc_down[3] = { 1.0f / (float)W, 1.0f / (float)H, 1.5f };
    VkRenderPassBeginInfo rp1 = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb_half, .renderArea = {{0, 0}, {HW, HH}},
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rp1, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_kaw);
    vkCmdSetViewport(cmd, 0, 1, &vp_half);
    vkCmdSetScissor(cmd, 0, 1, &sc_half);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl_kaw, 0, 1, &ds[0], 0, NULL);
    vkCmdPushConstants(cmd, pl_kaw, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc_down), pc_down);
    vkCmdBindVertexBuffers(cmd, 0, 1, &vb_fs, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    VkImageMemoryBarrier b_half = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .image = img_half, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b_half);

    /* Pass 2: Kawase upsample 64x64 -> 128x128 */
    float pc_up[3] = { 1.0f / (float)HW, 1.0f / (float)HH, 1.5f };
    VkRenderPassBeginInfo rp2 = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb_dst, .renderArea = {{0, 0}, {W, H}},
        .clearValueCount = 1, .pClearValues = &clear,
    };
    vkCmdBeginRenderPass(cmd, &rp2, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_kaw);
    vkCmdSetViewport(cmd, 0, 1, &vp_full);
    vkCmdSetScissor(cmd, 0, 1, &sc_full);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl_kaw, 0, 1, &ds[1], 0, NULL);
    vkCmdPushConstants(cmd, pl_kaw, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc_up), pc_up);
    vkCmdBindVertexBuffers(cmd, 0, 1, &vb_fs, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, img_dst, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) {
        const uint8_t *center = rgba + (64 * W + 64) * 4;
        const uint8_t *edge   = rgba + (64 * W + 32) * 4;
        const uint8_t *corner = rgba + (4 * W + 4) * 4;
        if (center[0] <= 200 || center[1] <= 200 || center[2] <= 200) {
            fprintf(stderr, "  C09_KAWASE center(64,64)=(%u,%u,%u) expected >200\n",
                    center[0], center[1], center[2]);
            rc = -1;
        }
        if (edge[0] <= 20 || edge[0] >= 235 ||
            edge[1] <= 20 || edge[1] >= 235 ||
            edge[2] <= 20 || edge[2] >= 235) {
            fprintf(stderr, "  C09_KAWASE edge(32,64)=(%u,%u,%u) expected strictly in (20..235)\n",
                    edge[0], edge[1], edge[2]);
            rc = -1;
        }
        if (corner[0] != 0 || corner[1] != 0 || corner[2] != 0) {
            fprintf(stderr, "  C09_KAWASE corner(4,4)=(%u,%u,%u) expected (0,0,0)\n",
                    corner[0], corner[1], corner[2]);
            rc = -1;
        }
    }
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vb_sq, NULL); vkFreeMemory(c->dev, vm_sq, NULL);
    vkDestroyBuffer(c->dev, vb_fs, NULL); vkFreeMemory(c->dev, vm_fs, NULL);
    vkDestroyPipeline(c->dev, pipe_tri, NULL); vkDestroyPipelineLayout(c->dev, pl_tri, NULL);
    vkDestroyPipeline(c->dev, pipe_kaw, NULL); vkDestroyPipelineLayout(c->dev, pl_kaw, NULL);
    vkDestroyDescriptorPool(c->dev, dp, NULL); vkDestroyDescriptorSetLayout(c->dev, dsl, NULL);
    vkDestroySampler(c->dev, samp, NULL);
    vkDestroyShaderModule(c->dev, tri_vs, NULL); vkDestroyShaderModule(c->dev, tri_fs, NULL);
    vkDestroyShaderModule(c->dev, tex_vs, NULL); vkDestroyShaderModule(c->dev, kaw_fs, NULL);
    vkDestroyFramebuffer(c->dev, fb_src, NULL);
    vkDestroyFramebuffer(c->dev, fb_half, NULL);
    vkDestroyFramebuffer(c->dev, fb_dst, NULL);
    vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, v_src, NULL); vkDestroyImage(c->dev, img_src, NULL); vkFreeMemory(c->dev, m_src, NULL);
    vkDestroyImageView(c->dev, v_half, NULL); vkDestroyImage(c->dev, img_half, NULL); vkFreeMemory(c->dev, m_half, NULL);
    vkDestroyImageView(c->dev, v_dst, NULL); vkDestroyImage(c->dev, img_dst, NULL); vkFreeMemory(c->dev, m_dst, NULL);
    return rc;
}

static int run_one(const char *name, int (*fn)(const struct vk_ctx *), const struct vk_ctx *c) {
    int rc = fn(c);
    printf("  [%s] %s\n", rc == 0 ? "PASS" : "FAIL", name);
    fflush(stdout);
    return rc;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    struct vk_ctx ctx;
    if (ctx_init(&ctx) != 0) return 1;

    int fails = 0;
    printf("=== LibreGPU Live Silicon Desktop Composition Vulkan Suite ===\n");
    fails += (run_one("C01_PORTER_DUFF_OVER_DAMAGE (SRC_OVER + damage scissor)", test_c01_porter_duff_damage, &ctx) != 0);
    fails += (run_one("C02_HIDPI_FRACTIONAL_SCALE (4x4 -> 128x128 bilinear)", test_c02_hidpi_scale, &ctx) != 0);
    fails += (run_one("C03_ROTATION_90_180_270 (90/180/270 deg UV orient)", test_c03_rotation_90_180_270, &ctx) != 0);
    fails += (run_one("C04_SRGB_LINEAR_BLEND (R8G8B8A8_SRGB encode ~188)", test_c04_srgb_linear_blend, &ctx) != 0);
    fails += (run_one("C05_YUV_NV12_TO_RGB (2-plane NV12 BT.709 -> RGB)", test_c05_yuv_nv12_to_rgb, &ctx) != 0);
    fails += (run_one("C06_COMPOSITOR_UNDER_LOAD (10x CDM + 3D interleave)", test_c06_compositor_under_load, &ctx) != 0);
    fails += (run_one("C07_SUBPIXEL_GLYPH_BLEND (RGB/BGR/VRGB/VBGR subpixel)", test_c07_subpixel_glyph_blend, &ctx) != 0);
    fails += (run_one("C08_HDR_10BIT_3DLUT (10-bit RT + 2x2x2 3D LUT)", test_c08_hdr_10bit_3dlut, &ctx) != 0);
    fails += (run_one("C09_KAWASE_BLUR_2PASS (128->64->128 backdrop blur)", test_c09_kawase_blur_2pass, &ctx) != 0);

    ctx_fini(&ctx);
    printf("=== DESKTOP COMP SUITE RESULT: %d/9 PASSED (%d FAILED) ===\n", 9 - fails, fails);
    return fails ? 1 : 0;
}
