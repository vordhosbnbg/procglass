#pragma once
#include "app/TimelineView.hpp"
#include "core/CpuStackHistory.hpp"
#include "core/HardwareHistory.hpp"

namespace procglass {
struct PlotSpan {
    Milliseconds begin, end;
    double peak;
};
struct StackSpan {
    Milliseconds begin, end;
    CpuStackFrame peak;
};
class CpuStackPlot {
  public:
    void prepare(const CpuStackHistory& history, TimeRange range, int pixels);
    [[nodiscard]] std::span<const StackSpan> spans() const {
        return spans_;
    }

  private:
    // At most one representative per retained frame. The packed core rows stay in history.
    std::vector<StackSpan> spans_;
    std::uint64_t first_{}, last_{};
    Milliseconds firstBegin_{}, bucket_{};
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
