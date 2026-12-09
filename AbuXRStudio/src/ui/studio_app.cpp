#include "abuxr/studio_app.h"
#include "abuxr/tracking_protocol.h"
#include "abuxr/version.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iostream>

namespace abuxr {

namespace {

constexpr uint32_t kMaxFramesInFlight = 2;

void glfwErrorCallback(int error, const char* description) {
    std::cerr << "[GLFW Error " << error << "] " << (description ? description : "") << "\n";
}

} // namespace

StudioApp::~StudioApp() {
    cleanupAll();
}

int StudioApp::runHeadlessSelftest() {
    std::cout << "=== Abu XR Studio Headless GPU Selftest (v" << ABUXR_STUDIO_VERSION_STR
              << " Build #" << ABUXR_STUDIO_BUILD_NUMBER << ") ===\n";

    AbuClockClient clock;
    if (!clock.initialize(24, 1, false)) {
        std::cerr << "[FAIL] AbuClockClient initialization failed.\n";
        return 1;
    }
    std::cout << "[OK] Clock: " << clock.lockSourceName()
              << " | TC: " << clock.nowSnapshot().toString(true) << "\n";

    VulkanContext vk;
    if (!vk.initialize(nullptr, false)) {
        std::cerr << "[FAIL] VulkanContext headless initialization failed.\n";
        return 2;
    }
    const auto& info = vk.deviceInfo();
    std::cout << "[OK] GPU Matched: Vulkan='" << info.vulkan_device_name
              << "' <-> CUDA #" << info.cuda_device_index << " ('" << info.cuda_device_name
              << "'), VRAM=" << (info.vram_bytes / (1024ULL * 1024ULL)) << " MiB\n";

    SharedGpuFrame frame;
    if (!frame.create(vk, 3840, 2160)) {
        std::cerr << "[FAIL] SharedGpuFrame 4K (3840x2160) creation failed.\n";
        return 3;
    }
    std::cout << "[OK] SharedGpuFrame 4K allocated (" << (frame.byteSize() / (1024ULL * 1024ULL))
              << " MiB Win32 External Memory <-> CUDA ptr=" << frame.cudaDevicePtr() << ")\n";

    PoseRingBuffer ring(256);
    TrackingReceiver rx(ring, clock);
    rx.injectTestPacket(true);

    SyntheticSdiDevice sdi(clock);
    sdi.setPaceToClock(false); // Unpaced burst benchmark in headless selftest
    if (!sdi.start(3840, 2160, 24, 1)) {
        std::cerr << "[FAIL] SyntheticSdiDevice start failed.\n";
        return 4;
    }

    double sum_kernel_ms = 0.0;
    double sum_blit_ms = 0.0;
    constexpr int kTestFrames = 24;
    FrameMetadata meta{};
    for (int i = 0; i < kTestFrames; ++i) {
        rx.injectTestPacket(true);
        if (!sdi.acquireNextFrame(frame, ring, 12.0, meta)) {
            std::cerr << "[FAIL] acquireNextFrame failed at frame " << i << "\n";
            return 5;
        }
        sum_kernel_ms += meta.gpu_kernel_ms;
        sum_blit_ms += meta.gpu_blit_ms;
    }

    uint8_t px[4]{};
    if (!frame.readbackSamplePixelForTest(1920, 1080, px) || (px[0] == 0 && px[1] == 0 && px[2] == 0)) {
        std::cerr << "[FAIL] Sample pixel readback returned black/error.\n";
        return 6;
    }

    const double avg_k = sum_kernel_ms / kTestFrames;
    const double avg_b = sum_blit_ms / kTestFrames;
    std::cout << "[OK] 24x 4K Frames Processed | Avg CUDA Kernel: " << avg_k
              << " ms | Avg Vulkan Blit: " << avg_b
              << " ms | Total GPU: " << (avg_k + avg_b) << " ms (24fps budget: 41.67 ms)\n";
    std::cout << "[OK] Sample Center Pixel RGBA: ("
              << static_cast<int>(px[0]) << ", "
              << static_cast<int>(px[1]) << ", "
              << static_cast<int>(px[2]) << ", "
              << static_cast<int>(px[3]) << ")\n";

    sdi.stop();

    // Phase 2: Core 3D SceneRenderer BG + FG MRT + 3D Camera Card + Zero-Copy CUDA AOV Export
    SceneManager scene;
    SceneRenderer renderer;
    if (!renderer.initialize(vk, 1280, 720)) {
        std::cerr << "[FAIL] SceneRenderer initialization failed.\n";
        return 7;
    }
    RenderParams rparams{};
    rparams.camera_mode = ViewportCameraMode::CameraComposition;
    rparams.export_cuda_aovs = true;
    RenderStats rstats{};
    if (!renderer.renderAllPasses(scene, meta.aligned_pose, frame, rparams, rstats)) {
        std::cerr << "[FAIL] SceneRenderer::renderAllPasses failed.\n";
        return 8;
    }
    const auto aovs = renderer.cudaAovs();
    if (!aovs.bg_beauty_rgba8 || !aovs.bg_depth_r32f || !aovs.bg_id_r32u ||
        !aovs.fg_beauty_rgba8 || !aovs.fg_depth_r32f || !aovs.fg_id_r32u) {
        std::cerr << "[FAIL] Zero-copy CUDA AOV pointers missing.\n";
        return 9;
    }
    std::cout << "[OK] SceneRenderer MRT (1280x720 BG+FG+VP + CUDA AOVs): " << rstats.total_ms
              << " ms (MRT=" << rstats.render_mrt_ms << " ms, CUDA Copy=" << rstats.cuda_export_ms
              << " ms, BG=" << rstats.bg_draw_calls << ", FG=" << rstats.fg_draw_calls << ")\n";

    renderer.shutdown();
    frame.destroy();
    vk.shutdown();
    clock.shutdown();
    return 0;
}

int StudioApp::runInteractive() {
    if (!clock_.initialize(24, 1, false)) {
        std::cerr << "[AbuXR] Clock init failed.\n";
        return 1;
    }

    if (!initWindowAndSwapchain()) {
        cleanupAll();
        return 2;
    }

    if (!initImGui()) {
        cleanupAll();
        return 3;
    }

    if (!live_frame_.create(vk_, 3840, 2160)) {
        std::cerr << "[AbuXR] Failed to create 4K SharedGpuFrame.\n";
        cleanupAll();
        return 4;
    }

    live_frame_imgui_tex_ = ImGui_ImplVulkan_AddTexture(
        live_frame_.displaySampler(),
        live_frame_.displayImageView(),
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    );

    if (!scene_renderer_.initialize(vk_, 1280, 720)) {
        std::cerr << "[AbuXR] Failed to initialize SceneRenderer.\n";
        cleanupAll();
        return 5;
    }
    scene_view_imgui_tex_ = ImGui_ImplVulkan_AddTexture(
        scene_renderer_.displaySampler(),
        scene_renderer_.displayImageView(),
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    );

    blender_sync_ = std::make_unique<BlenderSyncServer>(scene_);
    blender_sync_->start(static_cast<uint16_t>(blender_port_));
    scene_status_msg_ = "Default VP Stage loaded (BG + ShadowCatcher + Reflector + FG Pillars)";

    tracking_rx_ = std::make_unique<TrackingReceiver>(pose_ring_, clock_);
    tracking_rx_->start(static_cast<uint16_t>(tracking_port_));
    tracking_rx_->injectTestPacket(true);

    synthetic_sdi_ = std::make_unique<SyntheticSdiDevice>(clock_);
    synthetic_sdi_->setPaceToClock(false); // UI loop runs at monitor vsync; phase 2 separates capture thread
    synthetic_sdi_->start(3840, 2160, 24, 1);

    decklink_sdi_ = std::make_unique<DeckLinkBackend>(clock_);
    decklink_hw_present_ = DeckLinkBackend::probeDeckLinkHardware(decklink_probe_model_);

    while (!glfwWindowShouldClose(window_)) {
        glfwPollEvents();
        tickPipeline();
        renderFrame();
    }

    cleanupAll();
    return 0;
}

bool StudioApp::initWindowAndSwapchain() {
    glfwSetErrorCallback(glfwErrorCallback);
    if (!glfwInit()) return false;

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    char title[160];
    snprintf(title, sizeof(title), "Abu XR Studio v%s (Build #%d) — 4K24 Virtual Production",
             ABUXR_STUDIO_VERSION_STR, ABUXR_STUDIO_BUILD_NUMBER);
    window_ = glfwCreateWindow(1720, 960, title, nullptr, nullptr);
    if (!window_) return false;

    glfwSetWindowUserPointer(window_, this);
    glfwSetFramebufferSizeCallback(window_, [](GLFWwindow* w, int, int) {
        auto* self = static_cast<StudioApp*>(glfwGetWindowUserPointer(w));
        if (self) self->framebuffer_resized_ = true;
    });

    if (!vk_.initialize(window_, false)) return false;

    if (glfwCreateWindowSurface(vk_.instance(), window_, nullptr, &surface_) != VK_SUCCESS) {
        return false;
    }

    VkBool32 present_ok = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(vk_.physicalDevice(), vk_.graphicsQueueFamily(), surface_, &present_ok);
    if (!present_ok) return false;

    recreateSwapchain();

    image_available_sems_.resize(kMaxFramesInFlight);
    render_finished_sems_.resize(kMaxFramesInFlight);
    in_flight_fences_.resize(kMaxFramesInFlight);
    command_buffers_.resize(kMaxFramesInFlight);

    VkSemaphoreCreateInfo sci{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    VkFenceCreateInfo fci{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkCommandBufferAllocateInfo cbai{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    cbai.commandPool = vk_.commandPool();
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = kMaxFramesInFlight;
    vkAllocateCommandBuffers(vk_.device(), &cbai, command_buffers_.data());

    for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        vkCreateSemaphore(vk_.device(), &sci, nullptr, &image_available_sems_[i]);
        vkCreateSemaphore(vk_.device(), &sci, nullptr, &render_finished_sems_[i]);
        vkCreateFence(vk_.device(), &fci, nullptr, &in_flight_fences_[i]);
    }

    return true;
}

void StudioApp::recreateSwapchain() {
    int width = 0, height = 0;
    glfwGetFramebufferSize(window_, &width, &height);
    while (width == 0 || height == 0) {
        glfwGetFramebufferSize(window_, &width, &height);
        glfwWaitEvents();
    }

    vk_.waitIdle();
    cleanupSwapchain();

    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk_.physicalDevice(), surface_, &caps);

    uint32_t fmt_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(vk_.physicalDevice(), surface_, &fmt_count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(fmt_count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(vk_.physicalDevice(), surface_, &fmt_count, formats.data());

    VkSurfaceFormatKHR chosen = formats[0];
    for (const auto& f : formats) {
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
            break;
        }
    }
    swapchain_format_ = chosen.format;

    if (caps.currentExtent.width != UINT32_MAX) {
        swapchain_extent_ = caps.currentExtent;
    } else {
        swapchain_extent_.width = std::clamp<uint32_t>(static_cast<uint32_t>(width), caps.minImageExtent.width, caps.maxImageExtent.width);
        swapchain_extent_.height = std::clamp<uint32_t>(static_cast<uint32_t>(height), caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    uint32_t img_count = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) {
        img_count = caps.maxImageCount;
    }

    VkSwapchainCreateInfoKHR swci{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    swci.surface = surface_;
    swci.minImageCount = img_count;
    swci.imageFormat = chosen.format;
    swci.imageColorSpace = chosen.colorSpace;
    swci.imageExtent = swapchain_extent_;
    swci.imageArrayLayers = 1;
    swci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    swci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    swci.preTransform = caps.currentTransform;
    swci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    swci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    swci.clipped = VK_TRUE;

    vkCreateSwapchainKHR(vk_.device(), &swci, nullptr, &swapchain_);

    uint32_t sc_count = 0;
    vkGetSwapchainImagesKHR(vk_.device(), swapchain_, &sc_count, nullptr);
    swapchain_images_.resize(sc_count);
    vkGetSwapchainImagesKHR(vk_.device(), swapchain_, &sc_count, swapchain_images_.data());

    VkAttachmentDescription color_att{};
    color_att.format = swapchain_format_;
    color_att.samples = VK_SAMPLE_COUNT_1_BIT;
    color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color_att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference color_ref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rpci{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rpci.attachmentCount = 1;
    rpci.pAttachments = &color_att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &subpass;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &dep;
    vkCreateRenderPass(vk_.device(), &rpci, nullptr, &render_pass_);

    swapchain_views_.resize(sc_count);
    framebuffers_.resize(sc_count);
    for (uint32_t i = 0; i < sc_count; ++i) {
        VkImageViewCreateInfo ivci{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        ivci.image = swapchain_images_[i];
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = swapchain_format_;
        ivci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCreateImageView(vk_.device(), &ivci, nullptr, &swapchain_views_[i]);

        VkFramebufferCreateInfo fbci{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fbci.renderPass = render_pass_;
        fbci.attachmentCount = 1;
        fbci.pAttachments = &swapchain_views_[i];
        fbci.width = swapchain_extent_.width;
        fbci.height = swapchain_extent_.height;
        fbci.layers = 1;
        vkCreateFramebuffer(vk_.device(), &fbci, nullptr, &framebuffers_[i]);
    }
}

void StudioApp::cleanupSwapchain() {
    for (auto fb : framebuffers_) {
        if (fb != VK_NULL_HANDLE) vkDestroyFramebuffer(vk_.device(), fb, nullptr);
    }
    framebuffers_.clear();
    for (auto iv : swapchain_views_) {
        if (iv != VK_NULL_HANDLE) vkDestroyImageView(vk_.device(), iv, nullptr);
    }
    swapchain_views_.clear();
    if (render_pass_ != VK_NULL_HANDLE) {
        vkDestroyRenderPass(vk_.device(), render_pass_, nullptr);
        render_pass_ = VK_NULL_HANDLE;
    }
    if (swapchain_ != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(vk_.device(), swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
}

bool StudioApp::initImGui() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    applySwissDarkTheme();

    ImGui_ImplGlfw_InitForVulkan(window_, true);

    ImGui_ImplVulkan_LoadFunctions(
        VK_API_VERSION_1_3,
        [](const char* func_name, void* user_data) -> PFN_vkVoidFunction {
            auto inst = static_cast<VkInstance>(user_data);
            return vkGetInstanceProcAddr(inst, func_name);
        },
        vk_.instance()
    );

    ImGui_ImplVulkan_InitInfo init_info{};
    init_info.ApiVersion = VK_API_VERSION_1_3;
    init_info.Instance = vk_.instance();
    init_info.PhysicalDevice = vk_.physicalDevice();
    init_info.Device = vk_.device();
    init_info.QueueFamily = vk_.graphicsQueueFamily();
    init_info.Queue = vk_.graphicsQueue();
    init_info.DescriptorPool = vk_.descriptorPool();
    init_info.PipelineInfoMain.RenderPass = render_pass_;
    init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init_info.MinImageCount = 2;
    init_info.ImageCount = std::max<uint32_t>(2, static_cast<uint32_t>(swapchain_images_.size()));

    if (!ImGui_ImplVulkan_Init(&init_info)) {
        return false;
    }

    imgui_initialized_ = true;
    return true;
}

void StudioApp::applySwissDarkTheme() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.ChildRounding = 6.0f;
    style.FrameRounding = 5.0f;
    style.PopupRounding = 6.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 5.0f;
    style.WindowBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
    style.WindowPadding = ImVec2(12, 10);
    style.FramePadding = ImVec2(10, 6);
    style.ItemSpacing = ImVec2(8, 7);

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg]            = ImVec4(0.035f, 0.035f, 0.043f, 1.00f); // #09090B
    c[ImGuiCol_ChildBg]             = ImVec4(0.067f, 0.067f, 0.075f, 1.00f); // #111113
    c[ImGuiCol_PopupBg]             = ImVec4(0.086f, 0.086f, 0.102f, 1.00f); // #16161A
    c[ImGuiCol_Border]              = ImVec4(0.153f, 0.153f, 0.165f, 1.00f); // #27272A
    c[ImGuiCol_FrameBg]             = ImVec4(0.118f, 0.118f, 0.141f, 1.00f); // #1E1E24
    c[ImGuiCol_FrameBgHovered]      = ImVec4(0.153f, 0.153f, 0.184f, 1.00f);
    c[ImGuiCol_FrameBgActive]       = ImVec4(0.063f, 0.725f, 0.506f, 0.25f);
    c[ImGuiCol_TitleBg]             = ImVec4(0.055f, 0.055f, 0.067f, 1.00f);
    c[ImGuiCol_TitleBgActive]       = ImVec4(0.067f, 0.067f, 0.075f, 1.00f);
    c[ImGuiCol_MenuBarBg]           = ImVec4(0.067f, 0.067f, 0.075f, 1.00f);
    c[ImGuiCol_Button]              = ImVec4(0.118f, 0.118f, 0.141f, 1.00f);
    c[ImGuiCol_ButtonHovered]       = ImVec4(0.063f, 0.725f, 0.506f, 0.35f);
    c[ImGuiCol_ButtonActive]        = ImVec4(0.063f, 0.725f, 0.506f, 0.65f);
    c[ImGuiCol_CheckMark]           = ImVec4(0.063f, 0.725f, 0.506f, 1.00f); // #10B981
    c[ImGuiCol_SliderGrab]          = ImVec4(0.063f, 0.725f, 0.506f, 0.85f);
    c[ImGuiCol_SliderGrabActive]    = ImVec4(0.063f, 0.725f, 0.506f, 1.00f);
    c[ImGuiCol_Header]              = ImVec4(0.063f, 0.725f, 0.506f, 0.25f);
    c[ImGuiCol_HeaderHovered]       = ImVec4(0.063f, 0.725f, 0.506f, 0.40f);
    c[ImGuiCol_Tab]                 = ImVec4(0.086f, 0.086f, 0.102f, 1.00f);
    c[ImGuiCol_TabSelected]         = ImVec4(0.063f, 0.725f, 0.506f, 0.30f);
    c[ImGuiCol_TabHovered]          = ImVec4(0.063f, 0.725f, 0.506f, 0.45f);
    c[ImGuiCol_Text]                = ImVec4(0.980f, 0.980f, 0.980f, 1.00f); // #FAFAFA
    c[ImGuiCol_TextDisabled]        = ImVec4(0.631f, 0.631f, 0.667f, 1.00f); // #A1A1AA
}

void StudioApp::tickPipeline() {
    latest_raw_pose_ = pose_ring_.latest();
    if (active_sdi_source_ == 0 && synthetic_sdi_) {
        synthetic_sdi_->acquireNextFrame(live_frame_, pose_ring_, tracking_delay_ms_, latest_meta_);
    }
    if (usd_auto_watch_ && usd_watcher_.checkModified()) {
        std::string err;
        if (UsdSceneLoader::loadFromFile(usd_watcher_.path(), scene_, err)) {
            scene_status_msg_ = "Hot-reloaded USD: " + usd_watcher_.path();
        } else {
            scene_status_msg_ = "USD reload error: " + err;
        }
    }
    if (scene_renderer_.isInitialized()) {
        scene_renderer_.renderAllPasses(scene_, latest_meta_.aligned_pose, live_frame_, render_params_, render_stats_);
    }
}

void StudioApp::renderFrame() {
    if (framebuffer_resized_) {
        framebuffer_resized_ = false;
        recreateSwapchain();
        return;
    }

    vkWaitForFences(vk_.device(), 1, &in_flight_fences_[current_frame_], VK_TRUE, UINT64_MAX);

    uint32_t image_index = 0;
    VkResult acq = vkAcquireNextImageKHR(
        vk_.device(), swapchain_, UINT64_MAX,
        image_available_sems_[current_frame_], VK_NULL_HANDLE, &image_index);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        recreateSwapchain();
        return;
    }

    vkResetFences(vk_.device(), 1, &in_flight_fences_[current_frame_]);

    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    drawTopMasterBar();
    drawDockspaceAndPanels();

    ImGui::Render();

    VkCommandBuffer cmd = command_buffers_[current_frame_];
    vkResetCommandBuffer(cmd, 0);

    VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    vkBeginCommandBuffer(cmd, &bi);

    VkClearValue clear_val{};
    clear_val.color = { { 0.035f, 0.035f, 0.043f, 1.0f } };

    VkRenderPassBeginInfo rpbi{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rpbi.renderPass = render_pass_;
    rpbi.framebuffer = framebuffers_[image_index];
    rpbi.renderArea = { { 0, 0 }, swapchain_extent_ };
    rpbi.clearValueCount = 1;
    rpbi.pClearValues = &clear_val;

    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
    vkCmdEndRenderPass(cmd);
    vkEndCommandBuffer(cmd);

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &image_available_sems_[current_frame_];
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &render_finished_sems_[current_frame_];

    vkQueueSubmit(vk_.graphicsQueue(), 1, &si, in_flight_fences_[current_frame_]);

    VkPresentInfoKHR pi{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &render_finished_sems_[current_frame_];
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_;
    pi.pImageIndices = &image_index;

    VkResult pres = vkQueuePresentKHR(vk_.graphicsQueue(), &pi);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
        recreateSwapchain();
    }

    current_frame_ = (current_frame_ + 1) % kMaxFramesInFlight;
}

void StudioApp::drawTopMasterBar() {
    if (!ImGui::BeginMainMenuBar()) return;

    const auto tc = clock_.nowSnapshot();
    ImGui::TextColored(ImVec4(0.063f, 0.725f, 0.506f, 1.0f), "ABU XR STUDIO");
    ImGui::TextDisabled("v%s #%d", ABUXR_STUDIO_VERSION_STR, ABUXR_STUDIO_BUILD_NUMBER);
    ImGui::Separator();

    ImGui::Text("TC: %s", tc.toString(true).c_str());
    ImGui::TextDisabled("[%s]", clock_.lockSourceName().c_str());
    ImGui::Separator();

    const auto& gpu = vk_.deviceInfo();
    ImGui::Text("%s (CUDA #%d)", gpu.cuda_device_name.c_str(), gpu.cuda_device_index);
    ImGui::Separator();

    ImGui::Text("SDI GPU: %.2f ms | 3D MRT: %.2f ms",
                latest_meta_.gpu_kernel_ms + latest_meta_.gpu_blit_ms,
                render_stats_.total_ms);

    ImGui::EndMainMenuBar();
}

void StudioApp::drawDockspaceAndPanels() {
    ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());
    drawCore3DViewPanel();
    drawUsdScenePanel();
    drawLiveMonitorPanel();
    drawSdiIoPanel();
    drawTrackingPanel();
    drawClusterRoadmapPanel();
}

void StudioApp::drawCore3DViewPanel() {
    ImGui::Begin("Core 3D View");

    int cam_mode = static_cast<int>(render_params_.camera_mode);
    if (ImGui::RadioButton("Director 3D", &cam_mode, 0)) {
        render_params_.camera_mode = ViewportCameraMode::DirectorOrbit;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Camera Comp", &cam_mode, 1)) {
        render_params_.camera_mode = ViewportCameraMode::CameraComposition;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(165.0f);
    int inspect = static_cast<int>(render_params_.inspect_mode);
    const char* pass_items =
        "Composite\0BG Beauty\0FG Beauty\0BG Linear Depth\0FG Linear Depth\0"
        "BG Semantic ID\0FG Semantic ID\0World Normals\0FG Holdout Alpha\0";
    if (ImGui::Combo("Pass", &inspect, pass_items)) {
        render_params_.inspect_mode = static_cast<PassInspectMode>(inspect);
    }

    ImGui::Checkbox("Masked Camera in 3D", &render_params_.show_camera_card);
    ImGui::SameLine();
    ImGui::Checkbox("Frustum", &render_params_.show_camera_frustum);
    ImGui::SameLine();
    ImGui::Checkbox("Grid", &render_params_.show_stage_grid);
    ImGui::SameLine();
    ImGui::Checkbox("Export CUDA AOVs", &render_params_.export_cuda_aovs);
    ImGui::SameLine();
    if (ImGui::Button("Reset Orbit")) {
        render_params_.orbit_yaw_deg = 28.0f;
        render_params_.orbit_pitch_deg = -18.0f;
        render_params_.orbit_distance_m = 6.2f;
        render_params_.orbit_target_m = { 0.0f, 1.0f, 0.0f };
    }

    ImGui::TextDisabled("MRT %ux%u | Total %.2f ms (Render %.2f + CUDA Export %.2f) | BG=%u FG=%u",
                        render_stats_.width, render_stats_.height,
                        render_stats_.total_ms, render_stats_.render_mrt_ms, render_stats_.cuda_export_ms,
                        render_stats_.bg_draw_calls, render_stats_.fg_draw_calls);

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (scene_view_imgui_tex_ != VK_NULL_HANDLE && avail.x > 16.0f && avail.y > 16.0f) {
        const float aspect = static_cast<float>(scene_renderer_.width()) / std::max(1U, scene_renderer_.height());
        float draw_w = avail.x;
        float draw_h = draw_w / aspect;
        if (draw_h > avail.y) {
            draw_h = avail.y;
            draw_w = draw_h * aspect;
        }
        const ImVec2 cursor = ImGui::GetCursorPos();
        ImGui::SetCursorPos(ImVec2(cursor.x + (avail.x - draw_w) * 0.5f, cursor.y + (avail.y - draw_h) * 0.5f));
        ImGui::Image(reinterpret_cast<ImTextureID>(scene_view_imgui_tex_), ImVec2(draw_w, draw_h));

        if (ImGui::IsItemHovered() && render_params_.camera_mode == ViewportCameraMode::DirectorOrbit) {
            ImGuiIO& io = ImGui::GetIO();
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                render_params_.orbit_yaw_deg -= io.MouseDelta.x * 0.35f;
                render_params_.orbit_pitch_deg = std::clamp(render_params_.orbit_pitch_deg - io.MouseDelta.y * 0.35f, -85.0f, 85.0f);
            }
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
                const float yaw = glm::radians(render_params_.orbit_yaw_deg);
                const glm::vec3 right(std::cos(yaw), 0.0f, -std::sin(yaw));
                const float scale = render_params_.orbit_distance_m * 0.0018f;
                render_params_.orbit_target_m -= right * (io.MouseDelta.x * scale);
                render_params_.orbit_target_m.y += io.MouseDelta.y * scale;
            }
            if (std::abs(io.MouseWheel) > 0.001f) {
                render_params_.orbit_distance_m = std::clamp(
                    render_params_.orbit_distance_m * std::pow(0.88f, io.MouseWheel), 0.8f, 35.0f);
            }
        }
    }
    ImGui::End();
}

void StudioApp::drawUsdScenePanel() {
    ImGui::Begin("USD Scene & Blender Sync");

    if (blender_sync_) {
        ImGui::TextColored(
            blender_sync_->isRunning() ? ImVec4(0.063f, 0.725f, 0.506f, 1.0f) : ImVec4(0.94f, 0.27f, 0.27f, 1.0f),
            "Blender Live Sync TCP:%u (%s)",
            blender_sync_->port(),
            blender_sync_->isRunning() ? "LISTENING" : "OFF"
        );
        ImGui::SameLine();
        ImGui::TextDisabled("Pkts: %llu | Clients: %u",
                            static_cast<unsigned long long>(blender_sync_->packetsReceived()),
                            blender_sync_->activeClients());
    }

    ImGui::InputText("USD Path", usd_path_buf_, sizeof(usd_path_buf_));
    if (ImGui::Button("Load USD")) {
        std::string err;
        if (UsdSceneLoader::loadFromFile(usd_path_buf_, scene_, err)) {
            usd_watcher_.setPath(usd_path_buf_);
            scene_status_msg_ = std::string("Loaded USD: ") + usd_path_buf_;
        } else {
            scene_status_msg_ = "USD Load Failed: " + err;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Default VP Stage")) {
        scene_.loadDefaultVpStage();
        scene_status_msg_ = "Restored Default VP Stage";
    }
    ImGui::SameLine();
    ImGui::Checkbox("Auto-Watch", &usd_auto_watch_);
    if (!scene_status_msg_.empty()) {
        ImGui::TextWrapped("%s", scene_status_msg_.c_str());
    }

    ImGui::Separator();
    ImGui::Text("3D Masked Camera Card (Actor Plane)");
    auto& card = scene_.actorCard();
    ImGui::Checkbox("Enable Actor Card", &card.enabled);
    ImGui::SameLine();
    ImGui::Checkbox("Face Camera", &card.face_camera);
    ImGui::DragFloat3("Actor Pos (m)", &card.position_m.x, 0.02f, -20.0f, 20.0f);
    ImGui::SliderFloat("Actor Height (m)", &card.height_m, 0.5f, 4.0f);
    int kmode = static_cast<int>(card.key_mode);
    if (ImGui::Combo("Preview Keyer", &kmode, "Opaque\0Green CYC Chroma Key\0Dark-BG Matte Preview\0")) {
        card.key_mode = static_cast<uint32_t>(kmode);
    }
    if (card.key_mode == 1) {
        ImGui::SliderFloat("Green Threshold", &card.chroma_thresh, 0.02f, 0.45f);
    }
    ImGui::Checkbox("Auto Depth-Split BG/FG", &card.auto_depth_split);

    ImGui::Separator();
    ImGui::Text("Scene Outliner & Semantic IDs");
    if (ImGui::BeginTable("scene_outliner", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0, 210))) {
        ImGui::TableSetupColumn("Vis", ImGuiTableColumnFlags_WidthFixed, 36.0f);
        ImGui::TableSetupColumn("Object");
        ImGui::TableSetupColumn("Layer", ImGuiTableColumnFlags_WidthFixed, 105.0f);
        ImGui::TableSetupColumn("SemID", ImGuiTableColumnFlags_WidthFixed, 64.0f);
        ImGui::TableHeadersRow();

        scene_.mutateObjects([](std::vector<SceneObject>& objs) -> bool {
            bool changed = false;
            for (auto& obj : objs) {
                ImGui::PushID(static_cast<int>(obj.object_id));
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                if (ImGui::Checkbox("##vis", &obj.visible)) changed = true;
                ImGui::TableSetColumnIndex(1);
                ImGui::Text("%s", obj.name.c_str());
                ImGui::TableSetColumnIndex(2);
                int layer = static_cast<int>(obj.layer);
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo("##lyr", &layer, "BG\0FG\0ShadowCatcher\0Reflector\0Occluder\0")) {
                    obj.layer = static_cast<SceneLayerTag>(layer);
                    changed = true;
                }
                ImGui::TableSetColumnIndex(3);
                int sid = static_cast<int>(obj.semantic_id);
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::InputInt("##sid", &sid, 0, 0)) {
                    obj.semantic_id = static_cast<uint16_t>(std::clamp(sid, 1, 65000));
                    changed = true;
                }
                ImGui::PopID();
            }
            return changed;
        });
        ImGui::EndTable();
    }
    ImGui::End();
}

void StudioApp::drawLiveMonitorPanel() {
    ImGui::Begin("Live 4K Monitor");
    if (show_hud_overlay_) {
        const char* mode_names[] = { "3-Layer AI", "Single-Pass AI", "Post-Production" };
        ImGui::Text("4K UHD (3840x2160) | Mode: %s | Frame #%llu | TC: %s | Pose: (%.2f, %.2f, %.2f)m",
                    mode_names[static_cast<int>(pipeline_mode_)],
                    static_cast<unsigned long long>(latest_meta_.frame_index),
                    latest_meta_.smpte_str.c_str(),
                    latest_meta_.aligned_pose.position_m.x,
                    latest_meta_.aligned_pose.position_m.y,
                    latest_meta_.aligned_pose.position_m.z);
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (live_frame_imgui_tex_ != VK_NULL_HANDLE && avail.x > 16.0f && avail.y > 16.0f) {
        const float aspect = 16.0f / 9.0f;
        float draw_w = avail.x;
        float draw_h = draw_w / aspect;
        if (draw_h > avail.y) {
            draw_h = avail.y;
            draw_w = draw_h * aspect;
        }
        const ImVec2 cursor = ImGui::GetCursorPos();
        ImGui::SetCursorPos(ImVec2(cursor.x + (avail.x - draw_w) * 0.5f, cursor.y + (avail.y - draw_h) * 0.5f));
        ImGui::Image(reinterpret_cast<ImTextureID>(live_frame_imgui_tex_), ImVec2(draw_w, draw_h));
    }
    ImGui::End();
}

void StudioApp::drawSdiIoPanel() {
    ImGui::Begin("SDI & Studio I/O");

    int mode = static_cast<int>(pipeline_mode_);
    if (ImGui::Combo("Pipeline Mode", &mode, "3-Layer AI (BG+RelitCam+FG)\0Single-Pass AI Unified\0Post-Production Offline\0")) {
        pipeline_mode_ = static_cast<PipelineMode>(mode);
    }

    ImGui::RadioButton("Synthetic 4K24 CUDA->Vulkan", &active_sdi_source_, 0);
    ImGui::SameLine();
    ImGui::RadioButton("DeckLink 8K Pro (12G-SDI)", &active_sdi_source_, 1);

    if (ImGui::Checkbox("23.976 fps (vs 24.000 fps)", &is_23976_)) {
        clock_.setFrameRate(is_23976_ ? 24000 : 24, is_23976_ ? 1001 : 1, false);
        if (synthetic_sdi_) {
            synthetic_sdi_->start(3840, 2160, clock_.fpsNum(), clock_.fpsDen());
        }
    }
    ImGui::Checkbox("Show Viewport Telemetry HUD", &show_hud_overlay_);

    ImGui::Separator();
    const auto sdi_stat = (active_sdi_source_ == 1 && decklink_sdi_)
        ? decklink_sdi_->status()
        : (synthetic_sdi_ ? synthetic_sdi_->status() : SdiDeviceStatus{});
    ImGui::Text("Active Backend: %s", sdi_stat.backend_name.c_str());
    ImGui::Text("DeckLink Probe: %s", decklink_probe_model_.c_str());
    ImGui::Text("DeckLink SDK Compiled: %s", DeckLinkBackend::isSdkCompiled() ? "YES" : "NO (Phase 1 Stub)");
    if (!sdi_stat.last_error.empty()) {
        ImGui::TextColored(ImVec4(0.96f, 0.62f, 0.04f, 1.0f), "%s", sdi_stat.last_error.c_str());
    }

    ImGui::Separator();
    ImGui::TextDisabled("Studio Hardware Bridges (Upcoming Phases):");
    ImGui::BulletText("Ultimatte 12 4K Keyer Control (TCP 9998) — Phase 3");
    ImGui::BulletText("HyperDeck 4K Record Sync (TCP 9993) — Phase 6");
    ImGui::BulletText("Art-Net / sACN DMX Light Sync — Phase 5");
    ImGui::End();
}

void StudioApp::drawTrackingPanel() {
    ImGui::Begin("6DoF Camera Tracking");

    ImGui::InputInt("UDP Listen Port", &tracking_port_);
    ImGui::SameLine();
    if (ImGui::Button("Rebind") && tracking_rx_) {
        tracking_rx_->start(static_cast<uint16_t>(std::clamp(tracking_port_, 1024, 65535)));
    }
    if (ImGui::Button("Inject Test FreeD-TC (0xD2)") && tracking_rx_) {
        tracking_rx_->injectTestPacket(true);
    }
    ImGui::SameLine();
    if (ImGui::Button("Inject Test FreeD (0xD1)") && tracking_rx_) {
        tracking_rx_->injectTestPacket(false);
    }

    ImGui::SliderFloat("Tracking Delay Trim (ms)", &tracking_delay_ms_, -50.0f, 100.0f, "%.1f ms");

    ImGui::Separator();
    if (tracking_rx_) {
        ImGui::Text("Listening: UDP %u | RX: %llu | Bad: %llu | Ring: %zu",
                    tracking_rx_->port(),
                    static_cast<unsigned long long>(tracking_rx_->packetsReceived()),
                    static_cast<unsigned long long>(tracking_rx_->packetsInvalid()),
                    pose_ring_.size());
        const auto err = tracking_rx_->lastError();
        if (!err.empty()) {
            ImGui::TextColored(ImVec4(0.94f, 0.27f, 0.27f, 1.0f), "%s", err.c_str());
        }
    }

    ImGui::Separator();
    ImGui::Text("Protocol: %s", protocolName(latest_raw_pose_.protocol));
    ImGui::Text("Pos (m) : X=%.3f  Y=%.3f  Z=%.3f",
                latest_meta_.aligned_pose.position_m.x,
                latest_meta_.aligned_pose.position_m.y,
                latest_meta_.aligned_pose.position_m.z);
    ImGui::Text("Rot (deg): P=%.2f  Y=%.2f  R=%.2f",
                latest_meta_.aligned_pose.pitch_deg,
                latest_meta_.aligned_pose.yaw_deg,
                latest_meta_.aligned_pose.roll_deg);
    ImGui::Text("Optics  : Focal=%.1fmm  Focus=%.2fm  k1=%.4f",
                latest_meta_.aligned_pose.focal_length_mm,
                latest_meta_.aligned_pose.focus_distance_m,
                latest_meta_.aligned_pose.k1);
    ImGui::End();
}

void StudioApp::drawClusterRoadmapPanel() {
    ImGui::Begin("10GbE GPU Cluster");
    ImGui::TextColored(ImVec4(0.063f, 0.725f, 0.506f, 1.0f), "Phase 1 Local GPU Master Active");
    ImGui::Text("Vulkan: %s", vk_.deviceInfo().vulkan_device_name.c_str());
    ImGui::Text("VRAM  : %llu MiB (Zero-Copy Win32 External Mem)",
                static_cast<unsigned long long>(vk_.deviceInfo().vram_bytes / (1024ULL * 1024ULL)));

    ImGui::Separator();
    ImGui::TextDisabled("Studio 4-PC 10GbE Topology (Phase 3+):");
    if (ImGui::BeginTable("cluster_tbl", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Node");
        ImGui::TableSetupColumn("GPU / VRAM");
        ImGui::TableSetupColumn("Real-Time 24fps Role");
        ImGui::TableSetupColumn("Status");
        ImGui::TableHeadersRow();

        auto row = [](const char* n, const char* g, const char* r, const char* s) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(n);
            ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(g);
            ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted(r);
            ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted(s);
        };
        row("PC-2 (Master)", "1x RTX A6000 48GB + DeckLink 8K Pro", "SDI + 3D USD + MatAnyone-E + Comp", "LOCAL");
        row("PC-1 (Blackwell)", "1x RTX 5090 32GB (NVFP4)", "Single-Pass Unified AI / Previz", "Phase 3");
        row("PC-3 (Gen-2x)", "2x RTX A6000 96GB ECC", "AI BG + AI FG + FlashVSR+ 4K", "Phase 3");
        row("PC-4 (Relight-2x)", "2x RTX A6000 96GB ECC", "AI Relight + Shadow/Refl + Post", "Phase 3");
        ImGui::EndTable();
    }
    ImGui::End();
}

void StudioApp::cleanupAll() {
    if (blender_sync_) blender_sync_->stop();
    if (synthetic_sdi_) synthetic_sdi_->stop();
    if (decklink_sdi_) decklink_sdi_->stop();
    if (tracking_rx_) tracking_rx_->stop();

    if (vk_.isInitialized()) {
        vk_.waitIdle();
    }

    if (imgui_initialized_) {
        if (scene_view_imgui_tex_ != VK_NULL_HANDLE) {
            ImGui_ImplVulkan_RemoveTexture(scene_view_imgui_tex_);
            scene_view_imgui_tex_ = VK_NULL_HANDLE;
        }
        if (live_frame_imgui_tex_ != VK_NULL_HANDLE) {
            ImGui_ImplVulkan_RemoveTexture(live_frame_imgui_tex_);
            live_frame_imgui_tex_ = VK_NULL_HANDLE;
        }
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        imgui_initialized_ = false;
    }

    scene_renderer_.shutdown();
    live_frame_.destroy();

    if (vk_.device() != VK_NULL_HANDLE) {
        for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            if (i < image_available_sems_.size() && image_available_sems_[i] != VK_NULL_HANDLE)
                vkDestroySemaphore(vk_.device(), image_available_sems_[i], nullptr);
            if (i < render_finished_sems_.size() && render_finished_sems_[i] != VK_NULL_HANDLE)
                vkDestroySemaphore(vk_.device(), render_finished_sems_[i], nullptr);
            if (i < in_flight_fences_.size() && in_flight_fences_[i] != VK_NULL_HANDLE)
                vkDestroyFence(vk_.device(), in_flight_fences_[i], nullptr);
        }
        cleanupSwapchain();
    }

    if (surface_ != VK_NULL_HANDLE && vk_.instance() != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(vk_.instance(), surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }

    vk_.shutdown();

    if (window_) {
        glfwDestroyWindow(window_);
        window_ = nullptr;
        glfwTerminate();
    }

    clock_.shutdown();
}

} // namespace abuxr
