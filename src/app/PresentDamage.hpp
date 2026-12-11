#pragma once

#include <imgui.h>
#include <span>
#include <vulkan/vulkan.h>

namespace procglass {
// An empty result requests full damage. Input and output have the same maximum capacity.
unsigned framebufferDamage(std::span<const ImVec4> logical, const ImDrawData& draw, VkExtent2D extent,
                           std::span<VkRectLayerKHR> pixels);
} // namespace procglass
