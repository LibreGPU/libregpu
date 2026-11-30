#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <math.h>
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
    if (fread(buf, 1, sz, f) != sz) { fclose(f); free(buf); return VK_NULL_HANDLE; }
    fclose(f);
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sz, .pCode = buf };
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
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
    CHECK(vkCreateDevice(c->gpu, &dci, NULL, &c->dev));
    vkGetDeviceQueue(c->dev, 0, 0, &c->queue);
    VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = 0 };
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
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
    CHECK(vkQueueSubmit(c->queue, 1, &si, fence));
    VkResult r = vkWaitForFences(c->dev, 1, &fence, VK_TRUE, 5000000000ULL);
    vkDestroyFence(c->dev, fence, NULL);
    if (r != VK_SUCCESS) { fprintf(stderr, "  GPU TIMEOUT/ERR (%d)\n", r); return -1; }
    return 0;
}

static int readback_img(const struct vk_ctx *c, VkImage img, uint32_t w, uint32_t h,
                        VkImageLayout cur_layout, uint8_t *out_rgba) {
    VkBuffer rb; VkDeviceMemory rbm; void *ptr;
    if (make_buf(c, (VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb, &rbm, &ptr)) return -1;
    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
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
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy reg = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { w, h, 1 } };
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &reg);
    CHECK(vkEndCommandBuffer(cmd));
    int rc = submit_and_wait(c, cmd);
    if (rc == 0) memcpy(out_rgba, ptr, (size_t)w * h * 4);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, rb, NULL);
    vkFreeMemory(c->dev, rbm, NULL);
    return rc;
}

/* T01: CDM Storage Buffer Compute (65536 elements) */
static int test_cdm_ssbo(const struct vk_ctx *c) {
    const uint32_t N = 65536;
    VkBuffer ba, bb, bc; VkDeviceMemory ma, mb, mc;
    uint32_t *pa, *pb, *pc;
    if (make_buf(c, N*4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &ba, &ma, (void**)&pa)) return -1;
    if (make_buf(c, N*4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &bb, &mb, (void**)&pb)) return -1;
    if (make_buf(c, N*4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &bc, &mc, (void**)&pc)) return -1;
    for (uint32_t i = 0; i < N; i++) { pa[i] = i + 7; pb[i] = i * 5 + 13; pc[i] = 0xDEADBEEF; }

    VkDescriptorSetLayoutBinding binds[3] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = binds };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkShaderModule sm = load_spv(c->dev, "/tmp/comp_vec.spv");
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" },
        .layout = pl,
    };
    VkPipeline pipe;
    CHECK(vkCreateComputePipelines(c->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));

    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, &ds));
    VkDescriptorBufferInfo dbis[3] = { {ba, 0, N*4}, {bb, 0, N*4}, {bc, 0, N*4} };
    VkWriteDescriptorSet ws[3] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[0] },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[1] },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[2] },
    };
    vkUpdateDescriptorSets(c->dev, 3, ws, 0, NULL);

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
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
                if (errs < 3) fprintf(stderr, "  CDM_SSBO mismatch[%u]: got 0x%x exp 0x%x\n", i, pc[i], exp);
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

