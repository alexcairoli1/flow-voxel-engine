#include "swapchain.h"

#include <algorithm>

Swapchain::Swapchain(Gpu& gpu, uint32_t width, uint32_t height, bool vsync) : gpu_(gpu), vsync_(vsync) {
    create(width, height);
}

Swapchain::~Swapchain() { destroy(); }

void Swapchain::recreate(uint32_t width, uint32_t height) {
    vkDeviceWaitIdle(gpu_.device());
    destroy();
    create(width, height);
}

const char* Swapchain::presentModeName() const {
    switch (presentMode_) {
    case VK_PRESENT_MODE_IMMEDIATE_KHR: return "immediate";
    case VK_PRESENT_MODE_MAILBOX_KHR: return "mailbox";
    case VK_PRESENT_MODE_FIFO_KHR: return "vsync";
    default: return "other";
    }
}

void Swapchain::create(uint32_t width, uint32_t height) {
    VkPhysicalDevice physical = gpu_.physical();
    VkSurfaceKHR surface = gpu_.surface();

    VkSurfaceCapabilitiesKHR caps;
    VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps));

    uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatCount, formats.data());
    // The ray marcher writes gamma-encoded colour, so prefer a UNORM target.
    VkSurfaceFormatKHR chosen = formats[0];
    for (const auto& f : formats) {
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
            break;
        }
    }
    format_ = chosen.format;

    uint32_t modeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &modeCount, nullptr);
    std::vector<VkPresentModeKHR> modes(modeCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &modeCount, modes.data());
    presentMode_ = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync_) {
        // Uncapped so frame times can be measured against the 120 fps budget.
        if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end()) {
            presentMode_ = VK_PRESENT_MODE_MAILBOX_KHR;
        } else if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) != modes.end()) {
            presentMode_ = VK_PRESENT_MODE_IMMEDIATE_KHR;
        }
    }

    if (caps.currentExtent.width != UINT32_MAX) {
        extent_ = caps.currentExtent;
    } else {
        extent_.width = std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent_.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    if ((caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0) {
        throw std::runtime_error("Swapchain images cannot be blit targets on this GPU.");
    }

    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0) {
        imageCount = std::min(imageCount, caps.maxImageCount);
    }

    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface;
    info.minImageCount = imageCount;
    info.imageFormat = chosen.format;
    info.imageColorSpace = chosen.colorSpace;
    info.imageExtent = extent_;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = presentMode_;
    info.clipped = VK_TRUE;
    VK_CHECK(vkCreateSwapchainKHR(gpu_.device(), &info, nullptr, &swapchain_));

    uint32_t count = 0;
    vkGetSwapchainImagesKHR(gpu_.device(), swapchain_, &count, nullptr);
    images_.resize(count);
    vkGetSwapchainImagesKHR(gpu_.device(), swapchain_, &count, images_.data());

    renderFinished_.resize(count);
    VkSemaphoreCreateInfo semInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (auto& sem : renderFinished_) {
        VK_CHECK(vkCreateSemaphore(gpu_.device(), &semInfo, nullptr, &sem));
    }
}

void Swapchain::destroy() {
    for (auto sem : renderFinished_) {
        vkDestroySemaphore(gpu_.device(), sem, nullptr);
    }
    renderFinished_.clear();
    images_.clear();
    if (swapchain_ != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(gpu_.device(), swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
}
