#pragma once
#include "app/ChartSpans.hpp"
#include "app/RecordedPeaks.hpp"
#include "app/ScalarWindow.hpp"
#include "core/CpuStackHistory.hpp"
#include "core/HardwareHistory.hpp"
#include <memory>

namespace procglass {
struct StackSpan {
    Milliseconds begin, end;
    CpuStackFrame peak;
};
struct StackGroups {
    PlotParts<StackSpan> captured;
    std::uint64_t epoch, first;
    std::size_t visibleFrom, visibleCount;
    const StackSpan* left;
    const StackSpan* right;
};
class CpuStackPlot {
  public:
    void prepare(const CpuStackHistory& history, TimeRange range, int pixels, bool zooming = false);
    [[nodiscard]] std::array<std::span<const StackSpan>, 4> parts() const;
    [[nodiscard]] StackGroups groups() const {
        return {captured(),
                epoch_,
                firstGroup_,
                visibleFrom_,
                visibleCount_,
                left_ ? &*left_ : nullptr,
                right_ ? &*right_ : nullptr};
    }
    [[nodiscard]] const StackSpan* at(Milliseconds time) const;

  private:
    bool syncIndex(const CpuStackHistory& history, PlotParts<CpuStackFrame> all);
    void sizeIndex(unsigned capacity);
    void index(const CpuStackFrame& frame);
    std::uint64_t strongestSerial(std::uint64_t first, std::uint64_t last) const;
    void append(const CpuStackFrame& frame, Milliseconds& tailBucketStart);
    void advanceFront(const CpuStackHistory& history, const CpuStackFrame& first);
    void select(const CpuStackHistory& history, PlotParts<CpuStackFrame> all, TimeRange range);
    [[nodiscard]] PlotParts<StackSpan> captured() const;

    // Capture-aligned groups own frame metadata. Packed per-core values stay in the history.
    std::vector<StackSpan> spans_;
    // Each serial maps to a leaf. Nodes store the winning leaf and each leaf identifies its group.
    std::vector<double> busy_;
    std::vector<std::uint16_t> winners_;
    std::vector<std::uint16_t> groupSlots_;
    std::size_t head_{}, count_{}, visibleFrom_{}, visibleCount_{};
    std::optional<StackSpan> left_, right_;
    std::uint64_t epoch_{}, firstGroup_{};
    std::uint64_t source_{}, indexedThrough_{}, first_{}, last_{};
    TimeRange leadingEdge_{}, trailingEdge_{};
    Milliseconds firstBegin_{}, bucket_{}, shortestIncoming_{};
};
enum class ChartCapture { visible, following, pinned };
class HardwarePlot {
  public:
    void prepare(const HardwareHistory& history, TimeRange range, int pixels, std::size_t gpuSlot = 0,
                 std::size_t ioSlot = primaryIoDevice, std::uint32_t metrics = UINT32_MAX,
                 std::uint32_t peakMetrics = 0, ChartCapture capture = ChartCapture::visible);
    void refreshPinnedPeaks(const HardwareHistory& history, TimeRange range, std::size_t gpuSlot, std::size_t ioSlot);
    [[nodiscard]] const ChartPeaks& recordedPeaks(Metric metric) const {
        return series_[static_cast<unsigned>(metric)].peaks.labels();
    }
    [[nodiscard]] ChartView spans(Metric metric, std::optional<TimeRange> live = {}) const {
        const auto& series = series_[static_cast<unsigned>(metric)];
        const auto all = series.spans.view();
        auto view = series.window ? series.window->view(all) : ChartView(all);
        if (live && series.liveTail && series.liveTail->begin <= live->end && series.liveTail->end > live->begin)
            view.parts.back() = {&*series.liveTail, 1};
        return view;
    }
    ChartSpans& capturedSpans(Metric metric) {
        return series_[static_cast<unsigned>(metric)].spans;
    }
    [[nodiscard]] double peak(Metric metric) const {
        const auto& series = series_[static_cast<unsigned>(metric)];
        if (series.window)
            return series.window->peak();
        auto maxima = series.maxima.view();
        return maxima.empty() ? noReading : maxima[0].value;
    }

  private:
    struct Maximum {
        Milliseconds end;
        double value;
    };
    struct SpanSeries {
        ChartSpans spans;
        PlotSpan openGroup{};
        const void* ring{};
        std::uint64_t source{}, first{}, last{};
        Milliseconds firstBegin{}, bucket{};
        std::size_t slot{};
        void trimFront(Milliseconds time);
        void trimBack(Milliseconds time);
        void addBack(PlotSpan span, std::size_t limit);
        void addFront(PlotSpan span, std::size_t limit);
        template <class T>
        bool update(const IntervalRing<T>& input, PlotParts<T> visible, Metric metric, std::size_t adapter,
                    Milliseconds width, PlotDeque<Maximum>* maxima);
    };
    struct Series : SpanSeries {
        PlotDeque<Maximum> maxima;
        RecordedPeaks peaks;
        std::unique_ptr<ScalarWindow> window;
        std::optional<PlotSpan> liveTail;
    };
    std::array<Series, static_cast<unsigned>(Metric::count)> series_;
    std::uint32_t metrics_{}, peakMetrics_{};
};
} // namespace procglass