/* T02: CDM Workgroup Shared Memory + barrier() Reduction */
static int test_cdm_shared(const struct vk_ctx *c) {
    const uint32_t WG = 128, LS = 64, N = WG * LS;
    VkBuffer bi_b, bo_b; VkDeviceMemory mi, mo;
    uint32_t *pin, *pout;
    if (make_buf(c, N*4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &bi_b, &mi, (void**)&pin)) return -1;
    if (make_buf(c, WG*4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &bo_b, &mo, (void**)&pout)) return -1;
    for (uint32_t i = 0; i < N; i++) pin[i] = (i % 17) + 1;
    memset(pout, 0, WG * 4);

    VkDescriptorSetLayoutBinding binds[2] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = binds };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkShaderModule sm = load_spv(c->dev, "/tmp/comp_shared.spv");
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" },
        .layout = pl,
    };
    VkPipeline pipe;
    CHECK(vkCreateComputePipelines(c->dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, &ds));
    VkDescriptorBufferInfo dbis[2] = { {bi_b, 0, N*4}, {bo_b, 0, WG*4} };
    VkWriteDescriptorSet ws[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[0] },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbis[1] },
    };
    vkUpdateDescriptorSets(c->dev, 2, ws, 0, NULL);

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cmd, WG, 1, 1);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    int errs = 0;
    if (rc == 0) {
        for (uint32_t g = 0; g < WG; g++) {
            uint32_t exp = 0;
            for (uint32_t l = 0; l < LS; l++) exp += pin[g*LS + l];
            if (pout[g] != exp) {
                if (errs < 3) fprintf(stderr, "  CDM_SHARED mismatch[%u]: got %u exp %u\n", g, pout[g], exp);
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
    vkDestroyBuffer(c->dev, bi_b, NULL); vkFreeMemory(c->dev, mi, NULL);
    vkDestroyBuffer(c->dev, bo_b, NULL); vkFreeMemory(c->dev, mo, NULL);
    return (rc == 0 && errs == 0) ? 0 : -1;
}

static int px_near(const uint8_t *rgba, uint32_t w, uint32_t x, uint32_t y,
                   int er, int eg, int eb, int tol, const char *tag) {
    const uint8_t *p = rgba + (y * w + x) * 4;
    if (abs((int)p[0] - er) > tol || abs((int)p[1] - eg) > tol || abs((int)p[2] - eb) > tol) {
        fprintf(stderr, "  %s px(%u,%u) got (%u,%u,%u) exp (%d,%d,%d)\n",
                tag, x, y, p[0], p[1], p[2], er, eg, eb);
        return -1;
    }
    return 0;
}

/* T03: 3D Depth Buffer (ZLS D32_SFLOAT) */
static int test_3d_depth(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage ci, di; VkDeviceMemory cm, dm; VkImageView cv, dv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv)) return -1;
    if (make_img(c, W, H, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, &di, &dm, &dv)) return -1;

    VkAttachmentDescription atts[2] = {
        { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        { .format = VK_FORMAT_D32_SFLOAT, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL },
    };
    VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference dref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &cref, .pDepthStencilAttachment = &dref };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = atts, .subpassCount = 1, .pSubpasses = &sp };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkImageView fba[2] = { cv, dv };
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 2, .pAttachments = fba, .width = W, .height = H, .layers = 1 };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tri.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/tri.frag.spv");
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 28, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = { {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12} };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb, .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { {0,0}, {W,H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1 };
    VkPipelineDepthStencilStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkGraphicsPipelineCreateInfo gpci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb, .layout = pl, .renderPass = rp };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    /* Near green quad (z=0.2) drawn FIRST, far red quad (z=0.8) drawn SECOND. Green must win! */
    const float verts[] = {
        -1,-1,0.2f, 0,1,0,1,  1,-1,0.2f, 0,1,0,1,  1,1,0.2f, 0,1,0,1,
        -1,-1,0.2f, 0,1,0,1,  1, 1,0.2f, 0,1,0,1, -1,1,0.2f, 0,1,0,1,
        -1,-1,0.8f, 1,0,0,1,  1,-1,0.8f, 1,0,0,1,  1,1,0.8f, 1,0,0,1,
        -1,-1,0.8f, 1,0,0,1,  1, 1,0.8f, 1,0,0,1, -1,1,0.8f, 1,0,0,1,
    };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr)) return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkClearValue clears[2] = { { .color = {{0,0,0,1}} }, { .depthStencil = {1.0f, 0} } };
    VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = {{0,0},{W,H}}, .clearValueCount = 2, .pClearValues = clears };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdDraw(cmd, 12, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) rc = px_near(rgba, W, 64, 64, 0, 255, 0, 2, "T03_DEPTH");
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    vkDestroyImageView(c->dev, dv, NULL); vkDestroyImage(c->dev, di, NULL); vkFreeMemory(c->dev, dm, NULL);
    return rc;
}

/* T04: Alpha Blending + Scissor Clipping */
static int test_3d_blend_scissor(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage ci; VkDeviceMemory cm; VkImageView cv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv)) return -1;

    VkAttachmentDescription att = { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &cref };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &cv, .width = W, .height = H, .layers = 1 };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tri.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/tri.frag.spv");
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 28, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = { {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12} };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb, .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, W, H, 0, 1 };
    VkRect2D sc = { {0, 0}, {W/2, H} }; /* Left half only! */
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1 };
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
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkGraphicsPipelineCreateInfo gpci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl, .renderPass = rp };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    const float verts[] = {
        -1,-1,0, 0,0,1,0.5f,  1,-1,0, 0,0,1,0.5f,  1,1,0, 0,0,1,0.5f,
        -1,-1,0, 0,0,1,0.5f,  1, 1,0, 0,0,1,0.5f, -1,1,0, 0,0,1,0.5f,
    };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr)) return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkClearValue clear = { .color = {{1.0f, 0.0f, 0.0f, 1.0f}} }; /* Red background */
    VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = {{0,0},{W,H}}, .clearValueCount = 1, .pClearValues = &clear };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) rc |= px_near(rgba, W, 32, 64, 128, 0, 128, 4, "T04_BLEND_LEFT");
    if (rc == 0) rc |= px_near(rgba, W, 96, 64, 255, 0, 0, 2, "T04_SCISSOR_RIGHT");
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    return rc;
}

