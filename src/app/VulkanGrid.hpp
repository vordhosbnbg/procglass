#pragma once
#include "app/ChartGrid.hpp"
#include "app/DeviceBuffer.hpp"
#include "app/DrawPlan.hpp"
#include <array>
#include <bitset>
#include <memory>
#include <vector>

namespace procglass {
// One bounded grid mesh per hardware or expanded workload row. The second index range scrolls in time.
class VulkanGrid {
  public:
    static bool describe(DrawPlan& plan, const ImDrawCmd& cmd);
    void beginFrame(bool split) {
        split_ = split;
        queued_.reset();
    }
    void destroy(VkDevice device);
    bool queue(VkDevice device, const VkPhysicalDeviceMemoryProperties& memory, unsigned slot, ImDrawList& list,
               const GridStyle& style, TimeRange range);
    bool needsUpload();
    void upload(VkCommandBuffer command);

  private:
    struct Shape {
        float left{}, top{}, right{}, bottom{}, metricBottom{}, fringe{};
        ImU32 background{}, lines{};
        ImDrawListFlags flags{};
        Milliseconds duration{}, step{};
        unsigned ticks{};
        bool split{};
        bool operator==(const Shape&) const = default;
    };
    struct Slot {
        DeviceBuffer buffer;
        Shape shape;
        std::vector<std::uint32_t> words;
        VkDeviceSize indices{};
        std::uint32_t interior{}, fixed{}, total{};
        float firstX{}, offset{};
        Milliseconds begin{};
        ImTextureData* texture{};
        int textureId{};
        bool dirty{};
    };
    static constexpr VkDeviceSize slotBytes = 4096;
    static constexpr auto slotCount = DrawPlan::gridLimit;
    bool build(Slot& slot, const Shape& shape, const GridStyle& style, const GridTicks& ticks, Milliseconds begin);
    static void draw(const ImDrawList*, const ImDrawCmd* cmd);
    std::array<Slot, slotCount> slots_;
    std::bitset<slotCount> queued_;
    bool split_{};
    std::unique_ptr<ImDrawList> scratch_;
};
} // namespace procglass
