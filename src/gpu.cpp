#include "gpu.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
const Gpu* g_gpu = nullptr;  // for vkCheckFailed's checkpoint dump
}

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <cstdio>
#include <cstring>
#include <fstream>

namespace {

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        std::fprintf(stderr, "[vulkan] %s\n", data->pMessage);
    }
    return VK_FALSE;
}

bool hasLayer(const char* name) {
    uint32_t count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    for (const auto& layer : layers) {
        if (std::strcmp(layer.layerName, name) == 0) {
            return true;
        }
    }
    return false;
}

int deviceScore(const VkPhysicalDeviceProperties& props) {
    switch (props.deviceType) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 3;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 2;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 1;
    default: return 0;
    }
}

} // namespace

Gpu::Gpu(SDL_Window* window, bool validation) {
    std::vector<const char*> extensions;
    if (window != nullptr) {
        uint32_t count = 0;
        const char* const* sdlExtensions = SDL_Vulkan_GetInstanceExtensions(&count);
        if (sdlExtensions == nullptr) {
            throw std::runtime_error(std::string("SDL_Vulkan_GetInstanceExtensions failed: ") + SDL_GetError());
        }
        extensions.assign(sdlExtensions, sdlExtensions + count);
    }

    std::vector<const char*> layers;
    if (validation) {
        if (hasLayer("VK_LAYER_KHRONOS_validation")) {
            layers.push_back("VK_LAYER_KHRONOS_validation");
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        } else {
            std::fprintf(stderr, "Validation requested but VK_LAYER_KHRONOS_validation is not installed.\n");
            validation = false;
        }
    }

    VkApplicationInfo appInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    appInfo.pApplicationName = "Flow Voxel Engine";
    appInfo.pEngineName = "FVE";
    appInfo.apiVersion = VK_API_VERSION_1_3;

    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &appInfo;
    instanceInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    instanceInfo.ppEnabledExtensionNames = extensions.data();
    instanceInfo.enabledLayerCount = static_cast<uint32_t>(layers.size());
    instanceInfo.ppEnabledLayerNames = layers.data();
    VK_CHECK(vkCreateInstance(&instanceInfo, nullptr, &instance_));

    if (validation) {
        VkDebugUtilsMessengerCreateInfoEXT messengerInfo{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        messengerInfo.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messengerInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                    VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                    VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messengerInfo.pfnUserCallback = debugCallback;
        auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
        if (create != nullptr) {
            VK_CHECK(create(instance_, &messengerInfo, nullptr, &messenger_));
        }
    }

    if (window != nullptr && !SDL_Vulkan_CreateSurface(window, instance_, nullptr, &surface_)) {
        throw std::runtime_error(std::string("SDL_Vulkan_CreateSurface failed: ") + SDL_GetError());
    }

    // Pick the best device that has a queue family with graphics + compute (+ present).
    uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(instance_, &deviceCount, nullptr);
    std::vector<VkPhysicalDevice> devices(deviceCount);
    vkEnumeratePhysicalDevices(instance_, &deviceCount, devices.data());
    int bestScore = -1;
    for (VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(candidate, &props);
        if (props.apiVersion < VK_API_VERSION_1_3) {
            continue;
        }
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
        for (uint32_t i = 0; i < familyCount; ++i) {
            const VkQueueFlags needed = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
            if ((families[i].queueFlags & needed) != needed) {
                continue;
            }
            if (surface_ != VK_NULL_HANDLE) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface_, &present);
                if (!present) {
                    continue;
                }
            }
            const int score = deviceScore(props);
            if (score > bestScore) {
                bestScore = score;
                physical_ = candidate;
                queueFamily_ = i;
            }
            break;
        }
    }
    if (physical_ == VK_NULL_HANDLE) {
        throw std::runtime_error("No Vulkan 1.3 GPU with a graphics + compute queue was found.");
    }
    vkGetPhysicalDeviceProperties(physical_, &properties_);
    vkGetPhysicalDeviceMemoryProperties(physical_, &memoryProperties_);

    VkPhysicalDeviceFeatures supported{};
    vkGetPhysicalDeviceFeatures(physical_, &supported);
    if (!supported.shaderStorageImageExtendedFormats) {
        throw std::runtime_error("GPU lacks shaderStorageImageExtendedFormats (needed for r8ui voxel images).");
    }

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex = queueFamily_;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;

    VkPhysicalDeviceFeatures features{};
    features.shaderStorageImageExtendedFormats = VK_TRUE;

    std::vector<const char*> deviceExtensions;
    if (surface_ != VK_NULL_HANDLE) {
        deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
    {
        uint32_t n = 0;
        vkEnumerateDeviceExtensionProperties(physical_, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> exts(n);
        vkEnumerateDeviceExtensionProperties(physical_, nullptr, &n, exts.data());
        for (const auto& e : exts) {
            if (std::strcmp(e.extensionName, VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME) == 0) {
                deviceExtensions.push_back(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
                hasCheckpoints = true;
            }
        }
    }

    // Dynamic rendering (core in 1.3, so every device here has it): the asset
    // editor's panels (Dear ImGui) draw into an image without a render pass.
    VkPhysicalDeviceVulkan13Features features13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = VK_TRUE;

    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.pNext = &features13;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.pEnabledFeatures = &features;
    deviceInfo.enabledExtensionCount = static_cast<uint32_t>(deviceExtensions.size());
    deviceInfo.ppEnabledExtensionNames = deviceExtensions.data();
    VK_CHECK(vkCreateDevice(physical_, &deviceInfo, nullptr, &device_));
    vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);
    if (hasCheckpoints) {
        setCheckpoint = reinterpret_cast<PFN_vkCmdSetCheckpointNV>(vkGetDeviceProcAddr(device_, "vkCmdSetCheckpointNV"));
        getCheckpoints =
            reinterpret_cast<PFN_vkGetQueueCheckpointDataNV>(vkGetDeviceProcAddr(device_, "vkGetQueueCheckpointDataNV"));
    }
    g_gpu = this;

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = queueFamily_;
    VK_CHECK(vkCreateCommandPool(device_, &poolInfo, nullptr, &commandPool_));
}

Gpu::~Gpu() {
    if (g_gpu == this) g_gpu = nullptr;
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        vkDestroyCommandPool(device_, commandPool_, nullptr);
        vkDestroyDevice(device_, nullptr);
    }
    if (surface_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
    }
    if (messenger_ != VK_NULL_HANDLE) {
        auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroy != nullptr) {
            destroy(instance_, messenger_, nullptr);
        }
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
    }
}