/* T05: 2D Texture Sampling (TPU + MCU) */
static int test_3d_texture(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage ci, ti; VkDeviceMemory cm, tm; VkImageView cv, tv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv)) return -1;
    if (make_img(c, 2, 2, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &ti, &tm, &tv)) return -1;

    /* Upload 2x2 texture: (0,0)=Red, (1,0)=Green, (0,1)=Blue, (1,1)=Yellow */
    VkBuffer sb; VkDeviceMemory smem; uint8_t *sp_ptr;
    if (make_buf(c, 16, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &smem, (void**)&sp_ptr)) return -1;
    uint8_t texels[16] = { 255,0,0,255,  0,255,0,255,  0,0,255,255,  255,255,0,255 };
    memcpy(sp_ptr, texels, 16);

    VkSampler samp;
    VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE };
    CHECK(vkCreateSampler(c->dev, &sci, NULL, &samp));

    VkDescriptorSetLayoutBinding bind = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &bind };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &dps };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, &ds));
    VkDescriptorImageInfo dii = { samp, tv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wds = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii };
    vkUpdateDescriptorSets(c->dev, 1, &wds, 0, NULL);

    VkAttachmentDescription att = { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &cref };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &cv, .width = W, .height = H, .layers = 1 };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tex.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/tex.frag.spv");
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 16, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = { {0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32_SFLOAT, 8} };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb, .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { {0,0}, {W,H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1 };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkGraphicsPipelineCreateInfo gpci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl, .renderPass = rp };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    const float verts[] = { -1,-1,0,0,  1,-1,1,0,  1,1,1,1,  -1,-1,0,0,  1,1,1,1,  -1,1,0,1 };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr)) return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkImageMemoryBarrier b1 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .image = ti, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1} };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
    VkBufferImageCopy reg = { .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}, .imageExtent = {2,2,1} };
    vkCmdCopyBufferToImage(cmd, sb, ti, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    VkImageMemoryBarrier b2 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, .image = ti, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1} };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b2);

    VkClearValue clear = { .color = {{0,0,0,1}} };
    VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = {{0,0},{W,H}}, .clearValueCount = 1, .pClearValues = &clear };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) {
        rc |= px_near(rgba, W, 32, 32, 255, 0, 0, 2, "T05_TEX_TL");
        rc |= px_near(rgba, W, 96, 32, 0, 255, 0, 2, "T05_TEX_TR");
        rc |= px_near(rgba, W, 32, 96, 0, 0, 255, 2, "T05_TEX_BL");
        rc |= px_near(rgba, W, 96, 96, 255, 255, 0, 2, "T05_TEX_BR");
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

/* T06: Multiple Render Targets (MRT0 + MRT1) + Indexed Draw */
static int test_3d_mrt_indexed(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage i0, i1; VkDeviceMemory m0, m1; VkImageView v0, v1;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &i0, &m0, &v0)) return -1;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &i1, &m1, &v1)) return -1;

    VkAttachmentDescription atts[2] = {
        { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
    };
    VkAttachmentReference crefs[2] = { {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL} };
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 2, .pColorAttachments = crefs };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = atts, .subpassCount = 1, .pSubpasses = &sp };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkImageView fba[2] = { v0, v1 };
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 2, .pAttachments = fba, .width = W, .height = H, .layers = 1 };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tri.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/mrt.frag.spv");
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 28, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = { {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12} };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb, .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { {0,0}, {W,H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1 };
    VkPipelineColorBlendAttachmentState cba[2] = { { .colorWriteMask = 0xF }, { .colorWriteMask = 0xF } };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 2, .pAttachments = cba };
    VkGraphicsPipelineCreateInfo gpci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl, .renderPass = rp };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    const float verts[] = {
        -1,-1,0, 1.0f,0.25f,0.5f,1.0f,
         1,-1,0, 1.0f,0.25f,0.5f,1.0f,
         1, 1,0, 1.0f,0.25f,0.5f,1.0f,
        -1, 1,0, 1.0f,0.25f,0.5f,1.0f,
    };
    const uint16_t idxs[] = { 0, 1, 2, 0, 2, 3 };
    VkBuffer vbuf, ibuf; VkDeviceMemory vmem, imem; void *vp_ptr, *ip_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr)) return -1;
    if (make_buf(c, sizeof(idxs), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &ibuf, &imem, &ip_ptr)) return -1;
    memcpy(vp_ptr, verts, sizeof(verts));
    memcpy(ip_ptr, idxs, sizeof(idxs));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkClearValue clears[2] = { { .color = {{0,0,0,1}} }, { .color = {{0,0,0,1}} } };
    VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = {{0,0},{W,H}}, .clearValueCount = 2, .pClearValues = clears };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdBindIndexBuffer(cmd, ibuf, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(cmd, 6, 1, 0, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *r0 = malloc(W * H * 4), *r1 = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, i0, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, r0);
    if (rc == 0) rc = readback_img(c, i1, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, r1);
    if (rc == 0) {
        rc |= px_near(r0, W, 64, 64, 255, 64, 128, 3, "T06_MRT0");
        rc |= px_near(r1, W, 64, 64, 0, 191, 128, 3, "T06_MRT1");
    }
    free(r0); free(r1);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyBuffer(c->dev, ibuf, NULL); vkFreeMemory(c->dev, imem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, v0, NULL); vkDestroyImage(c->dev, i0, NULL); vkFreeMemory(c->dev, m0, NULL);
    vkDestroyImageView(c->dev, v1, NULL); vkDestroyImage(c->dev, i1, NULL); vkFreeMemory(c->dev, m1, NULL);
    return rc;
}

