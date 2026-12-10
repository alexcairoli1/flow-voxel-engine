#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

struct SDL_Window;

// Prints the failure at once (a lost device can hang the clean-up that runs
// before the exception is reported); a lost device also prints the GPU's last
// checkpoints and ends the program there.
void vkCheckFailed(const char* expr, VkResult result);
#define VK_CHECK(expr)                                                                                     \
    do {                                                                                                   \
        VkResult vkCheckResult_ = (expr);                                                                  \
        if (vkCheckResult_ != VK_SUCCESS) vkCheckFailed(#expr, vkCheckResult_);                         \
    } while (0)

struct GpuImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent3D extent{};
    VkDeviceSize bytes = 0;
};

struct GpuBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    void* mapped = nullptr;
};

// Owns the Vulkan instance, device and queue. One queue family that supports
// graphics, compute and present is used for everything in Phase 0; async
// compute on a second queue comes later.
class Gpu {
public:
    Gpu(SDL_Window* window, bool validation);
    ~Gpu();
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;

    VkInstance instance() const { return instance_; }
    VkPhysicalDevice physical() const { return physical_; }
    VkDevice device() const { return device_; }
    VkQueue queue() const { return queue_; }
    uint32_t queueFamily() const { return queueFamily_; }
    VkSurfaceKHR surface() const { return surface_; }
    VkCommandPool commandPool() const { return commandPool_; }
    const VkPhysicalDeviceProperties& properties() const { return properties_; }
    const char* deviceName() const { return properties_.deviceName; }

    GpuImage createImage(VkImageType type, VkFormat format, VkExtent3D extent, VkImageUsageFlags usage);
    void destroyImage(GpuImage& image);
    GpuBuffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible);
    void destroyBuffer(GpuBuffer& buffer);
    VkShaderModule loadShader(const std::string& path);

    // GPU hang diagnostics. With VK_NV_device_diagnostic_checkpoints (NVIDIA)
    // checkpoint() marks a point in a command buffer; after a lost device or a
    // fence that never signals, the last checkpoints the GPU reached are
    // printed, named by describeCheckpoint.
    void checkpoint(VkCommandBuffer cmd, uint32_t tag) const;
    void printCheckpoints() const;
    std::string (*describeCheckpoint)(uint32_t tag) = nullptr;
    // Waits for a fence, printing what it waits for every 5 s; after 30 s it
    // prints the checkpoints and ends the program.
    void waitFence(VkFence fence, const char* what) const;

    // Records and submits a one-off command buffer, then waits for it.
    template <typename F>
    void immediate(F&& record) {
        VkCommandBuffer cmd = beginImmediate();
        record(cmd);
        endImmediate(cmd);
    }

    void requireFormat(VkFormat format, VkFormatFeatureFlags features, const char* what) const;

private:
    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags flags) const;
    VkCommandBuffer beginImmediate();
    void endImmediate(VkCommandBuffer cmd);

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queueFamily_ = 0;
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties properties_{};
    VkPhysicalDeviceMemoryProperties memoryProperties_{};
    bool hasCheckpoints = false;
    PFN_vkCmdSetCheckpointNV setCheckpoint = nullptr;
    PFN_vkGetQueueCheckpointDataNV getCheckpoints = nullptr;
};

// Inserts a full compute/transfer barrier. Phase 0 favours simple, correct
// synchronisation over fine-grained barriers.
void computeBarrier(VkCommandBuffer cmd);
void imageLayoutBarrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                        VkPipelineStageFlags srcStage, VkAccessFlags srcAccess, VkPipelineStageFlags dstStage,
                        VkAccessFlags dstAccess);
