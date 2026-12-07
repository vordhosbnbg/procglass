#pragma once
#include "app/ChartPeaks.hpp"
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
    [[nodiscard]] std::array<std::span<const StackSpan>, 2> parts() const {
        const std::span<const StackSpan> spans(spans_);
        const auto tail = std::min(count_, spans.size() - head_);
        return {spans.subspan(head_, tail), spans.first(count_ - tail)};
    }

  private:
    void append(const CpuStackFrame& frame);
    void advanceFront(const CpuStackHistory& history, const CpuStackFrame& first,
                      const std::array<std::span<const CpuStackFrame>, 2>& visible);
    // At most one representative per retained frame. The packed core rows stay in history.
    std::vector<StackSpan> spans_;
    std::size_t head_{}, count_{};
    std::uint64_t source_{}, first_{}, last_{};
    Milliseconds firstBegin_{}, bucket_{};
};
class HardwarePlot {
  public:
    HardwarePlot() {
        peaks_.fill(noReading);
    }
    void prepare(const HardwareHistory& history, Milliseconds latest, TimeRange range, int pixels,
                 std::size_t gpuSlot = 0, std::size_t ioSlot = primaryIoDevice, std::uint32_t metrics = UINT32_MAX,
                 bool markPeaks = false);
    [[nodiscard]] const ChartPeaks& recordedPeaks(Metric metric) const {
        return recorded_[static_cast<unsigned>(metric)];
    }
    [[nodiscard]] std::span<const PlotSpan> spans(Metric metric) const {
        return series_[static_cast<unsigned>(metric)];
    }
    [[nodiscard]] double peak(Metric metric) const {
        return peaks_[static_cast<unsigned>(metric)];
    }

  private:
    // Each visible observation contributes at most one span per metric.
    std::array<std::vector<PlotSpan>, static_cast<unsigned>(Metric::count)> series_;
    std::array<double, static_cast<unsigned>(Metric::count)> peaks_{};
    std::size_t gpuSlot_{GpuPercentages::capacity}, ioSlot_{primaryIoDevice};
    std::uint32_t metrics_{};
    std::array<ChartPeaks, static_cast<unsigned>(Metric::count)> recorded_{};
    bool markPeaks_{}, clippedStart_{}, pastEnd_{};
    Milliseconds latest_{-1};
    TimeRange samples_{};
    Milliseconds bucket_{};
};
} // namespace procglass
