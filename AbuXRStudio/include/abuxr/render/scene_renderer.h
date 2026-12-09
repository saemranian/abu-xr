#pragma once

#include "abuxr/scene/scene_types.h"
#include "abuxr/types.h"
#include "abuxr/vulkan_context.h"
#include "abuxr/vulkan_cuda_interop.h"

#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace abuxr {

enum class ViewportCameraMode : int {
    DirectorOrbit = 0,
    CameraComposition = 1,
};

enum class PassInspectMode : int {
    Composite = 0,
    BgBeauty,
    FgBeauty,
    BgDepth,
    FgDepth,
    BgObjectId,
    FgObjectId,
    Normals,
    FgAlpha,
};

struct RenderParams {
    ViewportCameraMode camera_mode = ViewportCameraMode::DirectorOrbit;
    PassInspectMode inspect_mode = PassInspectMode::Composite;
    bool show_camera_card = true;
    bool show_camera_frustum = true;
    bool show_stage_grid = true;
    bool export_cuda_aovs = true;
    float max_depth_vis_m = 12.0f;

    // Director orbit camera parameters (Y-up right-handed)
    float orbit_yaw_deg = 28.0f;
    float orbit_pitch_deg = -18.0f;
    float orbit_distance_m = 6.2f;
    glm::vec3 orbit_target_m{0.0f, 1.0f, 0.0f};
};

struct RenderStats {
    double render_mrt_ms = 0.0;
    double cuda_export_ms = 0.0;
    double total_ms = 0.0;
    uint32_t bg_draw_calls = 0;
    uint32_t fg_draw_calls = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct AovCudaPointers {
    void* bg_beauty_rgba8 = nullptr;
    void* bg_depth_r32f = nullptr;
    void* bg_id_r32u = nullptr;
    void* fg_beauty_rgba8 = nullptr;
    void* fg_depth_r32f = nullptr;
    void* fg_id_r32u = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
};

class SceneRenderer {
public:
    SceneRenderer() = default;
    ~SceneRenderer();

    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    bool initialize(VulkanContext& vk_ctx, uint32_t render_width = 1280, uint32_t render_height = 720);
    void shutdown();

    bool renderAllPasses(
        const SceneManager& scene,
        const CameraPose6DoF& tracked_pose,
        const SharedGpuFrame& camera_frame,
        const RenderParams& params,
        RenderStats& out_stats
    );

    VkImageView displayImageView() const { return vis_target_.view; }
    VkSampler displaySampler() const { return display_sampler_; }
    AovCudaPointers cudaAovs() const;

    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    bool isInitialized() const { return initialized_; }

    // Test-only GPU readback helpers from zero-copy CUDA AOV buffers
    bool readbackBgBeautyPixel(uint32_t x, uint32_t y, uint8_t out_rgba[4]) const;
    bool readbackBgDepthPixel(uint32_t x, uint32_t y, float& out_depth) const;
    bool readbackBgIdPixel(uint32_t x, uint32_t y, uint32_t& out_id) const;
    bool readbackFgBeautyPixel(uint32_t x, uint32_t y, uint8_t out_rgba[4]) const;
    bool readbackFgDepthPixel(uint32_t x, uint32_t y, float& out_depth) const;
    bool readbackFgIdPixel(uint32_t x, uint32_t y, uint32_t& out_id) const;

private:
    struct ImageResource {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
    };

    struct MrtBundle {
        ImageResource beauty; // RGBA8_UNORM
        ImageResource depth;  // R32_SFLOAT
        ImageResource id;     // R32_UINT
        ImageResource normal; // RGBA16_SFLOAT
        ImageResource zbuf;   // D32_SFLOAT
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
    };

    struct CudaExportBuffer {
        VkBuffer vk_buffer = VK_NULL_HANDLE;
        VkDeviceMemory vk_memory = VK_NULL_HANDLE;
        void* win32_handle = nullptr;
        void* cuda_ext_mem = nullptr;
        void* cuda_dev_ptr = nullptr;
        size_t byte_size = 0;
    };

