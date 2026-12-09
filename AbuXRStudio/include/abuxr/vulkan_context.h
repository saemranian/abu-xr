#pragma once

#include <volk.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct GLFWwindow;

namespace abuxr {

struct GpuDeviceInfo {
    std::string vulkan_device_name;
    std::string cuda_device_name;
    uint32_t vulkan_api_version = 0;
    int cuda_device_index = -1;
    uint64_t vram_bytes = 0;
    std::array<uint8_t, 16> uuid{};
    bool uuid_matched = false;
    bool supports_external_memory_win32 = false;
    bool supports_external_semaphore_win32 = false;
};

class VulkanContext {
public:
    VulkanContext() = default;
    ~VulkanContext();

    VulkanContext(const VulkanContext&) = delete;
    VulkanContext& operator=(const VulkanContext&) = delete;

    // Pass window = nullptr for pure headless compute/interop mode (CTest & --headless-selftest)
    bool initialize(GLFWwindow* window = nullptr, bool enable_validation = false);
    void shutdown();

    void waitIdle() const;

    uint32_t findMemoryType(uint32_t type_filter, VkMemoryPropertyFlags properties) const;

    VkCommandBuffer beginSingleTimeCommands() const;
    void endSingleTimeCommands(VkCommandBuffer cmd) const;

    // Accessors
    VkInstance instance() const { return instance_; }
    VkPhysicalDevice physicalDevice() const { return physical_device_; }
    VkDevice device() const { return device_; }
    VkQueue graphicsQueue() const { return graphics_queue_; }
    uint32_t graphicsQueueFamily() const { return graphics_queue_family_; }
    VkCommandPool commandPool() const { return command_pool_; }
    VkDescriptorPool descriptorPool() const { return descriptor_pool_; }
    const GpuDeviceInfo& deviceInfo() const { return info_; }
    bool isInitialized() const { return initialized_; }

private:
    bool createInstance(GLFWwindow* window, bool enable_validation);
    bool pickPhysicalDeviceAndMatchCuda();
    bool createLogicalDevice();
    bool createCommandAndDescriptorPools();

    bool initialized_ = false;
    bool headless_ = true;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue graphics_queue_ = VK_NULL_HANDLE;
    uint32_t graphics_queue_family_ = 0;
    VkCommandPool command_pool_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;

    GpuDeviceInfo info_{};
};

} // namespace abuxr
