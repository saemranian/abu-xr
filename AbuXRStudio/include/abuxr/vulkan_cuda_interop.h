#pragma once

#include "abuxr/vulkan_context.h"
#include <cstdint>

namespace abuxr {

// Zero-copy Vulkan <-> CUDA 4K GPU frame buffer + displayable Vulkan RGBA8 texture
class SharedGpuFrame {
public:
    SharedGpuFrame() = default;
    ~SharedGpuFrame();

    SharedGpuFrame(const SharedGpuFrame&) = delete;
    SharedGpuFrame& operator=(const SharedGpuFrame&) = delete;

    bool create(VulkanContext& vk_ctx, uint32_t width, uint32_t height);
    void destroy();

    // Runs CUDA kernel directly into mapped zero-copy GPU memory, signals CUDA external semaphore,
    // and submits a Vulkan command buffer waiting on that semaphore to blit buffer -> VkImage.
    bool renderSyntheticPlateAndBlit(
        uint64_t frame_index,
        float pan_norm,
        float tilt_norm,
        double* out_kernel_ms = nullptr,
        double* out_blit_ms = nullptr
    );

    // Executes GPU-to-GPU vkCmdCopyBufferToImage + layout transitions for shader sampling
    bool copySharedBufferToDisplayImage(bool wait_cuda_semaphore, double* out_blit_ms = nullptr);

    // Reads a single pixel back from GPU (ONLY for unit test verification, never in hot loop)
    bool readbackSamplePixelForTest(uint32_t x, uint32_t y, uint8_t out_rgba[4]) const;

    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    size_t byteSize() const { return byte_size_; }

    void* cudaDevicePtr() const { return cuda_dev_ptr_; }
    VkImage displayImage() const { return display_image_; }
    VkImageView displayImageView() const { return display_image_view_; }
    VkSampler displaySampler() const { return display_sampler_; }
    bool isValid() const { return valid_; }

private:
    bool createSharedBuffer();
    bool createDisplayImage();
    bool createSharedSemaphores();
    bool importIntoCuda();

    VulkanContext* vk_ = nullptr;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    size_t byte_size_ = 0;
    bool valid_ = false;

    // Vulkan shared buffer (zero-copy CUDA target)
    VkBuffer shared_buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory shared_buffer_mem_ = VK_NULL_HANDLE;
    void* win32_mem_handle_ = nullptr;

    // Vulkan display image (sampled by Dear ImGui / 3D Viewport)
    VkImage display_image_ = VK_NULL_HANDLE;
    VkDeviceMemory display_image_mem_ = VK_NULL_HANDLE;
    VkImageView display_image_view_ = VK_NULL_HANDLE;
    VkSampler display_sampler_ = VK_NULL_HANDLE;
    VkImageLayout current_image_layout_ = VK_IMAGE_LAYOUT_UNDEFINED;

    // GPU-timeline synchronization semaphores
    VkSemaphore cuda_done_vk_sem_ = VK_NULL_HANDLE;
    void* cuda_done_win32_handle_ = nullptr;

    // CUDA external handles
    void* cuda_ext_mem_ = nullptr;
    void* cuda_dev_ptr_ = nullptr;
    void* cuda_ext_sem_ = nullptr;
    void* cuda_stream_ = nullptr;
};

// CUDA kernel wrappers (implemented in vulkan_cuda_interop.cu)
void launchSyntheticCinemaPlate4K(
    void* dst_rgba8_dev,
    uint32_t width,
    uint32_t height,
    uint64_t frame_index,
    float pan_norm,
    float tilt_norm,
    void* cuda_stream
);

void launchV210ToRgba16F(
    const void* src_v210_dev,
    void* dst_rgba16f_dev,
    uint32_t width,
    uint32_t height,
    void* cuda_stream
);

} // namespace abuxr
