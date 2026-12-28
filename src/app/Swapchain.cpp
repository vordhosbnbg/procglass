#include "app/Swapchain.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>

namespace procglass {
void Swapchain::destroy(VkDevice device) {
    for (auto sem : acquired)
        vkDestroySemaphore(device, sem, nullptr);
    for (auto& frame : frames) {
        if (frame.mappedUi)
            vkUnmapMemory(device, frame.ui.memory);
        frame.drawing.destroy(device);
        frame.ui.destroy(device);
        vkDestroySemaphore(device, frame.presented, nullptr);
        vkDestroyFence(device, frame.fence, nullptr);
        vkDestroyCommandPool(device, frame.pool, nullptr);
        vkDestroyFramebuffer(device, frame.framebuffer, nullptr);
        vkDestroyImageView(device, frame.view, nullptr);
    }
    frames.clear();
    acquired.clear();
    vkDestroyRenderPass(device, pass, nullptr);
    vkDestroyRenderPass(device, gridPass, nullptr);
    vkDestroyRenderPass(device, scrollPass, nullptr);
    vkDestroySwapchainKHR(device, handle, nullptr);
    handle = {};
    pass = {};
    gridPass = {};
    scrollPass = {};
    next = 0;
}

bool Swapchain::create(VkPhysicalDevice gpu, VkDevice device, uint32_t family, VkSurfaceKHR surface,
                       VkSurfaceFormatKHR format, VkExtent2D requested, bool completeImage) {
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps) != VK_SUCCESS ||
        vkDeviceWaitIdle(device) != VK_SUCCESS)
        return false;
    destroy(device);
    extent = caps.currentExtent;
    transform = caps.currentTransform;
    if (extent.width == std::numeric_limits<uint32_t>::max()) {
        extent.width = std::clamp(requested.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(requested.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (!extent.width || !extent.height)
        return true;
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = surface;
    info.minImageCount = std::max(2u, caps.minImageCount);
    if (caps.maxImageCount && info.minImageCount > caps.maxImageCount)
        return false;
    info.imageFormat = format.format;
    info.imageColorSpace = format.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.preTransform = transform;
    info.compositeAlpha =
        static_cast<VkCompositeAlphaFlagBitsKHR>(caps.supportedCompositeAlpha & -caps.supportedCompositeAlpha);
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = completeImage ? VK_FALSE : VK_TRUE;
    if (vkCreateSwapchainKHR(device, &info, nullptr, &handle) != VK_SUCCESS)
        return false;
    uint32_t count = 0;
    if (vkGetSwapchainImagesKHR(device, handle, &count, nullptr) != VK_SUCCESS || count < 2)
        return false;
    std::vector<VkImage> images(count);
    if (vkGetSwapchainImagesKHR(device, handle, &count, images.data()) != VK_SUCCESS)
        return false;
    VkAttachmentDescription color{};
    color.format = format.format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &ref;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo render{};
    render.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    render.attachmentCount = 1;
    render.pAttachments = &color;
    render.subpassCount = 1;
    render.pSubpasses = &subpass;
    render.dependencyCount = 1;
    render.pDependencies = &dependency;
    if (vkCreateRenderPass(device, &render, nullptr, &pass) != VK_SUCCESS)
        return false;
    if (color.format == VK_FORMAT_B8G8R8A8_UNORM || color.format == VK_FORMAT_R8G8B8A8_UNORM) {
        // Changing only loadOp keeps the framebuffers and pipelines compatible.
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        if (vkCreateRenderPass(device, &render, nullptr, &gridPass) != VK_SUCCESS)
            gridPass = {};
        // Keep the reacquired image outside the scroll render area. Clipped
        // swapchains may discard obscured pixels between presentations.
        if (gridPass && completeImage && transform == VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) {
            color.initialLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            if (vkCreateRenderPass(device, &render, nullptr, &scrollPass) != VK_SUCCESS)
                scrollPass = {};
        }
    }
    frames.resize(count);
    acquired.resize(count + 1);
    VkSemaphoreCreateInfo sem{};
    sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (auto& slot : acquired) {
        if (vkCreateSemaphore(device, &sem, nullptr, &slot) != VK_SUCCESS)
            return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        auto& frame = frames[i];
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = images[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device, &view, nullptr, &frame.view) != VK_SUCCESS)
            return false;
        VkFramebufferCreateInfo fb{};
        fb.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb.renderPass = pass;
        fb.attachmentCount = 1;
        fb.pAttachments = &frame.view;
        fb.width = extent.width;
        fb.height = extent.height;
        fb.layers = 1;
        if (vkCreateFramebuffer(device, &fb, nullptr, &frame.framebuffer) != VK_SUCCESS)
            return false;
        VkCommandPoolCreateInfo pool{};
        pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool.queueFamilyIndex = family;
        if (vkCreateCommandPool(device, &pool, nullptr, &frame.pool) != VK_SUCCESS)
            return false;
        VkCommandBufferAllocateInfo cmd{};
        cmd.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cmd.commandPool = frame.pool;
        cmd.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cmd.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device, &cmd, &frame.command) != VK_SUCCESS)
            return false;
        VkFenceCreateInfo fence{};
        fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(device, &fence, nullptr, &frame.fence) != VK_SUCCESS ||
            vkCreateSemaphore(device, &sem, nullptr, &frame.presented) != VK_SUCCESS)
            return false;
    }
    return true;
}
} // namespace procglass
