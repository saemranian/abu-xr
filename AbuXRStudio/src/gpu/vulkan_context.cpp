#include "abuxr/vulkan_context.h"

#include <GLFW/glfw3.h>
#include <cuda_runtime.h>
#include <algorithm>
#include <cstring>
#include <iostream>
#include <iterator>
#include <vector>

namespace abuxr {

namespace {

bool hasExtension(const std::vector<VkExtensionProperties>& exts, const char* name) {
    for (const auto& e : exts) {
        if (std::strcmp(e.extensionName, name) == 0) return true;
    }
    return false;
}

} // namespace

VulkanContext::~VulkanContext() {
    shutdown();
}

bool VulkanContext::initialize(GLFWwindow* window, bool enable_validation) {
    if (initialized_) return true;
    headless_ = (window == nullptr);

    if (volkInitialize() != VK_SUCCESS) {
        std::cerr << "[AbuXR] volkInitialize() failed — Vulkan loader not available.\n";
        return false;
    }

    if (!createInstance(window, enable_validation)) {
        shutdown();
        return false;
    }
    if (!pickPhysicalDeviceAndMatchCuda()) {
        shutdown();
        return false;
    }
    if (!createLogicalDevice()) {
        shutdown();
        return false;
    }
    if (!createCommandAndDescriptorPools()) {
        shutdown();
        return false;
    }

    initialized_ = true;
    return true;
}

void VulkanContext::shutdown() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        if (descriptor_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, descriptor_pool_, nullptr);
            descriptor_pool_ = VK_NULL_HANDLE;
        }
        if (command_pool_ != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device_, command_pool_, nullptr);
            command_pool_ = VK_NULL_HANDLE;
        }
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
    physical_device_ = VK_NULL_HANDLE;
    graphics_queue_ = VK_NULL_HANDLE;
    initialized_ = false;
}

void VulkanContext::waitIdle() const {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
    }
}

bool VulkanContext::createInstance(GLFWwindow* window, bool enable_validation) {
    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = "Abu XR Studio";
    app_info.applicationVersion = VK_MAKE_VERSION(0, 0, 1);
    app_info.pEngineName = "AbuXRCore";
    app_info.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    app_info.apiVersion = VK_API_VERSION_1_3;

    std::vector<const char*> extensions;
    if (window != nullptr) {
        uint32_t glfw_ext_count = 0;
        const char** glfw_exts = glfwGetRequiredInstanceExtensions(&glfw_ext_count);
        if (glfw_exts && glfw_ext_count > 0) {
            extensions.assign(glfw_exts, glfw_exts + glfw_ext_count);
        }
    }

    std::vector<const char*> layers;
    if (enable_validation) {
        uint32_t layer_count = 0;
        vkEnumerateInstanceLayerProperties(&layer_count, nullptr);
        std::vector<VkLayerProperties> avail(layer_count);
        vkEnumerateInstanceLayerProperties(&layer_count, avail.data());
        for (const auto& l : avail) {
            if (std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0) {
                layers.push_back("VK_LAYER_KHRONOS_validation");
                break;
            }
        }
    }

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app_info;
    ci.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    ci.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
    ci.enabledLayerCount = static_cast<uint32_t>(layers.size());
    ci.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();

    if (vkCreateInstance(&ci, nullptr, &instance_) != VK_SUCCESS) {
        std::cerr << "[AbuXR] vkCreateInstance failed.\n";
        return false;
    }

    volkLoadInstance(instance_);
    return true;
}

