#include "app/VulkanCharts.hpp"
#include "app/FrameWork.hpp"
#include <atomic>
#include <cstdio>
#include <imgui_impl_vulkan.h>
#include <imgui_internal.h>

namespace procglass {
namespace {
constexpr std::uint32_t vertexShader[]{
#include "staircase.vert.inc"
};
constexpr std::uint32_t fragmentShader[]{
#include "staircase.frag.inc"
};
struct View {
    ImVec2 scale, translation, origin, size;
    std::uint32_t startMs;
    std::int32_t durationMs;
    float limit, fringe;
    std::uint32_t stroke, fill, firstSlot, spanInfo;
    std::array<ChartInstance, 4> edges;
};
static_assert(sizeof(ChartInstance) == 16 && sizeof(View) == 128 && offsetof(View, edges) == 64);
// Same winding and paint order as ImGui's rectangle and two independent AA strokes.
constexpr std::uint16_t indices[]{0, 1,  2,  0,  2,  3,  9,  5,  6,  6,  10, 9,  9,  5,  4,  4,  8,  9,  10, 6,  7,
                                  7, 11, 10, 17, 13, 14, 14, 18, 17, 17, 13, 12, 12, 16, 17, 18, 14, 15, 15, 19, 18};
VkShaderModule shader(VkDevice device, std::span<const std::uint32_t> words) {
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = words.size_bytes();
    info.pCode = words.data();
    VkShaderModule module{};
    return vkCreateShaderModule(device, &info, nullptr, &module) == VK_SUCCESS ? module : VK_NULL_HANDLE;
}
} // namespace
bool VulkanCharts::initialize(VkPhysicalDevice physical, VkDevice device, VkRenderPass pass) {
    device_ = device;
    vkGetPhysicalDeviceMemoryProperties(physical, &memory_);
    VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(View)};
    VkPipelineLayoutCreateInfo layout{};
    layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(device, &layout, nullptr, &layout_) != VK_SUCCESS)
        return false;
    const auto vs = shader(device, vertexShader), fs = shader(device, fragmentShader);
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (auto& stage : stages) {
        stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage.pName = "main";
    }
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    VkVertexInputBindingDescription binding{0, sizeof(ChartInstance), VK_VERTEX_INPUT_RATE_INSTANCE};
    VkVertexInputAttributeDescription attributes[]{{0, 0, VK_FORMAT_R32G32_UINT, 0},
                                                   {1, 0, VK_FORMAT_R32G32_SFLOAT, 8}};
    VkPipelineVertexInputStateCreateInfo inputs{};
    inputs.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    inputs.vertexBindingDescriptionCount = 1;
    inputs.pVertexBindingDescriptions = &binding;
    inputs.vertexAttributeDescriptionCount = 2;
    inputs.pVertexAttributeDescriptions = attributes;
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.scissorCount = viewport.viewportCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo samples{};
    samples.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState color{};
    color.blendEnable = VK_TRUE;
    color.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    color.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    color.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    color.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    color.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &color;
    VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = states;
    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &inputs;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout_;
    info.renderPass = pass;
    const bool ready =
        vs && fs && vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline_) == VK_SUCCESS;
    vkDestroyShaderModule(device, vs, nullptr);
    vkDestroyShaderModule(device, fs, nullptr);
    return ready && makeBuffer(indices_, sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
}
bool VulkanCharts::makeBuffer(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = bytes;
    info.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(device_, &info, nullptr, &buffer.handle) != VK_SUCCESS)
        return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, buffer.handle, &req);
    for (unsigned i = 0; i < memory_.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) ||
            !(memory_.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            continue;
        VkMemoryAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = i;
        if (vkAllocateMemory(device_, &alloc, nullptr, &buffer.memory) != VK_SUCCESS)
            continue;
        if (vkBindBufferMemory(device_, buffer.handle, buffer.memory, 0) == VK_SUCCESS) {
            static std::atomic_uint64_t next{1};
            buffer.identity = next.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        vkFreeMemory(device_, buffer.memory, nullptr);
        buffer.memory = {};
    }
    release(buffer);
    return false;
}
void VulkanCharts::release(Buffer& buffer) {
    vkDestroyBuffer(device_, buffer.handle, nullptr);
    vkFreeMemory(device_, buffer.memory, nullptr);
    buffer = {};
}
void VulkanCharts::destroy() {
    if (!device_)
        return;
    for (auto& b : series_)
        release(b);
    release(indices_);
    vkDestroyPipeline(device_, pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, layout_, nullptr);
    device_ = {};
    pipeline_ = {};
    layout_ = {};
    indicesReady_ = false;
}
bool VulkanCharts::queue(unsigned slot, ChartSpans& captured, ChartSpans& visible, TimeRange range, ChartStyle style,
                         ImDrawList& list) {
    if (captured.empty() && visible.empty())
        return true;
    if (!indices_.handle || slot >= maxDraws || count_ >= maxDraws || visible.view().size() > capacity ||
        !(list.Flags & ImDrawListFlags_AntiAliasedLines) || list._FringeScale >= 1.3f)
        return false;
    auto* source = &captured;
    auto slice = ChartSlice::select(captured, visible.view(), range);
    if (!slice || captured.view().size() > capacity) {
        // A caller can supply a discontinuous or wider stream than the device ring.
        // Fall back to the exact visible instances if they fit.
        source = &visible;
        slice = ChartSlice{visible.range().begin, static_cast<unsigned>(visible.view().size())};
    }
    auto& buffer = series_[slot];
    if (!buffer.handle && !makeBuffer(buffer, capacity * sizeof(ChartInstance), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
        return false;
    auto& item = draws_[count_++];
    item = {this, &buffer, source, style, range, list._FringeScale, *slice};
    if (!slice->count || !(style.limit > 0) || !std::isfinite(style.limit) || range.begin >= range.end)
        return true;
    list.AddCallback(draw, &item);
    list.AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    return true;
}
void VulkanCharts::upload(VkCommandBuffer command) {
    bool writing = false;
    const auto startWrites = [&] {
        if (writing)
            return;
        VkMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.srcAccessMask =
            VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        writing = true;
    };
    if (count_ && !indicesReady_) {
        startWrites();
        vkCmdUpdateBuffer(command, indices_.handle, 0, sizeof(indices), indices);
        indicesReady_ = true;
    }
    std::array<ChartInstance, 256> staging;
    for (auto& entry : std::span(draws_).first(count_)) {
        auto& spans = *entry.spans;
        const auto parts = spans.view();
        const auto first = spans.range().begin;
        for (auto [begin, end] : spans.changes(entry.buffer->source == &spans ? entry.buffer->identity : 0)) {
            while (begin < end) {
                startWrites();
                const auto physical = static_cast<unsigned>(begin) & (capacity - 1);
                const auto count =
                    std::min({static_cast<std::size_t>(end - begin), staging.size(), std::size_t(capacity - physical)});
                for (std::size_t i = 0; i < count; ++i)
                    staging[i] = chartInstance(parts, static_cast<std::size_t>(begin - first) + i);
                vkCmdUpdateBuffer(command, entry.buffer->handle, physical * sizeof(ChartInstance),
                                  count * sizeof(ChartInstance), staging.data());
                if (auto* work = FrameWork::current)
                    work->historyBytes += count * sizeof(ChartInstance);
                begin += static_cast<ChartSpans::Slot>(count);
            }
        }
        spans.uploaded(entry.buffer->identity);
        entry.buffer->source = &spans;
    }
    if (writing) {
        VkMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1,
                             &barrier, 0, nullptr, 0, nullptr);
    }
}
void VulkanCharts::draw(const ImDrawList*, const ImDrawCmd* cmd) {
    const auto& item = *static_cast<Draw*>(cmd->UserCallbackData);
    const auto& data = *ImGui::GetDrawData();
    const auto scale = data.FramebufferScale;
    const auto pos = data.DisplayPos;
    const float left = std::max(0.f, (cmd->ClipRect.x - pos.x) * scale.x),
                top = std::max(0.f, (cmd->ClipRect.y - pos.y) * scale.y);
    const float right = std::min(data.DisplaySize.x * scale.x, (cmd->ClipRect.z - pos.x) * scale.x);
    const float bottom = std::min(data.DisplaySize.y * scale.y, (cmd->ClipRect.w - pos.y) * scale.y);
    if (right <= left || bottom <= top)
        return;
    const VkRect2D clip{{static_cast<int>(left), static_cast<int>(top)},
                        {static_cast<unsigned>(right - left), static_cast<unsigned>(bottom - top)}};
    const auto command =
        static_cast<ImGui_ImplVulkan_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState)->CommandBuffer;
    auto& renderer = *item.charts;
    vkCmdSetScissor(command, 0, 1, &clip);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, renderer.pipeline_);
    vkCmdBindIndexBuffer(command, renderer.indices_.handle, 0, VK_INDEX_TYPE_UINT16);
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(command, 0, 1, &item.buffer->handle, &offset);
    const auto first = static_cast<unsigned>(item.slice.first) & (capacity - 1);
    const auto& s = item.style;
    const ImVec2 screen{2 / data.DisplaySize.x, 2 / data.DisplaySize.y};
    const View view{screen,
                    {-1 - pos.x * screen.x, -1 - pos.y * screen.y},
                    s.origin,
                    s.size,
                    static_cast<unsigned>(item.range.begin.count()),
                    static_cast<int>((item.range.end - item.range.begin).count()),
                    static_cast<float>(s.limit),
                    item.fringe,
                    s.stroke,
                    s.fill,
                    first,
                    item.slice.count | (item.slice.hasEdges ? 0x80000000u : 0u),
                    item.slice.edges};
    vkCmdPushConstants(command, renderer.layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(view), &view);
    const unsigned skip = (s.fill & IM_COL32_A_MASK) ? 0 : 6;
    const auto count = item.slice.count;
    const auto tail = std::min(count, capacity - first);
    vkCmdDrawIndexed(command, std::size(indices) - skip, tail, skip, 0, first);
    if (count > tail)
        vkCmdDrawIndexed(command, std::size(indices) - skip, count - tail, skip, 0, 0);
}
} // namespace procglass
