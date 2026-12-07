#pragma once
#include "app/ChartPeaks.hpp"
#include "app/PlotDeque.hpp"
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
    void prepare(const HardwareHistory& history, Milliseconds latest, TimeRange range, int pixels,
                 std::size_t gpuSlot = 0, std::size_t ioSlot = primaryIoDevice, std::uint32_t metrics = UINT32_MAX,
                 bool markPeaks = false);
    [[nodiscard]] const ChartPeaks& recordedPeaks(Metric metric) const {
        return series_[static_cast<unsigned>(metric)].labels;
    }
    [[nodiscard]] PlotParts<PlotSpan> spans(Metric metric) const {
        return series_[static_cast<unsigned>(metric)].spans.view();
    }
    [[nodiscard]] double peak(Metric metric) const {
        auto maxima = series_[static_cast<unsigned>(metric)].maxima.view();
        return maxima.empty() ? noReading : maxima[0].value;
    }

  private:
    struct Maximum {
        Milliseconds end;
        double value;
    };
    struct Series {
        PlotDeque<PlotSpan> spans;
        PlotDeque<Maximum> maxima;
        ChartPeaks labels;
        PlotSpan openGroup{};
        const void* ring{};
        std::uint64_t source{}, first{}, last{}, labelsNewest{};
        Milliseconds firstBegin{}, bucket{}, labelsOldest{};
        std::size_t slot{};
        void trimFront(Milliseconds time);
        void trimBack(Milliseconds time);
        void addBack(PlotSpan span, std::size_t limit);
        void addFront(PlotSpan span, std::size_t limit);
        template <class T>
        bool update(const IntervalRing<T>& input, PlotParts<T> visible, Metric metric, std::size_t adapter,
                    Milliseconds width);
    };
    std::array<Series, static_cast<unsigned>(Metric::count)> series_;
    std::uint32_t metrics_{};
    bool markPeaks_{};
    Milliseconds latest_{-1};
    TimeRange previousRange_{};
};
} // namespace procglass
