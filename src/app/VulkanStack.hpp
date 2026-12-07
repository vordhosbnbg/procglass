#pragma once
#include "app/ChartPainter.hpp"
#include "app/DeviceBuffer.hpp"
#include "app/HardwarePlot.hpp"

namespace procglass {
// A stack draw reads capture-time groups and a packed vertical palette column for each raw
// observation. A partial boundary group can select any of the original simultaneous measurements.
class VulkanStack {
  public:
    void beginFrame() {
        plot_ = nullptr;
    }
    bool queue(VkDevice device, const VkPhysicalDeviceMemoryProperties& memory, VkRenderPass pass,
               const CpuStackPlot& plot, const CpuStackHistory& history, TimeRange range, StackStyle style,
               ImDrawList& list);
    bool queued() const {
        return plot_ != nullptr;
    }
    void upload(VkCommandBuffer command);
    void destroy(VkDevice device);

  private:
    struct Group {
        std::uint32_t begin{}, end{}, row{};
        bool operator==(const Group&) const = default;
    };
    static Group group(const StackSpan& span);
    bool initialize(VkDevice device, VkRenderPass pass);
    bool reserve(VkDevice device, const VkPhysicalDeviceMemoryProperties& memory, unsigned words);
    static void draw(const ImDrawList*, const ImDrawCmd* cmd);
    static constexpr unsigned capacity = 4096, groupWords = capacity * 3, maxPixels = 16384;
    static_assert(capacity >= CpuStackHistory::maxFrames && sizeof(Group) == 12);
    VkPipelineLayout layout_{};
    VkPipeline pipeline_{};
    VkDescriptorSetLayout setLayout_{};
    VkDescriptorPool pool_{};
    VkDescriptorSet set_{};
    DeviceBuffer storage_;
    std::vector<std::uint32_t> staging_;
    unsigned stride_{}, reserved_{};
    const CpuStackPlot* plot_{};
    const CpuStackHistory* history_{};
    StackStyle style_{};
    TimeRange range_{};
    float fringe_{}, height_{}, density_{};
    std::uint64_t source_{}, uploaded_{}, epoch_{}, first_{}, past_{};
    Group front_{}, back_{};
};
} // namespace procglass
