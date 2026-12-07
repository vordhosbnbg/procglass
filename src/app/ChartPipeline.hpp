#pragma once
#include <cstdint>
#include <imgui.h>
#include <span>
#include <volk.h>

namespace procglass {
VkPipeline createChartPipeline(VkDevice device, VkRenderPass pass, VkPipelineLayout layout,
                               const VkPipelineVertexInputStateCreateInfo& inputs,
                               std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment);
VkCommandBuffer chartCommand(const ImDrawCmd& cmd);
} // namespace procglass
