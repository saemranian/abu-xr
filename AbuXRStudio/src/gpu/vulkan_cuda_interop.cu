#include "abuxr/vulkan_cuda_interop.h"

#include <windows.h>
#include <cuda_fp16.h>
#include <cuda_runtime.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>

namespace abuxr {

namespace {

__device__ __forceinline__ uint8_t clampU8(float v) {
    v = fminf(fmaxf(v, 0.0f), 255.0f);
    return static_cast<uint8_t>(v + 0.5f);
}

// Direct 4K 24fps GPU test plate kernel writing RGBA8 directly into Vulkan-shared VRAM
__global__ void syntheticCinemaPlate4KKernel(
    uint8_t* __restrict__ dst_rgba,
    uint32_t width,
    uint32_t height,
    uint64_t frame_index,
    float pan_norm,
    float tilt_norm
) {
    const uint32_t x = blockIdx.x * blockDim.x + threadIdx.x;
    const uint32_t y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= width || y >= height) return;

    const float u = static_cast<float>(x) / static_cast<float>(width);
    const float v = static_cast<float>(y) / static_cast<float>(height);
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const float t = static_cast<float>(frame_index) / 24.0f;

    // 1. Studio CYC gradient backdrop + subtle tracking grid
    float r = 14.0f + 18.0f * (1.0f - v);
    float g = 24.0f + 42.0f * (1.0f - v);
    float b = 30.0f + 34.0f * (1.0f - v);

    // Subtle 3D perspective studio grid on lower half
    if (v > 0.52f) {
        const float gy = (v - 0.52f) / 0.48f;
        const float gx = (u - 0.5f + pan_norm * 0.25f) / (0.18f + gy * 0.85f);
        const float grid_x = fabsf(gx * 8.0f - floorf(gx * 8.0f + 0.5f));
        const float grid_y = fabsf(gy * 10.0f - floorf(gy * 10.0f + 0.5f));
        if (grid_x < 0.04f || grid_y < 0.04f) {
            r += 16.0f;
            g += 55.0f;
            b += 44.0f;
        }
    }

    // 2. Animated calibrated actor silhouette + concentric depth rings
    const float cx = 0.5f + 0.16f * sinf(t * 1.4f) - pan_norm * 0.18f;
    const float cy = 0.58f + tilt_norm * 0.12f;
    const float dx = (u - cx) * aspect;
    const float dy = (v - cy);
    const float torso_d = sqrtf((dx * dx) / (0.11f * 0.11f) + (dy * dy) / (0.26f * 0.26f));
    const float head_dy = (v - (cy - 0.26f));
    const float head_d = sqrtf(dx * dx + head_dy * head_dy) / 0.075f;

    if (torso_d < 1.0f || head_d < 1.0f) {
        // Warm studio key light + emerald rim light on actor proxy
        const float rim = fminf(1.0f, fmaxf(0.0f, (fminf(torso_d, head_d) - 0.72f) / 0.28f));
        const float key = 0.55f + 0.45f * fmaxf(0.0f, -dx * 3.0f);
        r = 165.0f * key + 20.0f * rim;
        g = 132.0f * key + 185.0f * rim;
        b = 112.0f * key + 135.0f * rim;
    }

    // 3. Top SMPTE timecode/frame progress bar + calibration border
    if (y < 24) {
        const float sweep = fmodf(t * 0.5f, 1.0f);
        const bool active_bar = fabsf(u - sweep) < 0.04f;
        r = active_bar ? 16.0f : 20.0f;
        g = active_bar ? 210.0f : 22.0f;
        b = active_bar ? 140.0f : 26.0f;
    }

    // 4. Crisp 4K corner resolution calibration checkerboard (top-left & bottom-right)
    if ((x < 64 && y >= 24 && y < 88) || (x >= width - 64 && y >= height - 64)) {
        const uint32_t chk = ((x >> 3) ^ (y >> 3)) & 1U;
        const float c = chk ? 235.0f : 18.0f;
        r = c;
        g = c;
        b = c;
    }

