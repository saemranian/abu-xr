#include "abuxr/render/scene_renderer.h"
#include "spv_shaders.h"

#include <windows.h>
#include <cuda_runtime.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>

namespace abuxr {

namespace {

constexpr uint32_t kActorCardPackedId = (65530U << 16) | 1U;

struct SceneUBOData {
    glm::mat4 view;
    glm::mat4 proj;
    glm::vec4 cam_pos;
    glm::vec4 key_light_dir;
    glm::vec4 key_light_color;
    glm::vec4 fill_light_dir;
    glm::vec4 fill_light_color;
};

struct ObjectPushData {
    glm::mat4 model;
    glm::vec4 base_color;
    float roughness;
    float metallic;
    uint32_t packed_id;
    uint32_t layer_tag;
};

struct CardPushData {
    glm::mat4 model;
    uint32_t packed_id;
    uint32_t key_mode;
    float chroma_thresh;
    float pad;
};

struct GizmoPushData {
    glm::mat4 model;
    glm::vec4 color;
};

struct VisPushData {
    uint32_t mode;
    float max_depth_m;
    uint32_t width;
    uint32_t height;
};

struct GizmoVertex {
    glm::vec3 pos;
    glm::vec3 color;
};

VkShaderModule createShaderModule(VkDevice dev, const uint32_t* words, size_t word_count) {
    VkShaderModuleCreateInfo ci{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = word_count * sizeof(uint32_t);
    ci.pCode = words;
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(dev, &ci, nullptr, &mod) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return mod;
}

void cmdBarrierImage(
    VkCommandBuffer cmd,
    VkImage img,
    VkImageLayout old_layout,
    VkImageLayout new_layout,
    VkPipelineStageFlags src_stage,
    VkPipelineStageFlags dst_stage,
    VkAccessFlags src_access,
    VkAccessFlags dst_access,
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT
) {
    VkImageMemoryBarrier b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = old_layout;
    b.newLayout = new_layout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = { aspect, 0, 1, 0, 1 };
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

bool createBuffer(
    VulkanContext& vk,
    VkDeviceSize size,
    VkBufferUsageFlags usage,
    VkMemoryPropertyFlags props,
    VkBuffer& out_buf,
    VkDeviceMemory& out_mem
) {
    VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bci.size = std::max<VkDeviceSize>(size, 16);
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(vk.device(), &bci, nullptr, &out_buf) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(vk.device(), out_buf, &req);
    const uint32_t mt = vk.findMemoryType(req.memoryTypeBits, props);
    if (mt == UINT32_MAX) return false;

    VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mt;
    if (vkAllocateMemory(vk.device(), &mai, nullptr, &out_mem) != VK_SUCCESS) return false;
    return vkBindBufferMemory(vk.device(), out_buf, out_mem, 0) == VK_SUCCESS;
}

bool uploadDeviceLocalBuffer(
    VulkanContext& vk,
    const void* src,
    VkDeviceSize bytes,
    VkBufferUsageFlags usage,
    VkBuffer& out_buf,
    VkDeviceMemory& out_mem
) {
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    if (!createBuffer(vk, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      staging, staging_mem)) {
        return false;
    }

    void* mapped = nullptr;
    vkMapMemory(vk.device(), staging_mem, 0, bytes, 0, &mapped);
    std::memcpy(mapped, src, static_cast<size_t>(bytes));
    vkUnmapMemory(vk.device(), staging_mem);

    if (!createBuffer(vk, bytes, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, out_buf, out_mem)) {
        vkDestroyBuffer(vk.device(), staging, nullptr);
        vkFreeMemory(vk.device(), staging_mem, nullptr);
        return false;
    }

    VkCommandBuffer cmd = vk.beginSingleTimeCommands();
    VkBufferCopy region{ 0, 0, bytes };
    vkCmdCopyBuffer(cmd, staging, out_buf, 1, &region);
    vk.endSingleTimeCommands(cmd);

    vkDestroyBuffer(vk.device(), staging, nullptr);
    vkFreeMemory(vk.device(), staging_mem, nullptr);
    return true;
}

} // namespace

SceneRenderer::~SceneRenderer() {
    shutdown();
}

bool SceneRenderer::initialize(VulkanContext& vk_ctx, uint32_t render_width, uint32_t render_height) {
    shutdown();
    if (!vk_ctx.isInitialized() || render_width == 0 || render_height == 0) return false;

    vk_ = &vk_ctx;
    width_ = render_width;
    height_ = render_height;

    if (!createRenderPasses()) { shutdown(); return false; }
    if (!createMrtBundle(bg_mrt_) || !createMrtBundle(fg_mrt_) || !createMrtBundle(vp_mrt_)) {
        shutdown(); return false;
    }

    if (!createImage(width_, height_, VK_FORMAT_R8G8B8A8_UNORM,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                     VK_IMAGE_ASPECT_COLOR_BIT, vis_target_)) {
        shutdown(); return false;
    }

    VkImageView vis_atts[2] = { vis_target_.view, vp_mrt_.zbuf.view };
    VkFramebufferCreateInfo vfb{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    vfb.renderPass = vis_render_pass_;
    vfb.attachmentCount = 2;
    vfb.pAttachments = vis_atts;
    vfb.width = width_;
    vfb.height = height_;
    vfb.layers = 1;
    if (vkCreateFramebuffer(vk_->device(), &vfb, nullptr, &vis_framebuffer_) != VK_SUCCESS) {
        shutdown(); return false;
    }

    VkSamplerCreateInfo sci{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(vk_->device(), &sci, nullptr, &display_sampler_) != VK_SUCCESS) {
        shutdown(); return false;
    }

    if (!createBuffer(
            *vk_, sizeof(SceneUBOData), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            ubo_buffer_, ubo_memory_)) {
        shutdown(); return false;
    }
    vkMapMemory(vk_->device(), ubo_memory_, 0, sizeof(SceneUBOData), 0, &ubo_mapped_);

    const size_t px_count = static_cast<size_t>(width_) * height_;
    if (!createCudaExportBuffer(px_count * 4ULL, cuda_bg_beauty_) ||
        !createCudaExportBuffer(px_count * 4ULL, cuda_bg_depth_) ||
        !createCudaExportBuffer(px_count * 4ULL, cuda_bg_id_) ||
        !createCudaExportBuffer(px_count * 4ULL, cuda_fg_beauty_) ||
        !createCudaExportBuffer(px_count * 4ULL, cuda_fg_depth_) ||
        !createCudaExportBuffer(px_count * 4ULL, cuda_fg_id_)) {
        shutdown(); return false;
    }

    if (!createPipelinesAndDescriptors() || !createStaticGridMesh()) {
        shutdown(); return false;
    }

    // Transition MRT attachments & vis_target from UNDEFINED -> SHADER_READ_ONLY_OPTIMAL initially
    VkCommandBuffer cmd = vk_->beginSingleTimeCommands();
    auto initBundle = [&](const MrtBundle& b) {
        cmdBarrierImage(cmd, b.beauty.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, VK_ACCESS_SHADER_READ_BIT);
        cmdBarrierImage(cmd, b.depth.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, VK_ACCESS_SHADER_READ_BIT);
        cmdBarrierImage(cmd, b.id.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, VK_ACCESS_SHADER_READ_BIT);
        cmdBarrierImage(cmd, b.normal.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, VK_ACCESS_SHADER_READ_BIT);
    };
    initBundle(bg_mrt_);
    initBundle(fg_mrt_);
    initBundle(vp_mrt_);
    cmdBarrierImage(cmd, vis_target_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, VK_ACCESS_SHADER_READ_BIT);
    vk_->endSingleTimeCommands(cmd);

    initialized_ = true;
    return true;
}

void SceneRenderer::shutdown() {
    if (vk_ && vk_->isInitialized()) {
        vk_->waitIdle();
    }

    destroyAllMeshes();
    if (vk_ && vk_->device() != VK_NULL_HANDLE) {
        VkDevice dev = vk_->device();
        auto destroyMesh = [&](GpuMesh& m) {
            if (m.vb != VK_NULL_HANDLE) vkDestroyBuffer(dev, m.vb, nullptr);
            if (m.vb_mem != VK_NULL_HANDLE) vkFreeMemory(dev, m.vb_mem, nullptr);
            if (m.ib != VK_NULL_HANDLE) vkDestroyBuffer(dev, m.ib, nullptr);
            if (m.ib_mem != VK_NULL_HANDLE) vkFreeMemory(dev, m.ib_mem, nullptr);
            m = {};
        };
        destroyMesh(stage_grid_mesh_);
        destroyMesh(frustum_mesh_);
    }

    destroyCudaExportBuffer(cuda_bg_beauty_);
    destroyCudaExportBuffer(cuda_bg_depth_);
    destroyCudaExportBuffer(cuda_bg_id_);
    destroyCudaExportBuffer(cuda_fg_beauty_);
    destroyCudaExportBuffer(cuda_fg_depth_);
    destroyCudaExportBuffer(cuda_fg_id_);

    if (vk_ && vk_->device() != VK_NULL_HANDLE) {
        VkDevice dev = vk_->device();
        if (ubo_mapped_) {
            vkUnmapMemory(dev, ubo_memory_);
            ubo_mapped_ = nullptr;
        }
        if (ubo_buffer_ != VK_NULL_HANDLE) { vkDestroyBuffer(dev, ubo_buffer_, nullptr); ubo_buffer_ = VK_NULL_HANDLE; }
        if (ubo_memory_ != VK_NULL_HANDLE) { vkFreeMemory(dev, ubo_memory_, nullptr); ubo_memory_ = VK_NULL_HANDLE; }

        auto dp = [&](VkPipeline& p) { if (p != VK_NULL_HANDLE) { vkDestroyPipeline(dev, p, nullptr); p = VK_NULL_HANDLE; } };
        dp(scene_mrt_pipeline_);
        dp(camera_card_pipeline_);
        dp(grid_gizmo_pipeline_);
        dp(aov_vis_pipeline_);

        auto dpl = [&](VkPipelineLayout& l) { if (l != VK_NULL_HANDLE) { vkDestroyPipelineLayout(dev, l, nullptr); l = VK_NULL_HANDLE; } };
        dpl(scene_pipe_layout_);
        dpl(card_pipe_layout_);
        dpl(gizmo_pipe_layout_);
        dpl(vis_pipe_layout_);

        auto dsl = [&](VkDescriptorSetLayout& l) { if (l != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(dev, l, nullptr); l = VK_NULL_HANDLE; } };
        dsl(scene_ds_layout_);
        dsl(card_ds_layout_);
        dsl(vis_ds_layout_);

        if (display_sampler_ != VK_NULL_HANDLE) { vkDestroySampler(dev, display_sampler_, nullptr); display_sampler_ = VK_NULL_HANDLE; }
        if (vis_framebuffer_ != VK_NULL_HANDLE) { vkDestroyFramebuffer(dev, vis_framebuffer_, nullptr); vis_framebuffer_ = VK_NULL_HANDLE; }
        destroyImage(vis_target_);

        destroyMrtBundle(bg_mrt_);
        destroyMrtBundle(fg_mrt_);
        destroyMrtBundle(vp_mrt_);

        if (mrt_render_pass_ != VK_NULL_HANDLE) { vkDestroyRenderPass(dev, mrt_render_pass_, nullptr); mrt_render_pass_ = VK_NULL_HANDLE; }
        if (vis_render_pass_ != VK_NULL_HANDLE) { vkDestroyRenderPass(dev, vis_render_pass_, nullptr); vis_render_pass_ = VK_NULL_HANDLE; }
    }

    last_bound_card_view_ = VK_NULL_HANDLE;
    cached_scene_rev_ = 0;
    initialized_ = false;
    vk_ = nullptr;
}

bool SceneRenderer::createRenderPasses() {
    // 1. MRT Render Pass: 0=Beauty(RGBA8), 1=Depth(R32F), 2=ID(R32U), 3=Normal(RGBA16F), 4=ZBuf(D32F)
    std::array<VkAttachmentDescription, 5> atts{};
    const VkFormat formats[5] = {
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_R32_SFLOAT,
        VK_FORMAT_R32_UINT,
        VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_FORMAT_D32_SFLOAT
    };
    for (int i = 0; i < 4; ++i) {
        atts[i].format = formats[i];
        atts[i].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        atts[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        atts[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        atts[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        atts[i].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    atts[4].format = formats[4];
    atts[4].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[4].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[4].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    atts[4].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[4].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[4].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    atts[4].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    std::array<VkAttachmentReference, 4> color_refs{};
    for (uint32_t i = 0; i < 4; ++i) {
        color_refs[i] = { i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    }
    VkAttachmentReference depth_ref{ 4, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 4;
    sub.pColorAttachments = color_refs.data();
    sub.pDepthStencilAttachment = &depth_ref;

    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;

    VkRenderPassCreateInfo rpci{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rpci.attachmentCount = static_cast<uint32_t>(atts.size());
    rpci.pAttachments = atts.data();
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    rpci.dependencyCount = 2;
    rpci.pDependencies = deps;

    if (vkCreateRenderPass(vk_->device(), &rpci, nullptr, &mrt_render_pass_) != VK_SUCCESS) {
        return false;
    }

    // 2. Visualization + Gizmo Overlay Render Pass (0=Color RGBA8, 1=Viewport D32F loaded)
    std::array<VkAttachmentDescription, 2> vis_atts{};
    vis_atts[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    vis_atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
    vis_atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    vis_atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    vis_atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    vis_atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    vis_atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    vis_atts[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    vis_atts[1].format = VK_FORMAT_D32_SFLOAT;
    vis_atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
    vis_atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    vis_atts[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    vis_atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    vis_atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    vis_atts[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    vis_atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference vis_col_ref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference vis_dep_ref{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

    VkSubpassDescription vsub{};
    vsub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    vsub.colorAttachmentCount = 1;
    vsub.pColorAttachments = &vis_col_ref;
    vsub.pDepthStencilAttachment = &vis_dep_ref;

    VkRenderPassCreateInfo vrpci{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    vrpci.attachmentCount = 2;
    vrpci.pAttachments = vis_atts.data();
    vrpci.subpassCount = 1;
    vrpci.pSubpasses = &vsub;
    vrpci.dependencyCount = 2;
    vrpci.pDependencies = deps;

    return vkCreateRenderPass(vk_->device(), &vrpci, nullptr, &vis_render_pass_) == VK_SUCCESS;
}

bool SceneRenderer::createImage(
    uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage,
    VkImageAspectFlags aspect, ImageResource& out
) {
    out.format = fmt;
    VkImageCreateInfo ici{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = fmt;
    ici.extent = { w, h, 1 };
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vkCreateImage(vk_->device(), &ici, nullptr, &out.image) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(vk_->device(), out.image, &req);
    const uint32_t mt = vk_->findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mt == UINT32_MAX) return false;

    VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mt;
    if (vkAllocateMemory(vk_->device(), &mai, nullptr, &out.memory) != VK_SUCCESS) return false;
    if (vkBindImageMemory(vk_->device(), out.image, out.memory, 0) != VK_SUCCESS) return false;

    VkImageViewCreateInfo ivci{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    ivci.image = out.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = fmt;
    ivci.subresourceRange = { aspect, 0, 1, 0, 1 };
    return vkCreateImageView(vk_->device(), &ivci, nullptr, &out.view) == VK_SUCCESS;
}

void SceneRenderer::destroyImage(ImageResource& img) {
    if (!vk_ || vk_->device() == VK_NULL_HANDLE) return;
    if (img.view != VK_NULL_HANDLE) vkDestroyImageView(vk_->device(), img.view, nullptr);
    if (img.image != VK_NULL_HANDLE) vkDestroyImage(vk_->device(), img.image, nullptr);
    if (img.memory != VK_NULL_HANDLE) vkFreeMemory(vk_->device(), img.memory, nullptr);
    img = {};
}

bool SceneRenderer::createMrtBundle(MrtBundle& bundle) {
    const VkImageUsageFlags col_use = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                      VK_IMAGE_USAGE_SAMPLED_BIT |
                                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!createImage(width_, height_, VK_FORMAT_R8G8B8A8_UNORM, col_use, VK_IMAGE_ASPECT_COLOR_BIT, bundle.beauty) ||
        !createImage(width_, height_, VK_FORMAT_R32_SFLOAT, col_use, VK_IMAGE_ASPECT_COLOR_BIT, bundle.depth) ||
        !createImage(width_, height_, VK_FORMAT_R32_UINT, col_use, VK_IMAGE_ASPECT_COLOR_BIT, bundle.id) ||
        !createImage(width_, height_, VK_FORMAT_R16G16B16A16_SFLOAT, col_use, VK_IMAGE_ASPECT_COLOR_BIT, bundle.normal) ||
        !createImage(width_, height_, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, bundle.zbuf)) {
        return false;
    }

    VkImageView views[5] = {
        bundle.beauty.view, bundle.depth.view, bundle.id.view, bundle.normal.view, bundle.zbuf.view
    };
    VkFramebufferCreateInfo fbci{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    fbci.renderPass = mrt_render_pass_;
    fbci.attachmentCount = 5;
    fbci.pAttachments = views;
    fbci.width = width_;
    fbci.height = height_;
    fbci.layers = 1;
    return vkCreateFramebuffer(vk_->device(), &fbci, nullptr, &bundle.framebuffer) == VK_SUCCESS;
}

void SceneRenderer::destroyMrtBundle(MrtBundle& bundle) {
    if (vk_ && vk_->device() != VK_NULL_HANDLE && bundle.framebuffer != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(vk_->device(), bundle.framebuffer, nullptr);
        bundle.framebuffer = VK_NULL_HANDLE;
    }
    destroyImage(bundle.beauty);
    destroyImage(bundle.depth);
    destroyImage(bundle.id);
    destroyImage(bundle.normal);
    destroyImage(bundle.zbuf);
}

bool SceneRenderer::createCudaExportBuffer(size_t bytes, CudaExportBuffer& out) {
    out.byte_size = bytes;

    VkExternalMemoryBufferCreateInfo ext_bci{ VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO };
    ext_bci.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

    VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bci.pNext = &ext_bci;
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(vk_->device(), &bci, nullptr, &out.vk_buffer) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(vk_->device(), out.vk_buffer, &req);
    const uint32_t mt = vk_->findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mt == UINT32_MAX) return false;

    VkExportMemoryAllocateInfo exp{ VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO };
    exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

    VkMemoryDedicatedAllocateInfo ded{ VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
    ded.pNext = &exp;
    ded.buffer = out.vk_buffer;

    VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    mai.pNext = &ded;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mt;
    if (vkAllocateMemory(vk_->device(), &mai, nullptr, &out.vk_memory) != VK_SUCCESS) return false;
    if (vkBindBufferMemory(vk_->device(), out.vk_buffer, out.vk_memory, 0) != VK_SUCCESS) return false;

    VkMemoryGetWin32HandleInfoKHR hinfo{ VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR };
    hinfo.memory = out.vk_memory;
    hinfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

    HANDLE h = nullptr;
    if (vkGetMemoryWin32HandleKHR(vk_->device(), &hinfo, &h) != VK_SUCCESS || !h) return false;
    out.win32_handle = h;

    cudaExternalMemoryHandleDesc emd{};
    emd.type = cudaExternalMemoryHandleTypeOpaqueWin32;
    emd.handle.win32.handle = h;
    emd.size = req.size;
    cudaExternalMemory_t ext_mem = nullptr;
    if (cudaImportExternalMemory(&ext_mem, &emd) != cudaSuccess) return false;
    out.cuda_ext_mem = ext_mem;

    cudaExternalMemoryBufferDesc mbd{};
    mbd.offset = 0;
    mbd.size = bytes;
    return cudaExternalMemoryGetMappedBuffer(&out.cuda_dev_ptr, ext_mem, &mbd) == cudaSuccess;
}

void SceneRenderer::destroyCudaExportBuffer(CudaExportBuffer& buf) {
    if (buf.cuda_ext_mem) {
        cudaDestroyExternalMemory(static_cast<cudaExternalMemory_t>(buf.cuda_ext_mem));
        buf.cuda_ext_mem = nullptr;
    }
    buf.cuda_dev_ptr = nullptr;
    if (buf.win32_handle) {
        CloseHandle(static_cast<HANDLE>(buf.win32_handle));
        buf.win32_handle = nullptr;
    }
    if (vk_ && vk_->device() != VK_NULL_HANDLE) {
        if (buf.vk_buffer != VK_NULL_HANDLE) vkDestroyBuffer(vk_->device(), buf.vk_buffer, nullptr);
        if (buf.vk_memory != VK_NULL_HANDLE) vkFreeMemory(vk_->device(), buf.vk_memory, nullptr);
    }
    buf = {};
}

bool SceneRenderer::createPipelinesAndDescriptors() {
    VkDevice dev = vk_->device();

    // 1. Descriptor Set Layouts
    {
        VkDescriptorSetLayoutBinding b0{ 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
        VkDescriptorSetLayoutCreateInfo ci{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        ci.bindingCount = 1;
        ci.pBindings = &b0;
        if (vkCreateDescriptorSetLayout(dev, &ci, nullptr, &scene_ds_layout_) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayoutBinding b[3] = {
            { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
            { 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,  1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 2, VK_DESCRIPTOR_TYPE_SAMPLER,        1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
        };
        VkDescriptorSetLayoutCreateInfo ci{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        ci.bindingCount = 3;
        ci.pBindings = b;
        if (vkCreateDescriptorSetLayout(dev, &ci, nullptr, &card_ds_layout_) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayoutBinding b[4] = {
            { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 3, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
        };
        VkDescriptorSetLayoutCreateInfo ci{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        ci.bindingCount = 4;
        ci.pBindings = b;
        if (vkCreateDescriptorSetLayout(dev, &ci, nullptr, &vis_ds_layout_) != VK_SUCCESS) return false;
    }

    // Allocate descriptor sets
    {
        VkDescriptorSetLayout layouts[5] = { scene_ds_layout_, card_ds_layout_, vis_ds_layout_, vis_ds_layout_, vis_ds_layout_ };
        VkDescriptorSetAllocateInfo ai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = vk_->descriptorPool();
        ai.descriptorSetCount = 5;
        ai.pSetLayouts = layouts;
        VkDescriptorSet sets[5]{};
        if (vkAllocateDescriptorSets(dev, &ai, sets) != VK_SUCCESS) return false;
        scene_ds_ = sets[0];
        card_ds_ = sets[1];
        vis_ds_bg_ = sets[2];
        vis_ds_fg_ = sets[3];
        vis_ds_vp_ = sets[4];
    }

    // Bind UBO to scene_ds_ and card_ds_
    {
        VkDescriptorBufferInfo dbi{ ubo_buffer_, 0, sizeof(SceneUBOData) };
        VkWriteDescriptorSet w[2]{};
        for (int i = 0; i < 2; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = (i == 0) ? scene_ds_ : card_ds_;
            w[i].dstBinding = 0;
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            w[i].pBufferInfo = &dbi;
        }
        vkUpdateDescriptorSets(dev, 2, w, 0, nullptr);
    }

    // Bind MRT views to vis_ds_{bg,fg,vp}
    auto bindVisSet = [&](VkDescriptorSet ds, const MrtBundle& m) {
        VkDescriptorImageInfo imgs[4] = {
            { VK_NULL_HANDLE, m.beauty.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { VK_NULL_HANDLE, m.depth.view,  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { VK_NULL_HANDLE, m.id.view,     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { VK_NULL_HANDLE, m.normal.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        };
        VkWriteDescriptorSet w[4]{};
        for (uint32_t i = 0; i < 4; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = ds;
            w[i].dstBinding = i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            w[i].pImageInfo = &imgs[i];
        }
        vkUpdateDescriptorSets(dev, 4, w, 0, nullptr);
    };
    bindVisSet(vis_ds_bg_, bg_mrt_);
    bindVisSet(vis_ds_fg_, fg_mrt_);
    bindVisSet(vis_ds_vp_, vp_mrt_);

    // 2. Pipeline Layouts
    auto makeLayout = [&](VkDescriptorSetLayout dsl, uint32_t pc_bytes, VkPipelineLayout& out) -> bool {
        VkPushConstantRange pcr{ VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, pc_bytes };
        VkPipelineLayoutCreateInfo ci{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        ci.setLayoutCount = 1;
        ci.pSetLayouts = &dsl;
        ci.pushConstantRangeCount = pc_bytes > 0 ? 1 : 0;
        ci.pPushConstantRanges = pc_bytes > 0 ? &pcr : nullptr;
        return vkCreatePipelineLayout(dev, &ci, nullptr, &out) == VK_SUCCESS;
    };
    if (!makeLayout(scene_ds_layout_, sizeof(ObjectPushData), scene_pipe_layout_) ||
        !makeLayout(card_ds_layout_, sizeof(CardPushData), card_pipe_layout_) ||
        !makeLayout(scene_ds_layout_, sizeof(GizmoPushData), gizmo_pipe_layout_) ||
        !makeLayout(vis_ds_layout_, sizeof(VisPushData), vis_pipe_layout_)) {
        return false;
    }

    // 3. Shader Modules & Pipelines
    VkShaderModule sm_v = createShaderModule(dev, spv::kSceneMrtVertSpv.data(), spv::kSceneMrtVertSpv.size());
    VkShaderModule sm_f = createShaderModule(dev, spv::kSceneMrtFragSpv.data(), spv::kSceneMrtFragSpv.size());
    VkShaderModule cc_v = createShaderModule(dev, spv::kCameraCardVertSpv.data(), spv::kCameraCardVertSpv.size());
    VkShaderModule cc_f = createShaderModule(dev, spv::kCameraCardFragSpv.data(), spv::kCameraCardFragSpv.size());
    VkShaderModule gg_v = createShaderModule(dev, spv::kGridGizmoVertSpv.data(), spv::kGridGizmoVertSpv.size());
    VkShaderModule gg_f = createShaderModule(dev, spv::kGridGizmoFragSpv.data(), spv::kGridGizmoFragSpv.size());
    VkShaderModule av_v = createShaderModule(dev, spv::kAovVisVertSpv.data(), spv::kAovVisVertSpv.size());
    VkShaderModule av_f = createShaderModule(dev, spv::kAovVisFragSpv.data(), spv::kAovVisFragSpv.size());

    auto cleanupMods = [&]() {
        for (auto m : { sm_v, sm_f, cc_v, cc_f, gg_v, gg_f, av_v, av_f }) {
            if (m != VK_NULL_HANDLE) vkDestroyShaderModule(dev, m, nullptr);
        }
    };

    if (!sm_v || !sm_f || !cc_v || !cc_f || !gg_v || !gg_f || !av_v || !av_f) {
        cleanupMods();
        return false;
    }

    VkPipelineInputAssemblyStateCreateInfo tri_ia{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    tri_ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineInputAssemblyStateCreateInfo line_ia{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    line_ia.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;

    VkViewport vp{ 0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f };
    VkRect2D sc{ { 0, 0 }, { width_, height_ } };
    VkPipelineViewportStateCreateInfo vps{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vps.viewportCount = 1; vps.pViewports = &vp;
    vps.scissorCount = 1; vps.pScissors = &sc;

    VkPipelineRasterizationStateCreateInfo rast{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rast.polygonMode = VK_POLYGON_MODE_FILL;
    rast.cullMode = VK_CULL_MODE_NONE; // Supports thin USD planes & arbitrary winding meshes cleanly
    rast.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rast.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds_rw{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds_rw.depthTestEnable = VK_TRUE;
    ds_rw.depthWriteEnable = VK_TRUE;
    ds_rw.depthCompareOp = VK_COMPARE_OP_LESS;

    VkPipelineDepthStencilStateCreateInfo ds_ro = ds_rw;
    ds_ro.depthWriteEnable = VK_FALSE;

    VkPipelineDepthStencilStateCreateInfo ds_off{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds_off.depthTestEnable = VK_FALSE;
    ds_off.depthWriteEnable = VK_FALSE;

    // MRT blend state: ALL 4 attachments MUST have blendEnable = VK_FALSE (especially R32_UINT!)
    std::array<VkPipelineColorBlendAttachmentState, 4> mrt_blends{};
    for (auto& b : mrt_blends) {
        b.blendEnable = VK_FALSE;
        b.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    }
    VkPipelineColorBlendStateCreateInfo mrt_cb{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    mrt_cb.attachmentCount = 4;
    mrt_cb.pAttachments = mrt_blends.data();

    VkPipelineColorBlendAttachmentState single_blend{};
    single_blend.blendEnable = VK_FALSE;
    single_blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                  VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo single_cb{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    single_cb.attachmentCount = 1;
    single_cb.pAttachments = &single_blend;

    // A) scene_mrt_pipeline_
    {
        VkPipelineShaderStageCreateInfo st[2] = {
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, sm_v, "main", nullptr },
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, sm_f, "main", nullptr },
        };
        VkVertexInputBindingDescription vbd{ 0, sizeof(Vertex3D), VK_VERTEX_INPUT_RATE_VERTEX };
        VkVertexInputAttributeDescription vad[3] = {
            { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex3D, pos) },
            { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex3D, normal) },
            { 2, 0, VK_FORMAT_R32G32_SFLOAT,    offsetof(Vertex3D, uv) },
        };
        VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        vi.vertexBindingDescriptionCount = 1; vi.pVertexBindingDescriptions = &vbd;
        vi.vertexAttributeDescriptionCount = 3; vi.pVertexAttributeDescriptions = vad;

        VkGraphicsPipelineCreateInfo pci{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        pci.stageCount = 2; pci.pStages = st;
        pci.pVertexInputState = &vi;
        pci.pInputAssemblyState = &tri_ia;
        pci.pViewportState = &vps;
        pci.pRasterizationState = &rast;
        pci.pMultisampleState = &ms;
        pci.pDepthStencilState = &ds_rw;
        pci.pColorBlendState = &mrt_cb;
        pci.layout = scene_pipe_layout_;
        pci.renderPass = mrt_render_pass_;
        if (vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pci, nullptr, &scene_mrt_pipeline_) != VK_SUCCESS) {
            cleanupMods(); return false;
        }
    }

    // B) camera_card_pipeline_ (vertex-bufferless quad via SV_VertexID)
    {
        VkPipelineShaderStageCreateInfo st[2] = {
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, cc_v, "main", nullptr },
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, cc_f, "main", nullptr },
        };
        VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        VkGraphicsPipelineCreateInfo pci{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        pci.stageCount = 2; pci.pStages = st;
        pci.pVertexInputState = &vi;
        pci.pInputAssemblyState = &tri_ia;
        pci.pViewportState = &vps;
        pci.pRasterizationState = &rast;
        pci.pMultisampleState = &ms;
        pci.pDepthStencilState = &ds_rw;
        pci.pColorBlendState = &mrt_cb;
        pci.layout = card_pipe_layout_;
        pci.renderPass = mrt_render_pass_;
        if (vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pci, nullptr, &camera_card_pipeline_) != VK_SUCCESS) {
            cleanupMods(); return false;
        }
    }

    // C) grid_gizmo_pipeline_ (rendered in vis_render_pass_ depth-tested against Viewport D32)
    {
        VkPipelineShaderStageCreateInfo st[2] = {
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, gg_v, "main", nullptr },
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, gg_f, "main", nullptr },
        };
        VkVertexInputBindingDescription vbd{ 0, sizeof(GizmoVertex), VK_VERTEX_INPUT_RATE_VERTEX };
        VkVertexInputAttributeDescription vad[2] = {
            { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GizmoVertex, pos) },
            { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GizmoVertex, color) },
        };
        VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        vi.vertexBindingDescriptionCount = 1; vi.pVertexBindingDescriptions = &vbd;
        vi.vertexAttributeDescriptionCount = 2; vi.pVertexAttributeDescriptions = vad;

        VkGraphicsPipelineCreateInfo pci{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        pci.stageCount = 2; pci.pStages = st;
        pci.pVertexInputState = &vi;
        pci.pInputAssemblyState = &line_ia;
        pci.pViewportState = &vps;
        pci.pRasterizationState = &rast;
        pci.pMultisampleState = &ms;
        pci.pDepthStencilState = &ds_ro;
        pci.pColorBlendState = &single_cb;
        pci.layout = gizmo_pipe_layout_;
        pci.renderPass = vis_render_pass_;
        if (vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pci, nullptr, &grid_gizmo_pipeline_) != VK_SUCCESS) {
            cleanupMods(); return false;
        }
    }

    // D) aov_vis_pipeline_ (fullscreen triangle in vis_render_pass_)
    {
        VkPipelineShaderStageCreateInfo st[2] = {
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, av_v, "main", nullptr },
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, av_f, "main", nullptr },
        };
        VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        VkGraphicsPipelineCreateInfo pci{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        pci.stageCount = 2; pci.pStages = st;
        pci.pVertexInputState = &vi;
        pci.pInputAssemblyState = &tri_ia;
        pci.pViewportState = &vps;
        pci.pRasterizationState = &rast;
        pci.pMultisampleState = &ms;
        pci.pDepthStencilState = &ds_off;
        pci.pColorBlendState = &single_cb;
        pci.layout = vis_pipe_layout_;
        pci.renderPass = vis_render_pass_;
        if (vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pci, nullptr, &aov_vis_pipeline_) != VK_SUCCESS) {
            cleanupMods(); return false;
        }
    }

    cleanupMods();
    return true;
}

bool SceneRenderer::createStaticGridMesh() {
    // 1. Metric 12m x 12m stage grid
    std::vector<GizmoVertex> gv;
    std::vector<uint32_t> gi;
    for (int i = -6; i <= 6; ++i) {
        const float p = static_cast<float>(i);
        const glm::vec3 col = (i == 0) ? glm::vec3(0.08f, 0.72f, 0.50f) : glm::vec3(0.22f, 0.24f, 0.28f);
        const uint32_t b = static_cast<uint32_t>(gv.size());
        gv.push_back({ { -6.0f, 0.002f, p }, col });
        gv.push_back({ {  6.0f, 0.002f, p }, col });
        gv.push_back({ { p, 0.002f, -6.0f }, col });
        gv.push_back({ { p, 0.002f,  6.0f }, col });
        gi.insert(gi.end(), { b, b + 1, b + 2, b + 3 });
    }
    stage_grid_mesh_.index_count = static_cast<uint32_t>(gi.size());
    if (!uploadDeviceLocalBuffer(*vk_, gv.data(), gv.size() * sizeof(GizmoVertex),
                                 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, stage_grid_mesh_.vb, stage_grid_mesh_.vb_mem) ||
        !uploadDeviceLocalBuffer(*vk_, gi.data(), gi.size() * sizeof(uint32_t),
                                 VK_BUFFER_USAGE_INDEX_BUFFER_BIT, stage_grid_mesh_.ib, stage_grid_mesh_.ib_mem)) {
        return false;
    }

    // 2. Cinema Camera 3D Frustum wireframe (pointing along -Z in local camera space)
    const float w = 0.48f, h = 0.27f, d = 0.85f;
    const glm::vec3 fc(0.06f, 0.75f, 0.52f);
    const glm::vec3 ac(0.96f, 0.65f, 0.12f);
    std::vector<GizmoVertex> fv = {
        { {0,0,0}, ac }, { {-w,-h,-d}, fc }, { { w,-h,-d}, fc }, { { w, h,-d}, fc }, { {-w, h,-d}, fc },
        { {-0.12f, h*0.4f, 0.1f}, ac }, { {0.12f, h*0.4f, 0.1f}, ac }
    };
    std::vector<uint32_t> fi = {
        0,1, 0,2, 0,3, 0,4,
        1,2, 2,3, 3,4, 4,1,
        5,6
    };
    frustum_mesh_.index_count = static_cast<uint32_t>(fi.size());
    return uploadDeviceLocalBuffer(*vk_, fv.data(), fv.size() * sizeof(GizmoVertex),
                                   VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, frustum_mesh_.vb, frustum_mesh_.vb_mem) &&
           uploadDeviceLocalBuffer(*vk_, fi.data(), fi.size() * sizeof(uint32_t),
                                   VK_BUFFER_USAGE_INDEX_BUFFER_BIT, frustum_mesh_.ib, frustum_mesh_.ib_mem);
}

void SceneRenderer::destroyAllMeshes() {
    if (!vk_ || vk_->device() == VK_NULL_HANDLE) return;
    VkDevice dev = vk_->device();
    for (auto& kv : gpu_meshes_) {
        if (kv.second.vb != VK_NULL_HANDLE) vkDestroyBuffer(dev, kv.second.vb, nullptr);
        if (kv.second.vb_mem != VK_NULL_HANDLE) vkFreeMemory(dev, kv.second.vb_mem, nullptr);
        if (kv.second.ib != VK_NULL_HANDLE) vkDestroyBuffer(dev, kv.second.ib, nullptr);
        if (kv.second.ib_mem != VK_NULL_HANDLE) vkFreeMemory(dev, kv.second.ib_mem, nullptr);
    }
    gpu_meshes_.clear();
}

void SceneRenderer::syncSceneMeshes(const std::vector<SceneObject>& objects, uint64_t scene_rev) {
    if (scene_rev == cached_scene_rev_) return;
    vk_->waitIdle();
    destroyAllMeshes();

    for (const auto& obj : objects) {
        if (obj.vertices.empty() || obj.indices.empty()) continue;
        GpuMesh gm{};
        gm.index_count = static_cast<uint32_t>(obj.indices.size());
        const bool ok = uploadDeviceLocalBuffer(
            *vk_, obj.vertices.data(), obj.vertices.size() * sizeof(Vertex3D),
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, gm.vb, gm.vb_mem) &&
            uploadDeviceLocalBuffer(
                *vk_, obj.indices.data(), obj.indices.size() * sizeof(uint32_t),
                VK_BUFFER_USAGE_INDEX_BUFFER_BIT, gm.ib, gm.ib_mem);
        if (ok) {
            gpu_meshes_[obj.object_id] = gm;
        }
    }
    cached_scene_rev_ = scene_rev;
}

void SceneRenderer::updateCameraCardBinding(const SharedGpuFrame& camera_frame) {
    if (!camera_frame.isValid()) return;
    VkImageView view = camera_frame.displayImageView();
    if (view == VK_NULL_HANDLE || view == last_bound_card_view_) return;

    VkDescriptorImageInfo img_info{ VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo samp_info{ camera_frame.displaySampler(), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };

    VkWriteDescriptorSet w[2]{};
    w[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[0].dstSet = card_ds_;
    w[0].dstBinding = 1;
    w[0].descriptorCount = 1;
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    w[0].pImageInfo = &img_info;

    w[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[1].dstSet = card_ds_;
    w[1].dstBinding = 2;
    w[1].descriptorCount = 1;
    w[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    w[1].pImageInfo = &samp_info;

    vkUpdateDescriptorSets(vk_->device(), 2, w, 0, nullptr);
    last_bound_card_view_ = view;
}

void SceneRenderer::recordMrtPass(
    VkCommandBuffer cmd,
    const MrtBundle& target,
    const std::vector<const SceneObject*>& draw_list,
    const SceneManager& scene,
    const CameraPose6DoF& tracked_pose,
    bool draw_camera_card,
    const glm::vec3& active_cam_pos
) {
    std::array<VkClearValue, 5> clears{};
    clears[0].color.float32[0] = 0.0f;
    clears[0].color.float32[1] = 0.0f;
    clears[0].color.float32[2] = 0.0f;
    clears[0].color.float32[3] = 0.0f; // Empty pixels have alpha=0 for FG holdout
    clears[1].color.float32[0] = 1e6f; // Linear Depth sentinel
    clears[2].color.uint32[0]  = 0U;   // Empty ID = 0
    clears[3].color.float32[0] = 0.0f;
    clears[4].depthStencil     = { 1.0f, 0 };

    VkRenderPassBeginInfo rpbi{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rpbi.renderPass = mrt_render_pass_;
    rpbi.framebuffer = target.framebuffer;
    rpbi.renderArea = { { 0, 0 }, { width_, height_ } };
    rpbi.clearValueCount = static_cast<uint32_t>(clears.size());
    rpbi.pClearValues = clears.data();

    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scene_mrt_pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scene_pipe_layout_, 0, 1, &scene_ds_, 0, nullptr);

    for (const SceneObject* obj : draw_list) {
        auto it = gpu_meshes_.find(obj->object_id);
        if (it == gpu_meshes_.end() || it->second.index_count == 0) continue;

        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &it->second.vb, &off);
        vkCmdBindIndexBuffer(cmd, it->second.ib, 0, VK_INDEX_TYPE_UINT32);

        ObjectPushData pc{};
        pc.model = obj->transform;
        pc.base_color = obj->base_color;
        pc.roughness = obj->roughness;
        pc.metallic = obj->metallic;
        pc.packed_id = obj->packedId();
        pc.layer_tag = static_cast<uint32_t>(obj->layer);

        vkCmdPushConstants(cmd, scene_pipe_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(pc), &pc);
        vkCmdDrawIndexed(cmd, it->second.index_count, 1, 0, 0, 0);
    }

    if (draw_camera_card && last_bound_card_view_ != VK_NULL_HANDLE) {
        const auto& card = scene.actorCard();
        glm::mat4 card_model(1.0f);
        card_model = glm::translate(card_model, card.position_m);

        glm::vec3 look_target = card.face_camera ? active_cam_pos : glm::vec3(tracked_pose.position_m);
        glm::vec2 d(look_target.x - card.position_m.x, look_target.z - card.position_m.z);
        float yaw_rad = 0.0f;
        if (glm::dot(d, d) > 1e-4f) {
            yaw_rad = std::atan2(d.x, d.y);
        }
        card_model = glm::rotate(card_model, yaw_rad, glm::vec3(0, 1, 0));
        card_model = glm::scale(card_model, glm::vec3(card.height_m * card.aspect, card.height_m, 1.0f));

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, camera_card_pipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, card_pipe_layout_, 0, 1, &card_ds_, 0, nullptr);

        CardPushData cpc{};
        cpc.model = card_model;
        cpc.packed_id = kActorCardPackedId;
        cpc.key_mode = card.key_mode;
        cpc.chroma_thresh = card.chroma_thresh;
        vkCmdPushConstants(cmd, card_pipe_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(cpc), &cpc);
        vkCmdDraw(cmd, 6, 1, 0, 0);
    }

    vkCmdEndRenderPass(cmd);
}

bool SceneRenderer::renderAllPasses(
    const SceneManager& scene,
    const CameraPose6DoF& tracked_pose,
    const SharedGpuFrame& camera_frame,
    const RenderParams& params,
    RenderStats& out_stats
) {
    if (!initialized_) return false;
    const auto t0 = std::chrono::steady_clock::now();

    const auto objects = scene.snapshotObjects();
    const auto lights = scene.snapshotLights();
    syncSceneMeshes(objects, scene.revision());
    updateCameraCardBinding(camera_frame);

    // Split objects into BG vs FG vs All
    std::vector<const SceneObject*> bg_list;
    std::vector<const SceneObject*> fg_list;
    std::vector<const SceneObject*> all_list;
    const auto& card = scene.actorCard();
    const glm::vec3 cam_pos_tracked = tracked_pose.valid
        ? glm::vec3(tracked_pose.position_m)
        : glm::vec3(0.0f, 1.55f, 3.8f);
    const float actor_dist = glm::length(card.position_m - cam_pos_tracked);

    for (const auto& obj : objects) {
        if (!obj.visible) continue;
        all_list.push_back(&obj);
        if (obj.layer == SceneLayerTag::Foreground) {
            fg_list.push_back(&obj);
        } else if (card.auto_depth_split && obj.layer == SceneLayerTag::Background) {
            const glm::vec3 obj_pos(obj.transform[3]);
            if (glm::length(obj_pos - cam_pos_tracked) < actor_dist) {
                fg_list.push_back(&obj);
            } else {
                bg_list.push_back(&obj);
            }
        } else {
            bg_list.push_back(&obj);
        }
    }

    // Compute camera matrices
    glm::mat4 view(1.0f);
    glm::mat4 proj(1.0f);
    glm::vec3 active_cam_pos(0.0f, 1.6f, 4.0f);
    const float aspect = static_cast<float>(width_) / static_cast<float>(height_);

    if (params.camera_mode == ViewportCameraMode::CameraComposition && tracked_pose.valid) {
        active_cam_pos = glm::vec3(tracked_pose.position_m);
        const glm::mat3 rot = glm::mat3_cast(glm::normalize(tracked_pose.orientation));
        const glm::vec3 fwd = rot * glm::vec3(0.0f, 0.0f, -1.0f);
        const glm::vec3 up = rot * glm::vec3(0.0f, 1.0f, 0.0f);
        view = glm::lookAtRH(active_cam_pos, active_cam_pos + fwd, up);
        const float focal = std::max(8.0f, static_cast<float>(tracked_pose.focal_length_mm));
        const float fov_y = 2.0f * std::atan(20.25f / (2.0f * focal));
        proj = glm::perspectiveRH_ZO(fov_y, aspect, 0.08f, 120.0f);
    } else {
        const float yaw = glm::radians(params.orbit_yaw_deg);
        const float pitch = glm::radians(std::clamp(params.orbit_pitch_deg, -85.0f, 85.0f));
        const float d = std::max(0.5f, params.orbit_distance_m);
        glm::vec3 offset(
            d * std::cos(pitch) * std::sin(yaw),
            -d * std::sin(pitch),
            d * std::cos(pitch) * std::cos(yaw)
        );
        active_cam_pos = params.orbit_target_m + offset;
        view = glm::lookAtRH(active_cam_pos, params.orbit_target_m, glm::vec3(0, 1, 0));
        proj = glm::perspectiveRH_ZO(glm::radians(46.0f), aspect, 0.08f, 120.0f);
    }
    proj[1][1] *= -1.0f; // Vulkan NDC Y-down

    SceneUBOData ubo{};
    ubo.view = view;
    ubo.proj = proj;
    ubo.cam_pos = glm::vec4(active_cam_pos, 1.0f);
    ubo.key_light_dir = glm::vec4(glm::normalize(glm::vec3(0.45f, 0.85f, 0.50f)), 0.0f);
    ubo.key_light_color = glm::vec4(1.0f, 0.96f, 0.90f, 1.30f);
    ubo.fill_light_dir = glm::vec4(glm::normalize(glm::vec3(-0.6f, 0.4f, 0.55f)), 0.0f);
    ubo.fill_light_color = glm::vec4(0.35f, 0.55f, 0.75f, 0.60f);
    if (!lights.empty()) {
        ubo.key_light_dir = glm::vec4(glm::normalize(lights[0].direction_or_pos), 0.0f);
        ubo.key_light_color = glm::vec4(lights[0].color, lights[0].intensity);
    }
    if (lights.size() > 1) {
        ubo.fill_light_dir = glm::vec4(glm::normalize(lights[1].direction_or_pos), 0.0f);
        ubo.fill_light_color = glm::vec4(lights[1].color, lights[1].intensity);
    }
    std::memcpy(ubo_mapped_, &ubo, sizeof(ubo));

    // Record BG + FG + Viewport MRT + Vis/Gizmo + CUDA Export copies in ONE command buffer
    VkCommandBufferAllocateInfo alloc{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandPool = vk_->commandPool();
    alloc.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(vk_->device(), &alloc, &cmd);

    VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);

    // 1. BG MRT Pass (clean 3D BG/ShadowCatcher/Reflector)
    recordMrtPass(cmd, bg_mrt_, bg_list, scene, tracked_pose, false, active_cam_pos);

    // 2. FG MRT Pass (clean 3D FG occlusion geometry)
    recordMrtPass(cmd, fg_mrt_, fg_list, scene, tracked_pose, false, active_cam_pos);

    // 3. Viewport MRT Pass (Combined Scene + optional 3D Masked Camera Video Card)
    recordMrtPass(cmd, vp_mrt_, all_list, scene, tracked_pose,
                  params.show_camera_card && card.enabled, active_cam_pos);

    // 4. Visualization + Gizmo Overlay Pass into vis_target_
    {
        VkClearValue vclear{};
        vclear.color.float32[0] = 0.035f;
        vclear.color.float32[1] = 0.035f;
        vclear.color.float32[2] = 0.043f;
        vclear.color.float32[3] = 1.0f;

        VkRenderPassBeginInfo vrp{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        vrp.renderPass = vis_render_pass_;
        vrp.framebuffer = vis_framebuffer_;
        vrp.renderArea = { { 0, 0 }, { width_, height_ } };
        vrp.clearValueCount = 1;
        vrp.pClearValues = &vclear;
        vkCmdBeginRenderPass(cmd, &vrp, VK_SUBPASS_CONTENTS_INLINE);

        VkDescriptorSet vis_ds = vis_ds_vp_;
        uint32_t vis_mode = 0;
        switch (params.inspect_mode) {
            case PassInspectMode::Composite:  vis_ds = vis_ds_vp_; vis_mode = 0; break;
            case PassInspectMode::BgBeauty:   vis_ds = vis_ds_bg_; vis_mode = 0; break;
            case PassInspectMode::FgBeauty:   vis_ds = vis_ds_fg_; vis_mode = 0; break;
            case PassInspectMode::BgDepth:    vis_ds = vis_ds_bg_; vis_mode = 1; break;
            case PassInspectMode::FgDepth:    vis_ds = vis_ds_fg_; vis_mode = 1; break;
            case PassInspectMode::BgObjectId: vis_ds = vis_ds_bg_; vis_mode = 2; break;
            case PassInspectMode::FgObjectId: vis_ds = vis_ds_fg_; vis_mode = 2; break;
            case PassInspectMode::Normals:    vis_ds = vis_ds_vp_; vis_mode = 3; break;
            case PassInspectMode::FgAlpha:    vis_ds = vis_ds_fg_; vis_mode = 4; break;
        }

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, aov_vis_pipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vis_pipe_layout_, 0, 1, &vis_ds, 0, nullptr);
        VisPushData vpc{ vis_mode, params.max_depth_vis_m, width_, height_ };
        vkCmdPushConstants(cmd, vis_pipe_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(vpc), &vpc);
        vkCmdDraw(cmd, 3, 1, 0, 0);

        if (params.inspect_mode == PassInspectMode::Composite &&
            params.camera_mode == ViewportCameraMode::DirectorOrbit) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, grid_gizmo_pipeline_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gizmo_pipe_layout_, 0, 1, &scene_ds_, 0, nullptr);

            if (params.show_stage_grid) {
                VkDeviceSize off = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &stage_grid_mesh_.vb, &off);
                vkCmdBindIndexBuffer(cmd, stage_grid_mesh_.ib, 0, VK_INDEX_TYPE_UINT32);
                GizmoPushData gpc{ glm::mat4(1.0f), glm::vec4(1.0f) };
                vkCmdPushConstants(cmd, gizmo_pipe_layout_,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(gpc), &gpc);
                vkCmdDrawIndexed(cmd, stage_grid_mesh_.index_count, 1, 0, 0, 0);
            }

            if (params.show_camera_frustum) {
                glm::mat4 fmodel(1.0f);
                fmodel = glm::translate(fmodel, cam_pos_tracked);
                if (tracked_pose.valid) {
                    fmodel = fmodel * glm::mat4_cast(glm::quat(glm::normalize(tracked_pose.orientation)));
                }
                VkDeviceSize off = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &frustum_mesh_.vb, &off);
                vkCmdBindIndexBuffer(cmd, frustum_mesh_.ib, 0, VK_INDEX_TYPE_UINT32);
                GizmoPushData gpc{ fmodel, glm::vec4(1.0f) };
                vkCmdPushConstants(cmd, gizmo_pipe_layout_,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(gpc), &gpc);
                vkCmdDrawIndexed(cmd, frustum_mesh_.index_count, 1, 0, 0, 0);
            }
        }

        vkCmdEndRenderPass(cmd);
    }

    // 5. Zero-Copy GPU Image -> CUDA External Buffer copies for BG & FG AI passes
    if (params.export_cuda_aovs) {
        auto copyImgToCudaBuf = [&](VkImage img, VkBuffer dst_buf) {
            cmdBarrierImage(cmd, img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            VkBufferImageCopy reg{};
            reg.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            reg.imageExtent = { width_, height_, 1 };
            vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_buf, 1, &reg);
            cmdBarrierImage(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT);
        };

        copyImgToCudaBuf(bg_mrt_.beauty.image, cuda_bg_beauty_.vk_buffer);
        copyImgToCudaBuf(bg_mrt_.depth.image,  cuda_bg_depth_.vk_buffer);
        copyImgToCudaBuf(bg_mrt_.id.image,     cuda_bg_id_.vk_buffer);
        copyImgToCudaBuf(fg_mrt_.beauty.image, cuda_fg_beauty_.vk_buffer);
        copyImgToCudaBuf(fg_mrt_.depth.image,  cuda_fg_depth_.vk_buffer);
        copyImgToCudaBuf(fg_mrt_.id.image,     cuda_fg_id_.vk_buffer);
    }

    vkEndCommandBuffer(cmd);

    const auto t_rec = std::chrono::steady_clock::now();

    VkFenceCreateInfo fci{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence = VK_NULL_HANDLE;
    vkCreateFence(vk_->device(), &fci, nullptr, &fence);

    VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    const VkResult res = vkQueueSubmit(vk_->graphicsQueue(), 1, &si, fence);
    if (res == VK_SUCCESS) {
        vkWaitForFences(vk_->device(), 1, &fence, VK_TRUE, UINT64_MAX);
    }
    vkDestroyFence(vk_->device(), fence, nullptr);
    vkFreeCommandBuffers(vk_->device(), vk_->commandPool(), 1, &cmd);

    const auto t_end = std::chrono::steady_clock::now();
    out_stats.render_mrt_ms = std::chrono::duration<double, std::milli>(t_rec - t0).count();
    out_stats.cuda_export_ms = params.export_cuda_aovs
        ? std::chrono::duration<double, std::milli>(t_end - t_rec).count()
        : 0.0;
    out_stats.total_ms = std::chrono::duration<double, std::milli>(t_end - t0).count();
    out_stats.bg_draw_calls = static_cast<uint32_t>(bg_list.size());
    out_stats.fg_draw_calls = static_cast<uint32_t>(fg_list.size());
    out_stats.width = width_;
    out_stats.height = height_;
    return res == VK_SUCCESS;
}

AovCudaPointers SceneRenderer::cudaAovs() const {
    AovCudaPointers p{};
    p.bg_beauty_rgba8 = cuda_bg_beauty_.cuda_dev_ptr;
    p.bg_depth_r32f = cuda_bg_depth_.cuda_dev_ptr;
    p.bg_id_r32u = cuda_bg_id_.cuda_dev_ptr;
    p.fg_beauty_rgba8 = cuda_fg_beauty_.cuda_dev_ptr;
    p.fg_depth_r32f = cuda_fg_depth_.cuda_dev_ptr;
    p.fg_id_r32u = cuda_fg_id_.cuda_dev_ptr;
    p.width = width_;
    p.height = height_;
    return p;
}

namespace {

template <typename T>
bool readbackCudaPixel(const void* dev_ptr, uint32_t w, uint32_t h, uint32_t x, uint32_t y, T& out_val) {
    if (!dev_ptr || x >= w || y >= h) return false;
    const size_t idx = static_cast<size_t>(y) * w + x;
    return cudaMemcpy(&out_val, static_cast<const T*>(dev_ptr) + idx, sizeof(T), cudaMemcpyDeviceToHost) == cudaSuccess;
}

} // namespace

bool SceneRenderer::readbackBgBeautyPixel(uint32_t x, uint32_t y, uint8_t out_rgba[4]) const {
    uint32_t packed = 0;
    if (!readbackCudaPixel(cuda_bg_beauty_.cuda_dev_ptr, width_, height_, x, y, packed)) return false;
    std::memcpy(out_rgba, &packed, 4);
    return true;
}

bool SceneRenderer::readbackBgDepthPixel(uint32_t x, uint32_t y, float& out_depth) const {
    return readbackCudaPixel(cuda_bg_depth_.cuda_dev_ptr, width_, height_, x, y, out_depth);
}

bool SceneRenderer::readbackBgIdPixel(uint32_t x, uint32_t y, uint32_t& out_id) const {
    return readbackCudaPixel(cuda_bg_id_.cuda_dev_ptr, width_, height_, x, y, out_id);
}

bool SceneRenderer::readbackFgBeautyPixel(uint32_t x, uint32_t y, uint8_t out_rgba[4]) const {
    uint32_t packed = 0;
    if (!readbackCudaPixel(cuda_fg_beauty_.cuda_dev_ptr, width_, height_, x, y, packed)) return false;
    std::memcpy(out_rgba, &packed, 4);
    return true;
}

bool SceneRenderer::readbackFgDepthPixel(uint32_t x, uint32_t y, float& out_depth) const {
    return readbackCudaPixel(cuda_fg_depth_.cuda_dev_ptr, width_, height_, x, y, out_depth);
}

bool SceneRenderer::readbackFgIdPixel(uint32_t x, uint32_t y, uint32_t& out_id) const {
    return readbackCudaPixel(cuda_fg_id_.cuda_dev_ptr, width_, height_, x, y, out_id);
}

} // namespace abuxr
