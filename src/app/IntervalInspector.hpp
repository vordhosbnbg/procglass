#pragma once
#include "app/TimelineView.hpp"
#include "core/HardwareSummary.hpp"

namespace procglass {
class IntervalInspector {
  public:
    [[nodiscard]] bool comparing() const {
        return comparing_;
    }
    void draw(const HardwareHistory& history, TimeRange selection, Milliseconds latest, Resource resource,
              std::size_t gpuSlot = 0, std::size_t ioSlot = primaryIoDevice, bool buffers = false);

  private:
    void prepare(const HardwareHistory& history, TimeRange selection, Milliseconds latest, Resource resource,
                 std::size_t gpuSlot, std::size_t ioSlot, bool buffers);
    using Summaries = std::array<MetricSummary, static_cast<unsigned>(Metric::count)>;
    struct SeriesBounds {
        std::uint64_t identity{};
        Milliseconds begin{}, end{};
        bool operator==(const SeriesBounds&) const = default;
    };
    SeriesBounds busy_{}, counters_{};
    Summaries selected_{}, previous_{};
    TimeRange range_{};
    Milliseconds latest_{-1};
    Resource resource_{};
    std::size_t gpuSlot_{}, ioSlot_{primaryIoDevice};
    bool comparing_{};
    bool preparedComparison_{}, buffers_{};
};
} // namespace procglass