    const size_t idx = (static_cast<size_t>(y) * width + x) * 4ULL;
    dst_rgba[idx + 0] = clampU8(r);
    dst_rgba[idx + 1] = clampU8(g);
    dst_rgba[idx + 2] = clampU8(b);
    dst_rgba[idx + 3] = 255;
}

// 10-bit SDI v210 -> RGBA16F GPU unpack kernel (ready for Phase 3 DeckLink 10-bit YUV422 ingest)
__global__ void v210ToRgba16FKernel(
    const uint32_t* __restrict__ src_v210,
    __half* __restrict__ dst_rgba16f,
    uint32_t width,
    uint32_t height
) {
    // Each group of 4 uint32_t words in v210 encodes 6 pixels (128 bits = 6 YUV422 10-bit pixels)
    const uint32_t group_x = blockIdx.x * blockDim.x + threadIdx.x;
    const uint32_t y = blockIdx.y * blockDim.y + threadIdx.y;
    const uint32_t groups_per_row = (width + 5U) / 6U;
    if (group_x >= groups_per_row || y >= height) return;

    // v210 stride is aligned to 48 words (128 bytes) in DeckLink SDK
    const uint32_t stride_words = ((groups_per_row * 4U + 31U) / 32U) * 32U;
    const uint32_t* row = src_v210 + static_cast<size_t>(y) * stride_words + group_x * 4U;

    const uint32_t w0 = row[0];
    const uint32_t w1 = row[1];
    const uint32_t w2 = row[2];
    const uint32_t w3 = row[3];

    const uint32_t cb0 =  w0        & 0x3FFU;
    const uint32_t y0  = (w0 >> 10) & 0x3FFU;
    const uint32_t cr0 = (w0 >> 20) & 0x3FFU;
    const uint32_t y1  =  w1        & 0x3FFU;
    const uint32_t cb2 = (w1 >> 10) & 0x3FFU;
    const uint32_t y2  = (w1 >> 20) & 0x3FFU;
    const uint32_t cr2 =  w2        & 0x3FFU;
    const uint32_t y3  = (w2 >> 10) & 0x3FFU;
    const uint32_t cb4 = (w2 >> 20) & 0x3FFU;
    const uint32_t y4  =  w3        & 0x3FFU;
    const uint32_t cr4 = (w3 >> 10) & 0x3FFU;
    const uint32_t y5  = (w3 >> 20) & 0x3FFU;

    const uint32_t ys[6]  = { y0,  y1,  y2,  y3,  y4,  y5 };
    const uint32_t cbs[6] = { cb0, cb0, cb2, cb2, cb4, cb4 };
    const uint32_t crs[6] = { cr0, cr0, cr2, cr2, cr4, cr4 };

    const uint32_t base_x = group_x * 6U;
    for (uint32_t k = 0; k < 6U; ++k) {
        const uint32_t px = base_x + k;
        if (px >= width) break;
        // Rec.709 10-bit limited-range YCbCr -> linear-ish normalized [0,1] RGB
        const float yf  = (static_cast<float>(ys[k]) - 64.0f) / 876.0f;
        const float cbf = (static_cast<float>(cbs[k]) - 512.0f) / 896.0f;
        const float crf = (static_cast<float>(crs[k]) - 512.0f) / 896.0f;

        const float r = fminf(fmaxf(yf + 1.5748f * crf, 0.0f), 1.0f);
        const float g = fminf(fmaxf(yf - 0.1873f * cbf - 0.4681f * crf, 0.0f), 1.0f);
        const float b = fminf(fmaxf(yf + 1.8556f * cbf, 0.0f), 1.0f);

        const size_t out_idx = (static_cast<size_t>(y) * width + px) * 4ULL;
        dst_rgba16f[out_idx + 0] = __float2half(r);
        dst_rgba16f[out_idx + 1] = __float2half(g);
        dst_rgba16f[out_idx + 2] = __float2half(b);
        dst_rgba16f[out_idx + 3] = __float2half(1.0f);
    }
}

void cmdTransitionImageLayout(
    VkCommandBuffer cmd,
    VkImage image,
    VkImageLayout old_layout,
    VkImageLayout new_layout
) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;

