#pragma once
#include "app/ChartPainter.hpp"
#include "app/ChartSlice.hpp"
#include "app/DeviceBuffer.hpp"
#include "app/VulkanStack.hpp"
#include "core/GraphLayout.hpp"
#include <volk.h>

namespace procglass {
class VulkanCharts final : public ChartPainter {
  public:
    VulkanCharts() = default;
    VulkanCharts(const VulkanCharts&) = delete;
    VulkanCharts& operator=(const VulkanCharts&) = delete;
    ~VulkanCharts() override {
        destroy();
    }
    bool initialize(VkPhysicalDevice physical, VkDevice device, VkRenderPass pass);
    void destroy();
    void beginFrame(VkRenderPass pass) {
        pass_ = pass;
        count_ = 0;
        stack_.beginFrame();
    }
    bool queue(unsigned slot, ChartSpans& captured, ChartSpans& visible, TimeRange range, ChartStyle style,
               ImDrawList& list) override;
    bool queueStack(const CpuStackPlot& plot, const CpuStackHistory& history, TimeRange range, StackStyle style,
                    ImDrawList& list) override {
        return stack_.queue(device_, memory_, pass_, plot, history, range, style, list);
    }
    void upload(VkCommandBuffer command);

  private:
    // The five-minute, 100 ms history holds at most 3,001 spans. A power of two
    // maps logical slots (including negative ones) directly into the device ring.
    static constexpr unsigned capacity = 4096, maxDraws = GraphLayout::limit * 3;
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
    bool makeBuffer(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage);
    void release(Buffer& buffer);
    static void draw(const ImDrawList*, const ImDrawCmd* cmd);
    VkDevice device_{};
    VkRenderPass pass_{};
    VulkanStack stack_;
    VkPhysicalDeviceMemoryProperties memory_{};
    VkPipelineLayout layout_{};
    VkPipeline pipeline_{};
    Buffer indices_;
    bool indicesReady_{};
    std::array<Buffer, maxDraws> series_{};
    std::array<Draw, maxDraws> draws_{};
    unsigned count_{};
};
} // namespace procglass
