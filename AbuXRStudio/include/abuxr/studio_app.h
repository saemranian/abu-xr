#pragma once

#include "abuxr/abu_clock_client.h"
#include "abuxr/pose_ring_buffer.h"
#include "abuxr/render/scene_renderer.h"
#include "abuxr/scene/blender_sync_server.h"
#include "abuxr/scene/scene_types.h"
#include "abuxr/scene/usd_scene_loader.h"
#include "abuxr/sdi_device.h"
#include "abuxr/types.h"
#include "abuxr/vulkan_context.h"
#include "abuxr/vulkan_cuda_interop.h"

#include <memory>
#include <string>

struct GLFWwindow;

namespace abuxr {

class StudioApp {
public:
    StudioApp() = default;
    ~StudioApp();

    StudioApp(const StudioApp&) = delete;
    StudioApp& operator=(const StudioApp&) = delete;

    // Runs automated headless Vulkan+CUDA+Clock+Tracking+SDI verification and returns 0 on pass
    static int runHeadlessSelftest();

    int runInteractive();

private:
    bool initWindowAndSwapchain();
    bool initImGui();
    void applySwissDarkTheme();
    void recreateSwapchain();
    void cleanupSwapchain();
    void cleanupAll();

    void tickPipeline();
    void renderFrame();
    void drawTopMasterBar();
    void drawDockspaceAndPanels();
    void drawCore3DViewPanel();
    void drawUsdScenePanel();
    void drawLiveMonitorPanel();
    void drawSdiIoPanel();
    void drawTrackingPanel();
    void drawClusterRoadmapPanel();

    GLFWwindow* window_ = nullptr;
    VulkanContext vk_;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchain_format_ = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D swapchain_extent_{1920, 1080};
    VkRenderPass render_pass_ = VK_NULL_HANDLE;
    std::vector<VkImage> swapchain_images_;
    std::vector<VkImageView> swapchain_views_;
    std::vector<VkFramebuffer> framebuffers_;
    std::vector<VkCommandBuffer> command_buffers_;
    std::vector<VkSemaphore> image_available_sems_;
    std::vector<VkSemaphore> render_finished_sems_;
    std::vector<VkFence> in_flight_fences_;
    uint32_t current_frame_ = 0;
    bool framebuffer_resized_ = false;
    bool imgui_initialized_ = false;

    // Core subsystems
    AbuClockClient clock_;
    PoseRingBuffer pose_ring_{1024};
    std::unique_ptr<TrackingReceiver> tracking_rx_;
    SharedGpuFrame live_frame_;
    VkDescriptorSet live_frame_imgui_tex_ = VK_NULL_HANDLE;

    SceneManager scene_;
    UsdFileWatcher usd_watcher_;
    std::unique_ptr<BlenderSyncServer> blender_sync_;
    SceneRenderer scene_renderer_;
    VkDescriptorSet scene_view_imgui_tex_ = VK_NULL_HANDLE;
    RenderParams render_params_{};
    RenderStats render_stats_{};
    char usd_path_buf_[512] = "";
    bool usd_auto_watch_ = false;
    int blender_port_ = 8090;
    std::string scene_status_msg_;

    std::unique_ptr<SyntheticSdiDevice> synthetic_sdi_;
    std::unique_ptr<DeckLinkBackend> decklink_sdi_;
    int active_sdi_source_ = 0; // 0 = Synthetic 4K24 GPU, 1 = DeckLink 8K Pro

    // Studio State
    PipelineMode pipeline_mode_ = PipelineMode::ThreeLayerAI;
    bool is_23976_ = false;
    int tracking_port_ = 8080;
    float tracking_delay_ms_ = 12.0f;
    bool show_hud_overlay_ = true;
    FrameMetadata latest_meta_{};
    CameraPose6DoF latest_raw_pose_{};
    std::string decklink_probe_model_;
    bool decklink_hw_present_ = false;
};

} // namespace abuxr