/* T07: TQ_3D Transfer / Scaled Blit (vkCmdBlitImage) */
static int test_tq3d_blit(const struct vk_ctx *c) {
    const uint32_t SW = 64, SH = 64, DW = 128, DH = 128;
    VkImage si, di; VkDeviceMemory sm, dm;
    if (make_img(c, SW, SH, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &si, &sm, NULL)) return -1;
    if (make_img(c, DW, DH, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &di, &dm, NULL)) return -1;

    VkBuffer sb; VkDeviceMemory sbm; uint8_t *sp;
    if (make_buf(c, SW*SH*4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &sbm, (void**)&sp)) return -1;
    for (uint32_t y = 0; y < SH; y++)
        for (uint32_t x = 0; x < SW; x++) {
            uint8_t *p = sp + (y*SW + x)*4;
            p[0] = (x < SW/2) ? 255 : 0;
            p[1] = 0;
            p[2] = (x < SW/2) ? 0 : 255;
            p[3] = 255;
        }

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkImageMemoryBarrier b1[2] = {
        { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .image = si, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1} },
        { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .image = di, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1} },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, b1);
    VkBufferImageCopy reg = { .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}, .imageExtent = {SW,SH,1} };
    vkCmdCopyBufferToImage(cmd, sb, si, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    VkImageMemoryBarrier b2 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .image = si, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1} };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b2);
    VkImageBlit blit = {
        .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}, .srcOffsets = {{0,0,0},{(int32_t)SW,(int32_t)SH,1}},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}, .dstOffsets = {{0,0,0},{(int32_t)DW,(int32_t)DH,1}},
    };
    vkCmdBlitImage(cmd, si, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, di, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(DW * DH * 4);
    if (rc == 0) rc = readback_img(c, di, DW, DH, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, rgba);
    if (rc == 0) {
        rc |= px_near(rgba, DW, 32, 64, 255, 0, 0, 2, "T07_BLIT_L");
        rc |= px_near(rgba, DW, 96, 64, 0, 0, 255, 2, "T07_BLIT_R");
    }
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, sb, NULL); vkFreeMemory(c->dev, sbm, NULL);
    vkDestroyImage(c->dev, si, NULL); vkFreeMemory(c->dev, sm, NULL);
    vkDestroyImage(c->dev, di, NULL); vkFreeMemory(c->dev, dm, NULL);
    return rc;
}