uint32_t Gpu::findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags flags) const {
    for (uint32_t i = 0; i < memoryProperties_.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) != 0 && (memoryProperties_.memoryTypes[i].propertyFlags & flags) == flags) {
            return i;
        }
    }
    throw std::runtime_error("No suitable GPU memory type.");
}

void Gpu::requireFormat(VkFormat format, VkFormatFeatureFlags features, const char* what) const {
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(physical_, format, &props);
    if ((props.optimalTilingFeatures & features) != features) {
        throw std::runtime_error(std::string("GPU does not support the image format needed for ") + what);
    }
}

GpuImage Gpu::createImage(VkImageType type, VkFormat format, VkExtent3D extent, VkImageUsageFlags usage) {
    GpuImage result;
    result.format = format;
    result.extent = extent;

    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = type;
    info.format = format;
    info.extent = extent;
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK_CHECK(vkCreateImage(device_, &info, nullptr, &result.image));

    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device_, result.image, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(vkAllocateMemory(device_, &alloc, nullptr, &result.memory));
    VK_CHECK(vkBindImageMemory(device_, result.image, result.memory, 0));
    result.bytes = req.size;

    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image = result.image;
    viewInfo.viewType = type == VK_IMAGE_TYPE_3D ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VK_CHECK(vkCreateImageView(device_, &viewInfo, nullptr, &result.view));
    return result;
}

void Gpu::destroyImage(GpuImage& image) {
    if (image.view != VK_NULL_HANDLE) vkDestroyImageView(device_, image.view, nullptr);
    if (image.image != VK_NULL_HANDLE) vkDestroyImage(device_, image.image, nullptr);
    if (image.memory != VK_NULL_HANDLE) vkFreeMemory(device_, image.memory, nullptr);
    image = {};
}