    VkPipelineStageFlags src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;

    if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED &&
        new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
               new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
               new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    }

    vkCmdPipelineBarrier(
        cmd,
        src_stage, dst_stage,
        0,
        0, nullptr,
        0, nullptr,
        1, &barrier
    );
}

} // namespace

void launchSyntheticCinemaPlate4K(
    void* dst_rgba8_dev,
    uint32_t width,
    uint32_t height,
    uint64_t frame_index,
    float pan_norm,
    float tilt_norm,
    void* cuda_stream
) {
    if (!dst_rgba8_dev || width == 0 || height == 0) return;
    const dim3 block(16, 16);
    const dim3 grid((width + block.x - 1U) / block.x, (height + block.y - 1U) / block.y);
    syntheticCinemaPlate4KKernel<<<grid, block, 0, static_cast<cudaStream_t>(cuda_stream)>>>(
        static_cast<uint8_t*>(dst_rgba8_dev),
        width,
        height,
        frame_index,
        pan_norm,
        tilt_norm
    );
}

void launchV210ToRgba16F(
    const void* src_v210_dev,
    void* dst_rgba16f_dev,
    uint32_t width,
    uint32_t height,
    void* cuda_stream
) {
    if (!src_v210_dev || !dst_rgba16f_dev || width == 0 || height == 0) return;
    const uint32_t groups_per_row = (width + 5U) / 6U;
    const dim3 block(16, 16);
    const dim3 grid((groups_per_row + block.x - 1U) / block.x, (height + block.y - 1U) / block.y);
    v210ToRgba16FKernel<<<grid, block, 0, static_cast<cudaStream_t>(cuda_stream)>>>(
        static_cast<const uint32_t*>(src_v210_dev),
        static_cast<__half*>(dst_rgba16f_dev),
        width,
        height
    );
}

SharedGpuFrame::~SharedGpuFrame() {
    destroy();
}

bool SharedGpuFrame::create(VulkanContext& vk_ctx, uint32_t width, uint32_t height) {
    destroy();
    if (!vk_ctx.isInitialized() || width == 0 || height == 0) return false;

    vk_ = &vk_ctx;
    width_ = width;
    height_ = height;
    byte_size_ = static_cast<size_t>(width) * static_cast<size_t>(height) * 4ULL;

    if (!createSharedBuffer() ||
        !createDisplayImage() ||
        !createSharedSemaphores() ||
        !importIntoCuda()) {
        destroy();
        return false;
    }

    valid_ = true;
    return true;
}

