#pragma once

#include "app/CachedDrawing.hpp"
#include <vector>
#include <volk.h>

namespace procglass {
struct FrameResources {
    VkImageView view{};
    VkFramebuffer framebuffer{};
    VkCommandPool pool{};
    VkCommandBuffer command{};
    VkFence fence{};
    VkSemaphore presented{};
    ImageDrawing drawing;
    DeviceBuffer ui;
    void* mappedUi{};
    VkDeviceSize uiCapacity{};
};

class Swapchain {
  public:
    // The device is idle whenever these resources are replaced or released.
    bool create(VkPhysicalDevice gpu, VkDevice device, uint32_t family, VkSurfaceKHR surface, VkSurfaceFormatKHR format,
                VkExtent2D requested, bool completeImage);
    void destroy(VkDevice device);
    VkSwapchainKHR handle{};
    VkRenderPass pass{}, gridPass{}, scrollPass{};
    VkExtent2D extent{};
    VkSurfaceTransformFlagBitsKHR transform{};
    std::vector<FrameResources> frames;
    std::vector<VkSemaphore> acquired;
    uint32_t next{};
};
} // namespace procglass