GpuBuffer Gpu::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible) {
    GpuBuffer result;
    result.size = size;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VK_CHECK(vkCreateBuffer(device_, &info, nullptr, &result.buffer));

    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device_, result.buffer, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    if (hostVisible) {
        // Cached where the GPU offers it: the CPU reads readbacks (chunks
        // leaving the window, collision boxes) byte by byte, which is very
        // slow from uncached, write-combined memory.
        const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        alloc.memoryTypeIndex = UINT32_MAX;
        for (uint32_t i = 0; i < memoryProperties_.memoryTypeCount; ++i) {
            const VkMemoryPropertyFlags f = memoryProperties_.memoryTypes[i].propertyFlags;
            if ((req.memoryTypeBits & (1u << i)) && (f & want) == want && (f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) {
                alloc.memoryTypeIndex = i;
                break;
            }
        }
        if (alloc.memoryTypeIndex == UINT32_MAX) alloc.memoryTypeIndex = findMemoryType(req.memoryTypeBits, want);
    } else {
        alloc.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    }
    VK_CHECK(vkAllocateMemory(device_, &alloc, nullptr, &result.memory));
    VK_CHECK(vkBindBufferMemory(device_, result.buffer, result.memory, 0));
    if (hostVisible) {
        VK_CHECK(vkMapMemory(device_, result.memory, 0, VK_WHOLE_SIZE, 0, &result.mapped));
    }
    return result;
}

void Gpu::destroyBuffer(GpuBuffer& buffer) {
    if (buffer.buffer != VK_NULL_HANDLE) vkDestroyBuffer(device_, buffer.buffer, nullptr);
    if (buffer.memory != VK_NULL_HANDLE) vkFreeMemory(device_, buffer.memory, nullptr);
    buffer = {};
}

VkShaderModule Gpu::loadShader(const std::string& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error("Cannot open shader " + path);
    }
    const auto size = static_cast<size_t>(file.tellg());
    std::vector<uint32_t> code((size + 3) / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(size));

    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = size;
    info.pCode = code.data();
    VkShaderModule module = VK_NULL_HANDLE;
    VK_CHECK(vkCreateShaderModule(device_, &info, nullptr, &module));
    return module;
}

void Gpu::checkpoint(VkCommandBuffer cmd, uint32_t tag) const {
    if (setCheckpoint != nullptr) setCheckpoint(cmd, reinterpret_cast<void*>(uintptr_t(tag)));
}

void Gpu::printCheckpoints() const {
    if (getCheckpoints == nullptr) {
        std::fprintf(stderr, "  (no GPU checkpoints on this driver)\n");
        return;
    }
    uint32_t n = 0;
    getCheckpoints(queue_, &n, nullptr);
    std::vector<VkCheckpointDataNV> data(n, VkCheckpointDataNV{VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV});
    getCheckpoints(queue_, &n, data.data());
    std::fprintf(stderr, "  GPU checkpoints (%u):\n", n);
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t tag = uint32_t(reinterpret_cast<uintptr_t>(data[i].pCheckpointMarker));
        std::string name = describeCheckpoint != nullptr ? describeCheckpoint(tag) : std::to_string(tag);
        std::fprintf(stderr, "    stage 0x%x reached: %s (tag %u)\n", unsigned(data[i].stage), name.c_str(), tag);
    }
    std::fflush(stderr);
}

void Gpu::waitFence(VkFence fence, const char* what) const {
    for (int waited = 0;; waited += 5) {
        const VkResult r = vkWaitForFences(device_, 1, &fence, VK_TRUE, 5ull * 1000 * 1000 * 1000);
        if (r == VK_SUCCESS) return;
        if (r != VK_TIMEOUT) VK_CHECK(r);
        std::fprintf(stderr, "Still waiting for the GPU after %d s: %s\n", waited + 5, what);
        printCheckpoints();
        if (waited + 5 >= 30) {
            std::fprintf(stderr, "GPU hang: giving up after 30 s.\n");
            std::fflush(stdout);
            std::fflush(stderr);
            std::_Exit(4);
        }
    }
}

void vkCheckFailed(const char* expr, VkResult result) {
    std::fprintf(stderr, "Vulkan call failed: %s returned VkResult %d\n", expr, int(result));
    if (result == VK_ERROR_DEVICE_LOST) {
        std::fprintf(stderr, "The GPU device was lost (a GPU fault or a shader that ran too long).\n");
        if (g_gpu != nullptr) g_gpu->printCheckpoints();
        std::fflush(stdout);
        std::fflush(stderr);
        std::_Exit(3);
    }
    std::fflush(stderr);
    throw std::runtime_error(std::string(expr) + " failed with VkResult " + std::to_string(int(result)));
}

VkCommandBuffer Gpu::beginImmediate() {
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = commandPool_;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VK_CHECK(vkAllocateCommandBuffers(device_, &alloc, &cmd));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &begin));
    return cmd;
}

void Gpu::endImmediate(VkCommandBuffer cmd) {
    VK_CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    VK_CHECK(vkQueueSubmit(queue_, 1, &submit, VK_NULL_HANDLE));
    VK_CHECK(vkQueueWaitIdle(queue_));
    vkFreeCommandBuffers(device_, commandPool_, 1, &cmd);
}

void computeBarrier(VkCommandBuffer cmd) {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask =
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT |
        VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 1, &barrier, 0, nullptr, 0, nullptr);
}

void imageLayoutBarrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                        VkPipelineStageFlags srcStage, VkAccessFlags srcAccess, VkPipelineStageFlags dstStage,
                        VkAccessFlags dstAccess) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcAccessMask = srcAccess;
    barrier.dstAccessMask = dstAccess;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}
