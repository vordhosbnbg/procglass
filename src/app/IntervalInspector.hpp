#pragma once
#include "app/TimelineView.hpp"
#include "core/HardwareSummary.hpp"

namespace procglass {
class IntervalInspector {
  public:
    [[nodiscard]] bool comparing() const {
        return comparing_;
    }
    void draw(const HardwareHistory& history, TimeRange selection, Milliseconds latest, Resource resource);

  private:
    void prepare(const HardwareHistory& history, TimeRange selection, Milliseconds latest, Resource resource);
    using Summaries = std::array<MetricSummary, static_cast<unsigned>(Metric::count)>;
    Summaries selected_{}, previous_{};
    TimeRange range_{};
    Milliseconds latest_{-1};
    Resource resource_{};
    bool comparing_{};
    bool preparedComparison_{};
};
} // namespace procglass
