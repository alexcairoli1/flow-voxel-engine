#pragma once

#include "gpu.h"

class Swapchain {
public:
    Swapchain(Gpu& gpu, uint32_t width, uint32_t height, bool vsync);
    ~Swapchain();
    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;

    void recreate(uint32_t width, uint32_t height);

    VkSwapchainKHR handle() const { return swapchain_; }
    VkExtent2D extent() const { return extent_; }
    VkImage image(uint32_t index) const { return images_[index]; }
    uint32_t imageCount() const { return static_cast<uint32_t>(images_.size()); }
    VkSemaphore renderFinished(uint32_t index) const { return renderFinished_[index]; }
    const char* presentModeName() const;

private:
    void create(uint32_t width, uint32_t height);
    void destroy();

    Gpu& gpu_;
    bool vsync_;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkExtent2D extent_{};
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    VkPresentModeKHR presentMode_ = VK_PRESENT_MODE_FIFO_KHR;
    std::vector<VkImage> images_;
    std::vector<VkSemaphore> renderFinished_;
};
