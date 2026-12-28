#pragma once

#include <cstdint>
#include <imgui.h>
#include <span>
#include <vulkan/vulkan.h>

namespace procglass {
// A presentation hint describes changes since the last presentation. Reusing pixels
// instead depends on the last drawing into this particular swapchain image.
struct ScrollFrame {
    VkRect2D area{};
    int layout{};
    std::uint64_t numbers{};
    bool sameArea(const ScrollFrame& previous) const {
        return area.offset.x == previous.area.offset.x && area.offset.y == previous.area.offset.y &&
               area.extent.width == previous.area.extent.width && area.extent.height == previous.area.extent.height;
    }
    bool canReuse(const ScrollFrame& previous) const {
        return area.extent.width && area.extent.height && layout == previous.layout && numbers == previous.numbers &&
               sameArea(previous);
    }
};

VkRect2D intersectArea(VkRect2D rect, VkRect2D area);
// Compact the clear list in place. Vulkan requires every clear to have a nonempty extent.
unsigned clipClears(std::span<VkClearRect> rects, VkRect2D area);

// An empty result requests full damage. Input and output have the same maximum capacity.
unsigned framebufferDamage(std::span<const ImVec4> logical, const ImDrawData& draw, VkExtent2D extent,
                           std::span<VkRectLayerKHR> pixels);
} // namespace procglass