bool VulkanContext::pickPhysicalDeviceAndMatchCuda() {
    uint32_t gpu_count = 0;
    vkEnumeratePhysicalDevices(instance_, &gpu_count, nullptr);
    if (gpu_count == 0) {
        std::cerr << "[AbuXR] No Vulkan physical devices found.\n";
        return false;
    }

    std::vector<VkPhysicalDevice> gpus(gpu_count);
    vkEnumeratePhysicalDevices(instance_, &gpu_count, gpus.data());

    int cuda_count = 0;
    if (cudaGetDeviceCount(&cuda_count) != cudaSuccess) {
        cuda_count = 0;
    }

    int best_score = -1;
    VkPhysicalDevice best_gpu = VK_NULL_HANDLE;
    uint32_t best_family = 0;
    GpuDeviceInfo best_info{};

    for (VkPhysicalDevice gpu : gpus) {
        VkPhysicalDeviceIDProperties id_props{};
        id_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
        VkPhysicalDeviceProperties2 props2{};
        props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        props2.pNext = &id_props;
        vkGetPhysicalDeviceProperties2(gpu, &props2);

        uint32_t ext_count = 0;
        vkEnumerateDeviceExtensionProperties(gpu, nullptr, &ext_count, nullptr);
        std::vector<VkExtensionProperties> exts(ext_count);
        vkEnumerateDeviceExtensionProperties(gpu, nullptr, &ext_count, exts.data());

        const bool has_ext_mem = hasExtension(exts, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
        const bool has_ext_sem = hasExtension(exts, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME);
        const bool has_swap = headless_ || hasExtension(exts, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        if (!has_ext_mem || !has_ext_sem || !has_swap) {
            continue;
        }

        uint32_t qf_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qf_count, nullptr);
        std::vector<VkQueueFamilyProperties> qfs(qf_count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qf_count, qfs.data());

        int chosen_family = -1;
        for (uint32_t i = 0; i < qf_count; ++i) {
            if ((qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
                (qfs[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
                chosen_family = static_cast<int>(i);
                break;
            }
        }
        if (chosen_family < 0) continue;

        int matched_cuda = -1;
        std::string cuda_name;
        for (int ci = 0; ci < cuda_count; ++ci) {
            cudaDeviceProp cprop{};
            if (cudaGetDeviceProperties(&cprop, ci) == cudaSuccess) {
                if (std::memcmp(cprop.uuid.bytes, id_props.deviceUUID, VK_UUID_SIZE) == 0) {
                    matched_cuda = ci;
                    cuda_name = cprop.name;
                    break;
                }
            }
        }

        int score = 0;
        if (props2.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score += 1000;
        if (matched_cuda >= 0) score += 500;

        if (score > best_score) {
            best_score = score;
            best_gpu = gpu;
            best_family = static_cast<uint32_t>(chosen_family);

            VkPhysicalDeviceMemoryProperties mem_props{};
            vkGetPhysicalDeviceMemoryProperties(gpu, &mem_props);
            uint64_t vram = 0;
            for (uint32_t h = 0; h < mem_props.memoryHeapCount; ++h) {
                if (mem_props.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                    vram += mem_props.memoryHeaps[h].size;
                }
            }

            best_info.vulkan_device_name = props2.properties.deviceName;
            best_info.vulkan_api_version = props2.properties.apiVersion;
            best_info.cuda_device_index = matched_cuda;
            best_info.cuda_device_name = cuda_name;
            best_info.vram_bytes = vram;
            std::memcpy(best_info.uuid.data(), id_props.deviceUUID, VK_UUID_SIZE);
            best_info.uuid_matched = (matched_cuda >= 0);
            best_info.supports_external_memory_win32 = has_ext_mem;
            best_info.supports_external_semaphore_win32 = has_ext_sem;
        }
    }

    if (best_gpu == VK_NULL_HANDLE) {
        std::cerr << "[AbuXR] No Vulkan GPU with Win32 external memory/semaphore support found.\n";
        return false;
    }

    physical_device_ = best_gpu;
    graphics_queue_family_ = best_family;
    info_ = best_info;

    if (info_.cuda_device_index >= 0) {
        if (cudaSetDevice(info_.cuda_device_index) != cudaSuccess || cudaFree(0) != cudaSuccess) {
            std::cerr << "[AbuXR] Failed to initialize matched CUDA device #" << info_.cuda_device_index << "\n";
            return false;
        }
    } else {
        std::cerr << "[AbuXR] Warning: Vulkan GPU UUID did not match any CUDA device.\n";
        return false;
    }

    return true;
}

bool VulkanContext::createLogicalDevice() {
    const float q_prio = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = graphics_queue_family_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &q_prio;

    std::vector<const char*> dev_exts = {
        VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
        VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,
        VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME,
        VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME,
    };
    if (!headless_) {
        dev_exts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    VkPhysicalDeviceFeatures features{};
    features.samplerAnisotropy = VK_TRUE;

    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = static_cast<uint32_t>(dev_exts.size());
    dci.ppEnabledExtensionNames = dev_exts.data();
    dci.pEnabledFeatures = &features;

    if (vkCreateDevice(physical_device_, &dci, nullptr, &device_) != VK_SUCCESS) {
        std::cerr << "[AbuXR] vkCreateDevice failed.\n";
        return false;
    }

    volkLoadDevice(device_);
    vkGetDeviceQueue(device_, graphics_queue_family_, 0, &graphics_queue_);
    return true;
}

bool VulkanContext::createCommandAndDescriptorPools() {
    VkCommandPoolCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = graphics_queue_family_;

    if (vkCreateCommandPool(device_, &cpci, nullptr, &command_pool_) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorPoolSize pool_sizes[] = {
        { VK_DESCRIPTOR_TYPE_SAMPLER, 64 },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 128 },
        { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64 },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 64 },
        { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64 },
    };

    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpci.maxSets = 256;
    dpci.poolSizeCount = static_cast<uint32_t>(std::size(pool_sizes));
    dpci.pPoolSizes = pool_sizes;

    if (vkCreateDescriptorPool(device_, &dpci, nullptr, &descriptor_pool_) != VK_SUCCESS) {
        return false;
    }

    return true;
}

uint32_t VulkanContext::findMemoryType(uint32_t type_filter, VkMemoryPropertyFlags properties) const {
    VkPhysicalDeviceMemoryProperties mem_props{};
    vkGetPhysicalDeviceMemoryProperties(physical_device_, &mem_props);
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
        if ((type_filter & (1U << i)) &&
            (mem_props.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    return UINT32_MAX;
}

VkCommandBuffer VulkanContext::beginSingleTimeCommands() const {
    VkCommandBufferAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandPool = command_pool_;
    alloc.commandBufferCount = 1;

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device_, &alloc, &cmd);

    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

void VulkanContext::endSingleTimeCommands(VkCommandBuffer cmd) const {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkQueueSubmit(graphics_queue_, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(graphics_queue_);
    vkFreeCommandBuffers(device_, command_pool_, 1, &cmd);
}

} // namespace abuxr