void SharedGpuFrame::destroy() {
    if (vk_ && vk_->isInitialized()) {
        vk_->waitIdle();
    }

    if (cuda_stream_) {
        cudaStreamSynchronize(static_cast<cudaStream_t>(cuda_stream_));
        cudaStreamDestroy(static_cast<cudaStream_t>(cuda_stream_));
        cuda_stream_ = nullptr;
    }
    if (cuda_ext_sem_) {
        cudaDestroyExternalSemaphore(static_cast<cudaExternalSemaphore_t>(cuda_ext_sem_));
        cuda_ext_sem_ = nullptr;
    }
    if (cuda_ext_mem_) {
        cudaDestroyExternalMemory(static_cast<cudaExternalMemory_t>(cuda_ext_mem_));
        cuda_ext_mem_ = nullptr;
    }
    cuda_dev_ptr_ = nullptr;

    if (cuda_done_win32_handle_) {
        CloseHandle(static_cast<HANDLE>(cuda_done_win32_handle_));
        cuda_done_win32_handle_ = nullptr;
    }
    if (win32_mem_handle_) {
        CloseHandle(static_cast<HANDLE>(win32_mem_handle_));
        win32_mem_handle_ = nullptr;
    }

    if (vk_ && vk_->device() != VK_NULL_HANDLE) {
        VkDevice dev = vk_->device();
        if (cuda_done_vk_sem_ != VK_NULL_HANDLE) {
            vkDestroySemaphore(dev, cuda_done_vk_sem_, nullptr);
            cuda_done_vk_sem_ = VK_NULL_HANDLE;
        }
        if (display_sampler_ != VK_NULL_HANDLE) {
            vkDestroySampler(dev, display_sampler_, nullptr);
            display_sampler_ = VK_NULL_HANDLE;
        }
        if (display_image_view_ != VK_NULL_HANDLE) {
            vkDestroyImageView(dev, display_image_view_, nullptr);
            display_image_view_ = VK_NULL_HANDLE;
        }
        if (display_image_ != VK_NULL_HANDLE) {
            vkDestroyImage(dev, display_image_, nullptr);
            display_image_ = VK_NULL_HANDLE;
        }
        if (display_image_mem_ != VK_NULL_HANDLE) {
            vkFreeMemory(dev, display_image_mem_, nullptr);
            display_image_mem_ = VK_NULL_HANDLE;
        }
        if (shared_buffer_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(dev, shared_buffer_, nullptr);
            shared_buffer_ = VK_NULL_HANDLE;
        }
        if (shared_buffer_mem_ != VK_NULL_HANDLE) {
            vkFreeMemory(dev, shared_buffer_mem_, nullptr);
            shared_buffer_mem_ = VK_NULL_HANDLE;
        }
    }

    current_image_layout_ = VK_IMAGE_LAYOUT_UNDEFINED;
    valid_ = false;
    vk_ = nullptr;
}

bool SharedGpuFrame::createSharedBuffer() {
    VkExternalMemoryBufferCreateInfo ext_buf_ci{};
    ext_buf_ci.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
    ext_buf_ci.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.pNext = &ext_buf_ci;
    bci.size = byte_size_;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateBuffer(vk_->device(), &bci, nullptr, &shared_buffer_) != VK_SUCCESS) {
        std::cerr << "[AbuXR] vkCreateBuffer (external) failed.\n";
        return false;
    }

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(vk_->device(), shared_buffer_, &req);
    const uint32_t mem_type = vk_->findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mem_type == UINT32_MAX) {
        return false;
    }

    VkExportMemoryAllocateInfo export_ai{};
    export_ai.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
    export_ai.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

    VkMemoryDedicatedAllocateInfo ded_ai{};
    ded_ai.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    ded_ai.pNext = &export_ai;
    ded_ai.buffer = shared_buffer_;

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.pNext = &ded_ai;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mem_type;

    if (vkAllocateMemory(vk_->device(), &mai, nullptr, &shared_buffer_mem_) != VK_SUCCESS) {
        std::cerr << "[AbuXR] vkAllocateMemory (external Win32) failed.\n";
        return false;
    }
    if (vkBindBufferMemory(vk_->device(), shared_buffer_, shared_buffer_mem_, 0) != VK_SUCCESS) {
        return false;
    }

    VkMemoryGetWin32HandleInfoKHR hinfo{};
    hinfo.sType = VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR;
    hinfo.memory = shared_buffer_mem_;
    hinfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

    HANDLE handle = nullptr;
    if (vkGetMemoryWin32HandleKHR(vk_->device(), &hinfo, &handle) != VK_SUCCESS || !handle) {
        std::cerr << "[AbuXR] vkGetMemoryWin32HandleKHR failed.\n";
        return false;
    }
    win32_mem_handle_ = handle;
    return true;
}