/* T11: ZLS Depth + Stencil Load/Store across 2 render passes */
static int test_3d_zls_depth_stencil(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkFormat ds_fmt = VK_FORMAT_D24_UNORM_S8_UINT;
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(c->gpu, ds_fmt, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
        ds_fmt = VK_FORMAT_D32_SFLOAT_S8_UINT;

    VkImage ci, di; VkDeviceMemory cm, dm; VkImageView cv, dv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv)) return -1;
    if (make_img(c, W, H, ds_fmt, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, &di, &dm, &dv)) return -1;

    VkAttachmentDescription atts1[2] = {
        { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        { .format = ds_fmt, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL },
    };
    VkAttachmentDescription atts2[2] = {
        { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        { .format = ds_fmt, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL },
    };
    VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference dref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &cref, .pDepthStencilAttachment = &dref };
    VkRenderPass rp1, rp2;
    VkRenderPassCreateInfo rpci1 = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = atts1, .subpassCount = 1, .pSubpasses = &sp };
    VkRenderPassCreateInfo rpci2 = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = atts2, .subpassCount = 1, .pSubpasses = &sp };
    CHECK(vkCreateRenderPass(c->dev, &rpci1, NULL, &rp1));
    CHECK(vkCreateRenderPass(c->dev, &rpci2, NULL, &rp2));
    VkImageView fba[2] = { cv, dv };
    VkFramebuffer fb1, fb2;
    VkFramebufferCreateInfo fbci1 = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp1, .attachmentCount = 2, .pAttachments = fba, .width = W, .height = H, .layers = 1 };
    VkFramebufferCreateInfo fbci2 = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp2, .attachmentCount = 2, .pAttachments = fba, .width = W, .height = H, .layers = 1 };
    CHECK(vkCreateFramebuffer(c->dev, &fbci1, NULL, &fb1));
    CHECK(vkCreateFramebuffer(c->dev, &fbci2, NULL, &fb2));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tri.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/tri.frag.spv");
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 28, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = { {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12} };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb, .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { {0,0}, {W,H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1 };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };

    VkStencilOpState sop_write = { .failOp = VK_STENCIL_OP_KEEP, .passOp = VK_STENCIL_OP_REPLACE, .depthFailOp = VK_STENCIL_OP_KEEP, .compareOp = VK_COMPARE_OP_ALWAYS, .compareMask = 0xFF, .writeMask = 0xFF, .reference = 1 };
    VkStencilOpState sop_test  = { .failOp = VK_STENCIL_OP_KEEP, .passOp = VK_STENCIL_OP_KEEP, .depthFailOp = VK_STENCIL_OP_KEEP, .compareOp = VK_COMPARE_OP_EQUAL, .compareMask = 0xFF, .writeMask = 0x00, .reference = 1 };
    VkPipelineDepthStencilStateCreateInfo ds1 = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS, .stencilTestEnable = VK_TRUE, .front = sop_write, .back = sop_write };
    VkPipelineDepthStencilStateCreateInfo ds2 = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_FALSE, .depthCompareOp = VK_COMPARE_OP_LESS, .stencilTestEnable = VK_TRUE, .front = sop_test, .back = sop_test };

    VkGraphicsPipelineCreateInfo gpci1 = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds1, .pColorBlendState = &cb, .layout = pl, .renderPass = rp1 };
    VkGraphicsPipelineCreateInfo gpci2 = gpci1; gpci2.pDepthStencilState = &ds2; gpci2.renderPass = rp2;
    VkPipeline p1, p2;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci1, NULL, &p1));
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci2, NULL, &p2));

    /* v[0..5]: left-half red at z=0.3 (writes stencil=1);
     * v[6..11]: full-screen green at z=0.5 (blocked by depth on left, blocked by stencil on right);
     * v[12..17]: full-screen blue at z=0.1 (passes depth+stencil on left -> blue, blocked by stencil on right -> black) */
    const float verts[] = {
        -1,-1,0.3f, 1,0,0,1,   0,-1,0.3f, 1,0,0,1,   0,1,0.3f, 1,0,0,1,
        -1,-1,0.3f, 1,0,0,1,   0, 1,0.3f, 1,0,0,1,  -1,1,0.3f, 1,0,0,1,
        -1,-1,0.5f, 0,1,0,1,   1,-1,0.5f, 0,1,0,1,   1,1,0.5f, 0,1,0,1,
        -1,-1,0.5f, 0,1,0,1,   1, 1,0.5f, 0,1,0,1,  -1,1,0.5f, 0,1,0,1,
        -1,-1,0.1f, 0,0,1,1,   1,-1,0.1f, 0,0,1,1,   1,1,0.1f, 0,0,1,1,
        -1,-1,0.1f, 0,0,1,1,   1, 1,0.1f, 0,0,1,1,  -1,1,0.1f, 0,0,1,1,
    };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr)) return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkClearValue clears[2] = { { .color = {{0,0,0,1}} }, { .depthStencil = {1.0f, 0} } };
    VkRenderPassBeginInfo rpbi1 = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp1, .framebuffer = fb1, .renderArea = {{0,0},{W,H}}, .clearValueCount = 2, .pClearValues = clears };
    vkCmdBeginRenderPass(cmd, &rpbi1, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p1);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));
    int rc = submit_and_wait(c, cmd);

    if (rc == 0) {
        CHECK(vkResetCommandBuffer(cmd, 0));
        CHECK(vkBeginCommandBuffer(cmd, &bi));
        VkRenderPassBeginInfo rpbi2 = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp2, .framebuffer = fb2, .renderArea = {{0,0},{W,H}} };
        vkCmdBeginRenderPass(cmd, &rpbi2, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p2);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
        vkCmdDraw(cmd, 12, 1, 6, 0);
        vkCmdEndRenderPass(cmd);
        CHECK(vkEndCommandBuffer(cmd));
        rc = submit_and_wait(c, cmd);
    }

    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) {
        rc |= px_near(rgba, W, 32, 64, 0, 0, 255, 2, "T11_ZLS_LEFT");
        rc |= px_near(rgba, W, 96, 64, 0, 0, 0, 2, "T11_ZLS_RIGHT");
    }
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyPipeline(c->dev, p1, NULL); vkDestroyPipeline(c->dev, p2, NULL);
    vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb1, NULL); vkDestroyFramebuffer(c->dev, fb2, NULL);
    vkDestroyRenderPass(c->dev, rp1, NULL); vkDestroyRenderPass(c->dev, rp2, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    vkDestroyImageView(c->dev, dv, NULL); vkDestroyImage(c->dev, di, NULL); vkFreeMemory(c->dev, dm, NULL);
    return rc;
}

