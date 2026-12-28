#pragma once
#include "app/ChartPainter.hpp"
#include "app/ChartSlice.hpp"
#include "app/DeviceBuffer.hpp"
#include "app/VulkanGrid.hpp"
#include "app/VulkanMarks.hpp"
#include "app/VulkanStack.hpp"
#include "app/WorkloadGeometry.hpp"
#include "core/GraphLayout.hpp"
#include <volk.h>

namespace procglass {
class DrawPlan;
class VulkanCharts final : public ChartPainter {
  public:
    static bool describe(DrawPlan& plan, const ImDrawCmd& cmd);
    VulkanCharts() = default;
    VulkanCharts(const VulkanCharts&) = delete;
    VulkanCharts& operator=(const VulkanCharts&) = delete;
    ~VulkanCharts() override {
        destroy();
    }
    bool initialize(VkPhysicalDevice physical, VkDevice device, VkRenderPass pass);
    void destroy();
    void beginFrame(VkRenderPass pass, bool splitGrids) {
        pass_ = pass;
        previousCount_ = count_;
        count_ = 0;
        previousRange_.reset();
        stack_.beginFrame();
        grid_.beginFrame(splitGrids);
        marks_.beginFrame();
        workloadCount_ = 0;
        workloadSource_ = nullptr;
    }
    void reuseHardwareRange(std::optional<TimeRange> range) override {
        previousRange_ = range;
    }
    ChartOverlay* overlay() override {
        return &marks_;
    }
    bool atlasCurrent() const {
        return marks_.atlasCurrent();
    }
    bool prepareFallback() {
        return marks_.prepareFallback();
    }
    bool queueGrid(unsigned index, ImDrawList& list, const GridStyle& style, TimeRange range) override {
        return grid_.queue(device_, memory_, index, list, style, range);
    }
    bool queue(unsigned slot, ChartSpans& captured, ChartView visible, TimeRange range, ChartStyle style,
               ImDrawList& list) override;
    bool queueWorkload(const IntervalRing<WorkSpan>& history, PlotParts<WorkSpan> visible, WorkMetric metric,
                       TimeRange range, WorkloadStyle style, ImDrawList& list) override;
    bool queueStack(const CpuStackPlot& plot, const CpuStackHistory& history, TimeRange range, StackStyle style,
                    ImDrawList& list) override {
        return stack_.queue(device_, memory_, pass_, plot, history, range, style, list);
    }
    bool needsUpload();
    void upload(VkCommandBuffer command);

  private:
    // The five-minute, 100 ms history holds at most 3,001 spans. A power of two
    // maps logical slots (including negative ones) directly into the device ring.
    static constexpr unsigned capacity = 4096, maxDraws = GraphLayout::limit * 4;
    struct Buffer : DeviceBuffer {
        std::uint64_t identity{};
        const ChartSpans* source{};
    };
    struct Draw {
        VulkanCharts* charts{};
        Buffer* buffer{};
        ChartSpans* spans{};
        ChartStyle style{};
        TimeRange range{};
        float fringe{};
        ChartSlice slice;
    };
    struct WorkloadDraw {
        VulkanCharts* charts{};
        WorkloadStyle style{};
        TimeRange range{};
        unsigned first{}, count{}, oldest{};
        WorkMetric metric{};
    };
    static void drawInstances(VkCommandBuffer command, unsigned first, unsigned count, unsigned capacity, ImU32 fill);
    bool makeWorkloadPipeline();
    static void drawWorkload(const ImDrawList*, const ImDrawCmd* cmd);
    bool makeBuffer(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage);
    void release(Buffer& buffer);
    static void draw(const ImDrawList*, const ImDrawCmd* cmd);
    static void paint(const ImDrawCmd& cmd, DrawPlan* plan);
    VkDevice device_{};
    VkRenderPass pass_{};
    VulkanStack stack_;
    VulkanGrid grid_;
    VulkanMarks marks_;
    VkPhysicalDeviceMemoryProperties memory_{};
    VkPipelineLayout layout_{};
    VkPipeline pipeline_{};
    DeviceBuffer workloadBuffer_;
    VkPipeline workloadPipeline_{};
    WorkloadGeometry workloadGeometry_;
    const IntervalRing<WorkSpan>* workloadSource_{};
    std::array<WorkloadDraw, static_cast<unsigned>(WorkMetric::count)> workloadDraws_{};
    unsigned workloadCount_{};
    Buffer indices_;
    bool indicesReady_{};
    std::array<Buffer, maxDraws> series_{};
    std::array<Draw, maxDraws> draws_{};
    unsigned count_{}, previousCount_{};
    std::optional<TimeRange> previousRange_;
};
} // namespace procglass