    struct GpuMesh {
        VkBuffer vb = VK_NULL_HANDLE;
        VkDeviceMemory vb_mem = VK_NULL_HANDLE;
        VkBuffer ib = VK_NULL_HANDLE;
        VkDeviceMemory ib_mem = VK_NULL_HANDLE;
        uint32_t index_count = 0;
    };

    bool createRenderPasses();
    bool createMrtBundle(MrtBundle& bundle);
    void destroyMrtBundle(MrtBundle& bundle);
    bool createImage(uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect, ImageResource& out);
    void destroyImage(ImageResource& img);
    bool createCudaExportBuffer(size_t bytes, CudaExportBuffer& out);
    void destroyCudaExportBuffer(CudaExportBuffer& buf);
    bool createPipelinesAndDescriptors();
    bool createStaticGridMesh();
    void syncSceneMeshes(const std::vector<SceneObject>& objects, uint64_t scene_rev);
    void destroyAllMeshes();

    void updateCameraCardBinding(const SharedGpuFrame& camera_frame);
    void recordMrtPass(
        VkCommandBuffer cmd,
        const MrtBundle& target,
        const std::vector<const SceneObject*>& draw_list,
        const SceneManager& scene,
        const CameraPose6DoF& tracked_pose,
        bool draw_camera_card,
        const glm::vec3& active_cam_pos
    );

    VulkanContext* vk_ = nullptr;
    uint32_t width_ = 1280;
    uint32_t height_ = 720;
    bool initialized_ = false;

    VkRenderPass mrt_render_pass_ = VK_NULL_HANDLE;
    VkRenderPass vis_render_pass_ = VK_NULL_HANDLE;

    MrtBundle bg_mrt_{};
    MrtBundle fg_mrt_{};
    MrtBundle vp_mrt_{};

    ImageResource vis_target_{};
    VkFramebuffer vis_framebuffer_ = VK_NULL_HANDLE;
    VkSampler display_sampler_ = VK_NULL_HANDLE;

    // Uniform buffer (host-visible coherent for sub-microsecond frame updates)
    VkBuffer ubo_buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory ubo_memory_ = VK_NULL_HANDLE;
    void* ubo_mapped_ = nullptr;

    // Descriptor layouts & sets
    VkDescriptorSetLayout scene_ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout card_ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout vis_ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorSet scene_ds_ = VK_NULL_HANDLE;
    VkDescriptorSet card_ds_ = VK_NULL_HANDLE;
    VkDescriptorSet vis_ds_bg_ = VK_NULL_HANDLE;
    VkDescriptorSet vis_ds_fg_ = VK_NULL_HANDLE;
    VkDescriptorSet vis_ds_vp_ = VK_NULL_HANDLE;
    VkImageView last_bound_card_view_ = VK_NULL_HANDLE;

    // Pipelines & layouts
    VkPipelineLayout scene_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout card_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout gizmo_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout vis_pipe_layout_ = VK_NULL_HANDLE;
    VkPipeline scene_mrt_pipeline_ = VK_NULL_HANDLE;
    VkPipeline camera_card_pipeline_ = VK_NULL_HANDLE;
    VkPipeline grid_gizmo_pipeline_ = VK_NULL_HANDLE;
    VkPipeline aov_vis_pipeline_ = VK_NULL_HANDLE;

    // Zero-copy CUDA AOV export buffers
    CudaExportBuffer cuda_bg_beauty_{};
    CudaExportBuffer cuda_bg_depth_{};
    CudaExportBuffer cuda_bg_id_{};
    CudaExportBuffer cuda_fg_beauty_{};
    CudaExportBuffer cuda_fg_depth_{};
    CudaExportBuffer cuda_fg_id_{};

    // Cached meshes
    uint64_t cached_scene_rev_ = 0;
    std::unordered_map<uint32_t, GpuMesh> gpu_meshes_;
    GpuMesh stage_grid_mesh_{};
    GpuMesh frustum_mesh_{};
};

} // namespace abuxr
