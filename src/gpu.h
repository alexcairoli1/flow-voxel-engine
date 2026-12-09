#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

struct SDL_Window;

#define VK_CHECK(expr)                                                                                     \
    do {                                                                                                   \
        VkResult vkCheckResult_ = (expr);                                                                  \
        if (vkCheckResult_ != VK_SUCCESS) {                                                                \
            throw std::runtime_error(std::string(#expr) + " failed with VkResult " +                     \
                                     std::to_string(static_cast<int>(vkCheckResult_)));                   \
        }                                                                                                  \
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
};

// Inserts a full compute/transfer barrier. Phase 0 favours simple, correct
// synchronisation over fine-grained barriers.
void computeBarrier(VkCommandBuffer cmd);
void imageLayoutBarrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                        VkPipelineStageFlags srcStage, VkAccessFlags srcAccess, VkPipelineStageFlags dstStage,
                        VkAccessFlags dstAccess);
