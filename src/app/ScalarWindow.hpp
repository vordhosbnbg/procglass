#pragma once
#include "app/ChartSpans.hpp"
#include "core/HardwareHistory.hpp"

namespace procglass {
// Interior spans borrow the merged capture geometry. Clipping a viewport can change
// the maximum in its first and last time buckets, splitting or joining an equal-height run.
class ScalarWindow {
  public:
    [[nodiscard]] bool matches(std::uint64_t first, std::size_t count, Milliseconds begin) const {
        return first_ == first && count_ == count && firstBegin_ == begin;
    }
    template <class T>
    void sync(const IntervalRing<T>& ring, PlotParts<T> all, Metric metric, std::size_t adapter, bool reset);
    template <class T>
    void select(PlotParts<T> raw, std::uint64_t first, PlotParts<PlotSpan> captured, Milliseconds width);
    [[nodiscard]] ChartView view(PlotParts<PlotSpan> captured) const;
    [[nodiscard]] double peak() const {
        return peak_;
    }

  private:
    struct Edge {
        std::array<PlotSpan, 3> spans{};
        unsigned count{};
        void add(PlotSpan span);
    };
    template <class T> void clip(Edge& edge, PlotSpan span, PlotParts<T> raw, Milliseconds width) const;
    double maximum(std::uint64_t first, std::size_t count) const;
    // Leaves map serials onto a power-of-two ring. Internal nodes cache the maximum
    // of their descendants, including missing-only subtrees.
    std::vector<double> tree_;
    std::uint64_t synced_{}, first_{};
    std::size_t count_{}, middleFrom_{}, middleCount_{};
    Milliseconds firstBegin_{};
    double peak_{noReading};
    Edge left_, right_;
};
} // namespace procglass
