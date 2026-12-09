#include "abuxr/vulkan_context.h"
#include "abuxr/vulkan_cuda_interop.h"

#include <iostream>

using namespace abuxr;

int main() {
    VulkanContext vk;
    if (!vk.initialize(nullptr, false)) {
        std::cerr << "[FAIL] VulkanContext::initialize(headless) failed\n";
        return 1;
    }

    const auto& info = vk.deviceInfo();
    if (!info.uuid_matched || info.cuda_device_index < 0) {
        std::cerr << "[FAIL] Vulkan GPU UUID did not match CUDA device\n";
        return 2;
    }
    if (!info.supports_external_memory_win32 || !info.supports_external_semaphore_win32) {
        std::cerr << "[FAIL] Missing Win32 external memory/semaphore extensions\n";
        return 3;
    }

    SharedGpuFrame frame;
    if (!frame.create(vk, 3840, 2160)) {
        std::cerr << "[FAIL] SharedGpuFrame::create(3840x2160) failed\n";
        return 4;
    }
    if (frame.cudaDevicePtr() == nullptr) {
        std::cerr << "[FAIL] Mapped CUDA device pointer is null\n";
        return 5;
    }

    double k_ms = 0.0, b_ms = 0.0;
    for (uint64_t f = 0; f < 5; ++f) {
        if (!frame.renderSyntheticPlateAndBlit(f, 0.1f, -0.05f, &k_ms, &b_ms)) {
            std::cerr << "[FAIL] renderSyntheticPlateAndBlit failed on frame " << f << "\n";
            return 6;
        }
    }

    // Verify top-left checkerboard bright/dark pixels and alpha=255
    uint8_t px_a[4]{}, px_b[4]{};
    if (!frame.readbackSamplePixelForTest(2, 26, px_a) ||
        !frame.readbackSamplePixelForTest(10, 26, px_b)) {
        std::cerr << "[FAIL] readbackSamplePixelForTest failed\n";
        return 7;
    }
    if (px_a[3] != 255 || px_b[3] != 255 || px_a[0] == px_b[0]) {
        std::cerr << "[FAIL] Expected checkerboard pattern mismatch in 4K frame\n";
        return 8;
    }

    std::cout << "[PASS] Vulkan<->CUDA Win32 Interop 4K (3840x2160) verified on "
              << info.cuda_device_name << " | Kernel=" << k_ms << " ms, Blit=" << b_ms << " ms\n";
    return 0;
}