bool SharedGpuFrame::createDisplayImage() {
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = { width_, height_, 1 };
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vkCreateImage(vk_->device(), &ici, nullptr, &display_image_) != VK_SUCCESS) {
        return false;
    }

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(vk_->device(), display_image_, &req);
    const uint32_t mem_type = vk_->findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mem_type == UINT32_MAX) return false;

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mem_type;

    if (vkAllocateMemory(vk_->device(), &mai, nullptr, &display_image_mem_) != VK_SUCCESS) {
        return false;
    }
    if (vkBindImageMemory(vk_->device(), display_image_, display_image_mem_, 0) != VK_SUCCESS) {
        return false;
    }

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = display_image_;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    ivci.subresourceRange.baseMipLevel = 0;
    ivci.subresourceRange.levelCount = 1;
    ivci.subresourceRange.baseArrayLayer = 0;
    ivci.subresourceRange.layerCount = 1;

    if (vkCreateImageView(vk_->device(), &ivci, nullptr, &display_image_view_) != VK_SUCCESS) {
        return false;
    }

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;

    if (vkCreateSampler(vk_->device(), &sci, nullptr, &display_sampler_) != VK_SUCCESS) {
        return false;
    }

    // Initialize layout to SHADER_READ_ONLY_OPTIMAL so ImGui can bind immediately
    VkCommandBuffer cmd = vk_->beginSingleTimeCommands();
    cmdTransitionImageLayout(cmd, display_image_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    cmdTransitionImageLayout(cmd, display_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk_->endSingleTimeCommands(cmd);
    current_image_layout_ = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    return true;
}

bool SharedGpuFrame::createSharedSemaphores() {
    VkExportSemaphoreCreateInfo export_sci{};
    export_sci.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO;
    export_sci.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;

    VkSemaphoreCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    sci.pNext = &export_sci;

    if (vkCreateSemaphore(vk_->device(), &sci, nullptr, &cuda_done_vk_sem_) != VK_SUCCESS) {
        return false;
    }

    VkSemaphoreGetWin32HandleInfoKHR hinfo{};
    hinfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR;
    hinfo.semaphore = cuda_done_vk_sem_;
    hinfo.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;

    HANDLE sem_handle = nullptr;
    if (vkGetSemaphoreWin32HandleKHR(vk_->device(), &hinfo, &sem_handle) != VK_SUCCESS || !sem_handle) {
        return false;
    }
    cuda_done_win32_handle_ = sem_handle;
    return true;
}

bool SharedGpuFrame::importIntoCuda() {
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(vk_->device(), shared_buffer_, &req);

    cudaExternalMemoryHandleDesc mem_desc{};
    mem_desc.type = cudaExternalMemoryHandleTypeOpaqueWin32;
    mem_desc.handle.win32.handle = win32_mem_handle_;
    mem_desc.size = req.size;

    cudaExternalMemory_t ext_mem = nullptr;
    if (cudaImportExternalMemory(&ext_mem, &mem_desc) != cudaSuccess) {
        std::cerr << "[AbuXR] cudaImportExternalMemory failed.\n";
        return false;
    }
    cuda_ext_mem_ = ext_mem;

    cudaExternalMemoryBufferDesc buf_desc{};
    buf_desc.offset = 0;
    buf_desc.size = byte_size_;
    if (cudaExternalMemoryGetMappedBuffer(&cuda_dev_ptr_, ext_mem, &buf_desc) != cudaSuccess) {
        std::cerr << "[AbuXR] cudaExternalMemoryGetMappedBuffer failed.\n";
        return false;
    }

    cudaExternalSemaphoreHandleDesc sem_desc{};
    sem_desc.type = cudaExternalSemaphoreHandleTypeOpaqueWin32;
    sem_desc.handle.win32.handle = cuda_done_win32_handle_;

    cudaExternalSemaphore_t ext_sem = nullptr;
    if (cudaImportExternalSemaphore(&ext_sem, &sem_desc) != cudaSuccess) {
        std::cerr << "[AbuXR] cudaImportExternalSemaphore failed.\n";
        return false;
    }
    cuda_ext_sem_ = ext_sem;

    cudaStream_t stream = nullptr;
    if (cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) != cudaSuccess) {
        return false;
    }
    cuda_stream_ = stream;
    return true;
}

