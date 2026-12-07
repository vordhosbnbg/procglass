#pragma once
#include "app/TimelineView.hpp"
#include "core/HardwareHistory.hpp"

namespace procglass {
struct PlotSpan {
    Milliseconds begin, end;
    double peak;
};
class HardwarePlot {
  public:
    void prepare(const HardwareHistory& history, Milliseconds latest, TimeRange range, int pixels);
    [[nodiscard]] std::span<const PlotSpan> spans(Metric metric) const {
        return series_[static_cast<unsigned>(metric)];
    }
    [[nodiscard]] double peak(Metric metric) const {
        return peaks_[metric];
    }

  private:
    // Each visible observation contributes at most one span per metric.
    std::array<std::vector<PlotSpan>, static_cast<unsigned>(Metric::count)> series_;
    HardwareValues peaks_;
    Milliseconds latest_{-1};
    TimeRange samples_{};
    Milliseconds bucket_{};
};
} // namespace procglass
