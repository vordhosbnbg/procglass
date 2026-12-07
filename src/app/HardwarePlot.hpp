#pragma once
#include "app/TimelineView.hpp"
#include "core/HardwareHistory.hpp"

namespace procglass {
struct PlotSpan {
    unsigned first, past;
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
    [[nodiscard]] int columns() const {
        return static_cast<int>(columns_.size());
    }

  private:
    // At most 2048 framebuffer columns. Each source interval introduces at most two edges and two mixed columns.
    std::vector<HardwareValues> columns_;
    std::array<std::vector<PlotSpan>, static_cast<unsigned>(Metric::count)> series_;
    HardwareValues peaks_;
    Milliseconds latest_{-1};
    TimeRange range_{};
};
} // namespace procglass
