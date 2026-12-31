#include "app/ChartPipeline.hpp"
#include "app/VulkanCharts.hpp"
#include <cmath>

namespace procglass {
namespace {
constexpr std::uint32_t vertexShader[]{
#include "workload.vert.inc"
};
constexpr std::uint32_t fragmentShader[]{
#include "staircase.frag.inc"
};
struct WorkloadView {
    ImVec2 scale, translate, origin;
    float width, bottom;
    std::uint32_t start;
    std::int32_t duration;
    float limit;
    std::uint32_t oldest, metric, stroke, fill, partial;
};
static_assert(sizeof(WorkloadView) == 64 && offsetof(WorkloadView, oldest) == 44);
} // namespace

bool VulkanCharts::makeWorkloadPipeline() {
    VkVertexInputBindingDescription binding{0, sizeof(WorkloadInstance), VK_VERTEX_INPUT_RATE_INSTANCE};
    VkVertexInputAttributeDescription attributes[]{
        {0, 0, VK_FORMAT_R32G32_UINT, offsetof(WorkloadInstance, begin)},
        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(WorkloadInstance, values)},
        {2, 0, VK_FORMAT_R32_UINT, offsetof(WorkloadInstance, coverage)},
        {3, 0, VK_FORMAT_R32_SFLOAT, offsetof(WorkloadInstance, values) + 4 * sizeof(float)}};
    static_assert(static_cast<unsigned>(WorkMetric::swap) == 4);
    VkPipelineVertexInputStateCreateInfo inputs{};
    inputs.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    inputs.vertexBindingDescriptionCount = 1;
    inputs.pVertexBindingDescriptions = &binding;
    inputs.vertexAttributeDescriptionCount = std::size(attributes);
    inputs.pVertexAttributeDescriptions = attributes;
    workloadPipeline_ = createChartPipeline(device_, pass_, layout_, inputs, vertexShader, fragmentShader);
    return workloadPipeline_ != VK_NULL_HANDLE;
}

bool VulkanCharts::queueWorkload(const IntervalRing<WorkSpan>& history, PlotParts<WorkSpan> visible, WorkMetric metric,
                                 TimeRange range, WorkloadStyle style, ImDrawList& list) {
    const auto min = list.GetClipRectMin(), max = list.GetClipRectMax();
    if (visible.empty() || max.x <= min.x || max.y <= min.y)
        return true;
    const PlotParts all{history.intervals()};
    if (!indices_.handle || workloadCount_ == workloadDraws_.size() ||
        (workloadSource_ && workloadSource_ != &history) || all.size() > WorkloadGeometry::capacity ||
        !(list.Flags & ImDrawListFlags_AntiAliasedLines) || list._FringeScale != 1 || !(style.limit > 0) ||
        !std::isfinite(static_cast<float>(style.limit)) || range.begin >= range.end)
        return false;
    if (!workloadPipeline_ && !makeWorkloadPipeline())
        return false;
    if (!workloadBuffer_.handle &&
        !workloadBuffer_.create(device_, memory_, WorkloadGeometry::capacity * sizeof(WorkloadInstance),
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
        return false;
    workloadSource_ = &history;
    auto& draw = workloadDraws_[workloadCount_++];
    draw = {this,
            style,
            range,
            static_cast<unsigned>(history.serialOf(visible[0])) & (WorkloadGeometry::capacity - 1),
            static_cast<unsigned>(visible.size()),
            static_cast<unsigned>(all[0].begin.count()),
            metric};
    list.AddCallback(drawWorkload, &draw);
    list.AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    return true;
}

void VulkanCharts::drawWorkload(const ImDrawList*, const ImDrawCmd* cmd) {
    const auto command = chartCommand(*cmd);
    if (!command)
        return;
    const auto& item = *static_cast<const WorkloadDraw*>(cmd->UserCallbackData);
    const auto& renderer = *item.charts;
    const auto& data = *ImGui::GetDrawData();
    const ImVec2 scale{2 / data.DisplaySize.x, 2 / data.DisplaySize.y};
    const auto& s = item.style;
    const WorkloadView view{scale,
                            {-1 - data.DisplayPos.x * scale.x, -1 - data.DisplayPos.y * scale.y},
                            s.origin,
                            s.width,
                            s.bottom,
                            static_cast<unsigned>(item.range.begin.count()),
                            static_cast<int>((item.range.end - item.range.begin).count()),
                            static_cast<float>(s.limit),
                            item.oldest,
                            static_cast<unsigned>(item.metric),
                            s.stroke,
                            s.fill,
                            s.partial};
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, renderer.workloadPipeline_);
    vkCmdBindIndexBuffer(command, renderer.indices_.handle, 0, VK_INDEX_TYPE_UINT16);
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(command, 0, 1, &renderer.workloadBuffer_.handle, &offset);
    vkCmdPushConstants(command, renderer.layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(view), &view);
    drawInstances(command, item.first, item.count, WorkloadGeometry::capacity, s.fill);
}
} // namespace procglass