bool SharedGpuFrame::renderSyntheticPlateAndBlit(
    uint64_t frame_index,
    float pan_norm,
    float tilt_norm,
    double* out_kernel_ms,
    double* out_blit_ms
) {
    if (!valid_) return false;

    const auto t0 = std::chrono::steady_clock::now();
    cudaStream_t stream = static_cast<cudaStream_t>(cuda_stream_);

    launchSyntheticCinemaPlate4K(
        cuda_dev_ptr_, width_, height_, frame_index, pan_norm, tilt_norm, stream);
    if (cudaGetLastError() != cudaSuccess) {
        return false;
    }

    cudaExternalSemaphoreSignalParams sig_params{};
    cudaExternalSemaphore_t ext_sem = static_cast<cudaExternalSemaphore_t>(cuda_ext_sem_);
    if (cudaSignalExternalSemaphoresAsync(&ext_sem, &sig_params, 1, stream) != cudaSuccess) {
        return false;
    }
    const auto t1 = std::chrono::steady_clock::now();

    double blit_ms = 0.0;
    const bool ok = copySharedBufferToDisplayImage(true, &blit_ms);

    if (out_kernel_ms) {
        *out_kernel_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    }
    if (out_blit_ms) {
        *out_blit_ms = blit_ms;
    }
    return ok;
}

bool SharedGpuFrame::copySharedBufferToDisplayImage(bool wait_cuda_semaphore, double* out_blit_ms) {
    if (!valid_) return false;
    const auto t0 = std::chrono::steady_clock::now();

    VkCommandBufferAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandPool = vk_->commandPool();
    alloc.commandBufferCount = 1;

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(vk_->device(), &alloc, &cmd) != VK_SUCCESS) {
        return false;
    }

    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);

    cmdTransitionImageLayout(
        cmd, display_image_, current_image_layout_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = { 0, 0, 0 };
    region.imageExtent = { width_, height_, 1 };

    vkCmdCopyBufferToImage(
        cmd, shared_buffer_, display_image_,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    cmdTransitionImageLayout(
        cmd, display_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    current_image_layout_ = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    vkEndCommandBuffer(cmd);

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    if (wait_cuda_semaphore) {
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &cuda_done_vk_sem_;
        si.pWaitDstStageMask = &wait_stage;
    }

    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    vkCreateFence(vk_->device(), &fci, nullptr, &fence);

    const VkResult res = vkQueueSubmit(vk_->graphicsQueue(), 1, &si, fence);
    if (res == VK_SUCCESS) {
        vkWaitForFences(vk_->device(), 1, &fence, VK_TRUE, UINT64_MAX);
    }
    vkDestroyFence(vk_->device(), fence, nullptr);
    vkFreeCommandBuffers(vk_->device(), vk_->commandPool(), 1, &cmd);

    const auto t1 = std::chrono::steady_clock::now();
    if (out_blit_ms) {
        *out_blit_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    }
    return res == VK_SUCCESS;
}

bool SharedGpuFrame::readbackSamplePixelForTest(uint32_t x, uint32_t y, uint8_t out_rgba[4]) const {
    if (!valid_ || x >= width_ || y >= height_) return false;
    const size_t offset = (static_cast<size_t>(y) * width_ + x) * 4ULL;
    cudaStreamSynchronize(static_cast<cudaStream_t>(cuda_stream_));
    return cudaMemcpy(
               out_rgba,
               static_cast<const uint8_t*>(cuda_dev_ptr_) + offset,
               4,
               cudaMemcpyDeviceToHost) == cudaSuccess;
}

} // namespace abuxr