/* T12: 4x MSAA Render + Hardware Resolve */
static int test_3d_msaa4x(const struct vk_ctx *c) {
    const uint32_t W = 128, H = 128;
    VkImage mi, ri; VkDeviceMemory mm, rm; VkImageView mv, rv;
    VkImageCreateInfo mii = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {W, H, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_4_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    CHECK(vkCreateImage(c->dev, &mii, NULL, &mi));
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(c->dev, mi, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = find_mem(c, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    CHECK(vkAllocateMemory(c->dev, &mai, NULL, &mm));
    CHECK(vkBindImageMemory(c->dev, mi, mm, 0));
    VkImageViewCreateInfo mvi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = mi, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1} };
    CHECK(vkCreateImageView(c->dev, &mvi, NULL, &mv));
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &ri, &rm, &rv)) return -1;

    VkAttachmentDescription atts[2] = {
        { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_4_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
        { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
    };
    VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference rref = {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &cref, .pResolveAttachments = &rref };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = atts, .subpassCount = 1, .pSubpasses = &sp };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkImageView fba[2] = { mv, rv };
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 2, .pAttachments = fba, .width = W, .height = H, .layers = 1 };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tri.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/tri.frag.spv");
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 28, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = { {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12} };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb, .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { {0,0}, {W,H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_4_BIT };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkGraphicsPipelineCreateInfo gpci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl, .renderPass = rp };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    const float verts[] = { -1,-1,0, 1,0,0,1,  0,-1,0, 1,0,0,1,  -1,1,0, 1,0,0,1 };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr)) return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkClearValue clear = { .color = {{0,0,0,1}} };
    VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = {{0,0},{W,H}}, .clearValueCount = 1, .pClearValues = &clear };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, ri, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) {
        rc |= px_near(rgba, W, 16, 16, 255, 0, 0, 2, "T12_MSAA_IN");
        rc |= px_near(rgba, W, 112, 112, 0, 0, 0, 2, "T12_MSAA_OUT");
    }
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyImageView(c->dev, mv, NULL); vkDestroyImage(c->dev, mi, NULL); vkFreeMemory(c->dev, mm, NULL);
    vkDestroyImageView(c->dev, rv, NULL); vkDestroyImage(c->dev, ri, NULL); vkFreeMemory(c->dev, rm, NULL);
    return rc;
}

