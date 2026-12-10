#include "app/VulkanCharts.hpp"
#include "app/ChartPipeline.hpp"
#include "app/DrawPlan.hpp"
#include "app/FrameWork.hpp"
#include <atomic>
#include <cstdio>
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
} // namespace
bool VulkanCharts::initialize(VkPhysicalDevice physical, VkDevice device, VkRenderPass pass) {
    device_ = device;
    vkGetPhysicalDeviceMemoryProperties(physical, &memory_);
    marks_.initialize(device_, memory_);
    VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(View)};
    VkPipelineLayoutCreateInfo layout{};
    layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(device, &layout, nullptr, &layout_) != VK_SUCCESS)
        return false;
    VkVertexInputBindingDescription binding{0, sizeof(ChartInstance), VK_VERTEX_INPUT_RATE_INSTANCE};
    VkVertexInputAttributeDescription attributes[]{{0, 0, VK_FORMAT_R32G32_UINT, 0},
                                                   {1, 0, VK_FORMAT_R32G32_SFLOAT, 8}};
    VkPipelineVertexInputStateCreateInfo inputs{};
    inputs.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    inputs.vertexBindingDescriptionCount = 1;
    inputs.pVertexBindingDescriptions = &binding;
    inputs.vertexAttributeDescriptionCount = 2;
    inputs.pVertexAttributeDescriptions = attributes;
    pipeline_ = createChartPipeline(device, pass, layout_, inputs, vertexShader, fragmentShader);
    return pipeline_ && makeBuffer(indices_, sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
}
bool VulkanCharts::makeBuffer(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage) {
    if (!buffer.create(device_, memory_, bytes, usage))
        return false;
    static std::atomic_uint64_t next{1};
    buffer.identity = next.fetch_add(1, std::memory_order_relaxed);
    return true;
}
void VulkanCharts::release(Buffer& buffer) {
    buffer.destroy(device_);
    buffer = {};
}
void VulkanCharts::destroy() {
    if (!device_)
        return;
    marks_.destroy();
    grid_.destroy(device_);
    stack_.destroy(device_);
    workloadBuffer_.destroy(device_);
    vkDestroyPipeline(device_, workloadPipeline_, nullptr);
    workloadPipeline_ = {};
    workloadGeometry_ = {};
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
bool VulkanCharts::queue(unsigned slot, ChartSpans& captured, ChartView visible, TimeRange range, ChartStyle style,
                         ImDrawList& list) {
    if (captured.empty() && visible.empty())
        return true;
    if (!indices_.handle || slot >= maxDraws || count_ >= maxDraws || visible.size() > capacity ||
        !(list.Flags & ImDrawListFlags_AntiAliasedLines) || list._FringeScale >= 1.3f)
        return false;
    auto* source = &captured;
    auto& buffer = series_[slot];
    const auto& previous = draws_[count_];
    const bool reuse = previousRange_ && count_ < previousCount_ && previous.buffer == &buffer &&
                       previous.spans == source && previous.range.begin == previousRange_->begin &&
                       previous.range.end == previousRange_->end && previous.slice.count == visible.size();
    auto slice = reuse ? std::optional(previous.slice) : ChartSlice::select(captured, visible, range);
    if (!slice || captured.view().size() > capacity) {
        // A caller can supply a discontinuous or wider stream than the device ring.
        // Fall back to the exact visible instances if they fit.
        if (!visible.storage)
            return false;
        source = visible.storage;
        slice = ChartSlice{source->range().begin, static_cast<unsigned>(visible.size())};
    }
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
bool VulkanCharts::needsUpload() {
    // Checking the grid also repairs a queued atlas reference before commands inspect its UVs.
    if (grid_.needsUpload() || marks_.needsUpload() || stack_.queued() || workloadSource_ || (count_ && !indicesReady_))
        return true;
    for (const auto& item : std::span(draws_).first(count_)) {
        const auto owner = item.buffer->source == item.spans ? item.buffer->identity : 0;
        for (const auto range : item.spans->changes(owner))
            if (range.begin < range.end)
                return true;
    }
    return false;
}
void VulkanCharts::upload(VkCommandBuffer command) {
    stack_.upload(command);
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
    if (marks_.needsUpload()) {
        startWrites();
        marks_.upload(command);
    }
    if (grid_.needsUpload()) {
        startWrites();
        grid_.upload(command);
    }
    if ((count_ || workloadCount_) && !indicesReady_) {
        startWrites();
        vkCmdUpdateBuffer(command, indices_.handle, 0, sizeof(indices), indices);
        indicesReady_ = true;
    }
    if (workloadSource_)
        workloadGeometry_.publish(*workloadSource_, [&](unsigned slot, std::span<const WorkloadInstance> batch) {
            startWrites();
            vkCmdUpdateBuffer(command, workloadBuffer_.handle, slot * sizeof(WorkloadInstance), batch.size_bytes(),
                              batch.data());
            if (auto* work = FrameWork::current)
                work->historyBytes += batch.size_bytes();
        });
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
bool VulkanCharts::describe(DrawPlan& plan, const ImDrawCmd& cmd) {
    if (cmd.UserCallback != draw)
        return VulkanGrid::describe(plan, cmd) || VulkanMarks::describe(plan, cmd);
    paint(cmd, &plan);
    return true;
}
void VulkanCharts::draw(const ImDrawList*, const ImDrawCmd* cmd) {
    paint(*cmd, nullptr);
}
void VulkanCharts::paint(const ImDrawCmd& cmd, DrawPlan* plan) {
    const auto& item = *static_cast<const Draw*>(cmd.UserCallbackData);
    const auto& renderer = *item.charts;
    const auto& data = *ImGui::GetDrawData();
    const auto pos = data.DisplayPos;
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
                    item.slice.count | (item.slice.hasEdges ? 0x80000000u : 0u) | (s.dashed ? 0x40000000u : 0u),
                    item.slice.edges};
    if (plan) {
        const unsigned skip = (s.fill & IM_COL32_A_MASK) ? 0 : 6;
        plan->scalar(item.buffer->handle, renderer.indices_.handle, std::as_bytes(std::span<const View, 1>(&view, 1)),
                     first, item.slice.count, capacity, skip, std::size(indices));
        return;
    }
    const auto command = chartCommand(cmd);
    if (!command)
        return;
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, renderer.pipeline_);
    vkCmdBindIndexBuffer(command, renderer.indices_.handle, 0, VK_INDEX_TYPE_UINT16);
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(command, 0, 1, &item.buffer->handle, &offset);
    vkCmdPushConstants(command, renderer.layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(view), &view);
    drawInstances(command, first, item.slice.count, capacity, s.fill);
}

void VulkanCharts::drawInstances(VkCommandBuffer command, unsigned first, unsigned count, unsigned ringCapacity,
                                 ImU32 fill) {
    const unsigned skip = (fill & IM_COL32_A_MASK) ? 0 : 6;
    const auto tail = std::min(count, ringCapacity - first);
    vkCmdDrawIndexed(command, std::size(indices) - skip, tail, skip, 0, first);
    if (count > tail)
        vkCmdDrawIndexed(command, std::size(indices) - skip, count - tail, skip, 0, 0);
}
} // namespace procglass