/* T13: UBO + Push Constants + Bilinear Texture Filtering */
static int test_3d_ubo_pc_linear(const struct vk_ctx *c) {
    const uint32_t W = 64, H = 64;
    VkImage ci, ti; VkDeviceMemory cm, tm; VkImageView cv, tv;
    if (make_img(c, W, H, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &ci, &cm, &cv)) return -1;
    if (make_img(c, 2, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &ti, &tm, &tv)) return -1;

    VkBuffer sb, ub; VkDeviceMemory sbm, ubm; uint8_t *sptr; float *uptr;
    if (make_buf(c, 8, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &sbm, (void**)&sptr)) return -1;
    if (make_buf(c, 16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &ub, &ubm, (void**)&uptr)) return -1;
    /* texels: [0]=red (255,0,0), [1]=blue (0,0,255) -> linear at u=0.5 gives (0.5, 0, 0.5) */
    const uint8_t texels[8] = { 255,0,0,255, 0,0,255,255 };
    memcpy(sptr, texels, 8);
    /* scale = (0.5, 1.0, 0.5, 1.0) -> (0.25, 0, 0.25); push_const bias = (0.25, 0.5, 0.25, 0) -> (0.5, 0.5, 0.5) = (128,128,128) */
    uptr[0] = 0.5f; uptr[1] = 1.0f; uptr[2] = 0.5f; uptr[3] = 1.0f;
    const float bias[4] = { 0.25f, 0.5f, 0.25f, 0.0f };

    VkSampler samp;
    VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE };
    CHECK(vkCreateSampler(c->dev, &sci, NULL, &samp));

    VkDescriptorSetLayoutBinding binds[2] = {
        { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
    };
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dslci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = binds };
    CHECK(vkCreateDescriptorSetLayout(c->dev, &dslci, NULL, &dsl));
    VkPushConstantRange pcr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16 };
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
    CHECK(vkCreatePipelineLayout(c->dev, &plci, NULL, &pl));

    VkDescriptorPoolSize dps[2] = { {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1} };
    VkDescriptorPool dp;
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = dps };
    CHECK(vkCreateDescriptorPool(c->dev, &dpci, NULL, &dp));
    VkDescriptorSet ds;
    VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    CHECK(vkAllocateDescriptorSets(c->dev, &dsai, &ds));
    VkDescriptorBufferInfo dbi = { ub, 0, 16 };
    VkDescriptorImageInfo dii = { samp, tv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet ws[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &dbi },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii },
    };
    vkUpdateDescriptorSets(c->dev, 2, ws, 0, NULL);

    VkAttachmentDescription att = { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = 1, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &cref };
    VkRenderPass rp;
    VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp };
    CHECK(vkCreateRenderPass(c->dev, &rpci, NULL, &rp));
    VkFramebuffer fb;
    VkFramebufferCreateInfo fbci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &cv, .width = W, .height = H, .layers = 1 };
    CHECK(vkCreateFramebuffer(c->dev, &fbci, NULL, &fb));

    VkShaderModule vs = load_spv(c->dev, "/tmp/tex.vert.spv");
    VkShaderModule fs = load_spv(c->dev, "/tmp/ubo_pc_tex.frag.spv");
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkVertexInputBindingDescription vb = { 0, 16, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[2] = { {0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32_SFLOAT, 8} };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb, .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = va };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { {0,0}, {W,H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1 };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkGraphicsPipelineCreateInfo gpci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl, .renderPass = rp };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c->dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    const float verts[] = { -1,-1,0.5f,0.5f,  1,-1,0.5f,0.5f,  1,1,0.5f,0.5f,  -1,-1,0.5f,0.5f,  1,1,0.5f,0.5f,  -1,1,0.5f,0.5f };
    VkBuffer vbuf; VkDeviceMemory vmem; void *vp_ptr;
    if (make_buf(c, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vmem, &vp_ptr)) return -1;
    memcpy(vp_ptr, verts, sizeof(verts));

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    CHECK(vkAllocateCommandBuffers(c->dev, &ai, &cmd));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cmd, &bi));
    VkImageMemoryBarrier b1 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .image = ti, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1} };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
    VkBufferImageCopy reg = { .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}, .imageExtent = {2,1,1} };
    vkCmdCopyBufferToImage(cmd, sb, ti, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
    VkImageMemoryBarrier b2 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, .image = ti, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1} };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b2);

    VkClearValue clear = { .color = {{0,0,0,1}} };
    VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = {{0,0},{W,H}}, .clearValueCount = 1, .pClearValues = &clear };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
    vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, bias);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cmd, 0, 1, &vbuf, &off);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));

    int rc = submit_and_wait(c, cmd);
    uint8_t *rgba = malloc(W * H * 4);
    if (rc == 0) rc = readback_img(c, ci, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, rgba);
    if (rc == 0) rc = px_near(rgba, W, 32, 32, 128, 128, 128, 3, "T13_UBO_PC_LIN");
    free(rgba);
    vkFreeCommandBuffers(c->dev, c->pool, 1, &cmd);
    vkDestroyBuffer(c->dev, vbuf, NULL); vkFreeMemory(c->dev, vmem, NULL);
    vkDestroyPipeline(c->dev, pipe, NULL); vkDestroyPipelineLayout(c->dev, pl, NULL);
    vkDestroyShaderModule(c->dev, vs, NULL); vkDestroyShaderModule(c->dev, fs, NULL);
    vkDestroyFramebuffer(c->dev, fb, NULL); vkDestroyRenderPass(c->dev, rp, NULL);
    vkDestroyDescriptorPool(c->dev, dp, NULL); vkDestroyDescriptorSetLayout(c->dev, dsl, NULL);
    vkDestroySampler(c->dev, samp, NULL);
    vkDestroyBuffer(c->dev, sb, NULL); vkFreeMemory(c->dev, sbm, NULL);
    vkDestroyBuffer(c->dev, ub, NULL); vkFreeMemory(c->dev, ubm, NULL);
    vkDestroyImageView(c->dev, tv, NULL); vkDestroyImage(c->dev, ti, NULL); vkFreeMemory(c->dev, tm, NULL);
    vkDestroyImageView(c->dev, cv, NULL); vkDestroyImage(c->dev, ci, NULL); vkFreeMemory(c->dev, cm, NULL);
    return rc;
}

/* T14: Mixed CDM + 3D + TQ_3D Stress (50 iterations) */
static int test_mixed_stress(const struct vk_ctx *c) {
    for (int i = 0; i < 50; i++) {
        int r = (i % 3 == 0) ? test_cdm_ssbo(c) :
                (i % 3 == 1) ? test_3d_depth(c) : test_tq3d_blit(c);
        if (r != 0) {
            fprintf(stderr, "  T14_STRESS failed at iter %d\n", i);
            return -1;
        }
    }
    return 0;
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
    struct vk_ctx c1;
    if (ctx_init(&c1) != 0) return 1;

    int fails = 0;
    printf("=== LibreGPU Live Silicon Vulkan Feature Suite ===\n");
    fails += (run_one("T01_CDM_SSBO (65536-elem compute)", test_cdm_ssbo, &c1) != 0);
    fails += (run_one("T02_CDM_SHARED_BARRIER (128x64 reduction)", test_cdm_shared, &c1) != 0);
    fails += (run_one("T03_3D_DEPTH_ZLS (D32_SFLOAT depth test)", test_3d_depth, &c1) != 0);
    fails += (run_one("T04_3D_BLEND_SCISSOR (alpha blend + scissor)", test_3d_blend_scissor, &c1) != 0);
    fails += (run_one("T05_3D_TEXTURE_TPU (2D sampler + MCU/TPU)", test_3d_texture, &c1) != 0);
    fails += (run_one("T06_3D_MRT_INDEXED (2x MRT + UINT16 index)", test_3d_mrt_indexed, &c1) != 0);
    fails += (run_one("T07_TQ3D_BLIT (scaled 64->128 blit)", test_tq3d_blit, &c1) != 0);

    /* T08: Multi-context (two independent VkDevices / BIF CAT_BASE slots) */
    {
        struct vk_ctx c2;
        int rc = ctx_init(&c2);
        if (rc == 0) {
            rc |= test_cdm_ssbo(&c1);
            rc |= test_3d_texture(&c2);
            rc |= test_cdm_shared(&c2);
            rc |= test_3d_mrt_indexed(&c1);
            ctx_fini(&c2);
        }
        printf("  [%s] T08_MULTI_CTX (2 VkDevices / BIF CAT_BASE switching)\n", rc == 0 ? "PASS" : "FAIL");
        fails += (rc != 0);
    }

    /* T09: Rapid context churn (8 consecutive VkDevice create/run/destroy for TLB+CLEANUP) */
    {
        int rc = 0;
        for (int i = 0; i < 8 && rc == 0; i++) {
            struct vk_ctx ct;
            rc = ctx_init(&ct);
            if (rc == 0) {
                rc = (i & 1) ? test_3d_depth(&ct) : test_cdm_ssbo(&ct);
                ctx_fini(&ct);
            }
        }
        printf("  [%s] T09_CTX_CHURN (8x create/run/destroy TLB+CLEANUP)\n", rc == 0 ? "PASS" : "FAIL");
        fails += (rc != 0);
    }

    /* T10: Runtime PM auto-suspend (>250ms idle) + cold resume */
    {
        usleep(300000);
        int rc = test_cdm_ssbo(&c1) | test_3d_texture(&c1);
        printf("  [%s] T10_RUNTIME_PM_RESUME (300ms suspend -> CDM+3D)\n", rc == 0 ? "PASS" : "FAIL");
        fails += (rc != 0);
    }

    fails += (run_one("T11_ZLS_DEPTH_STENCIL_LOAD_STORE (2-pass ZLS)", test_3d_zls_depth_stencil, &c1) != 0);
    fails += (run_one("T12_3D_MSAA4X_RESOLVE (4x MSAA -> 1x resolve)", test_3d_msaa4x, &c1) != 0);
    fails += (run_one("T13_UBO_PUSH_CONST_LINEAR_TEX (UBO + PC + linear)", test_3d_ubo_pc_linear, &c1) != 0);
    fails += (run_one("T14_MIXED_STRESS_50X (50x CDM+3D+TQ_3D)", test_mixed_stress, &c1) != 0);

    ctx_fini(&c1);
    printf("=== SUITE RESULT: %d/14 PASSED (%d FAILED) ===\n", 14 - fails, fails);
    return fails ? 1 : 0;
}
