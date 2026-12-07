#pragma once
#include "app/TimelineView.hpp"
#include <array>
#include <cmath>

namespace procglass {
struct ChartPeak {
    Milliseconds time{};
    double value{}, score{};
    unsigned series{};
};
class ChartPeaks {
  public:
    static constexpr unsigned limit = 3;
    void add(ChartPeak peak) {
        const auto earlier = [](const ChartPeak& a, const ChartPeak& b) {
            if (a.score != b.score)
                return a.score > b.score;
            if (a.time != b.time)
                return a.time < b.time;
            return a.series < b.series;
        };
        auto position = std::lower_bound(peaks_.begin(), peaks_.begin() + count_, peak, earlier);
        if (position == peaks_.end())
            return;
        count_ = std::min(count_ + 1, limit);
        std::move_backward(position, peaks_.begin() + count_ - 1, peaks_.begin() + count_);
        *position = peak;
    }
    [[nodiscard]] std::span<const ChartPeak> entries(unsigned count = limit) const {
        return std::span(peaks_).first(std::min(count_, count));
    }

  private:
    std::array<ChartPeak, limit> peaks_{};
    unsigned count_{};
};

// Find maxima before screen-space aggregation. A flat summit belongs to its first observation.
// A missing interval ends the run; neither neighbour can make a peak across that boundary.
class PeakFinder {
  public:
    PeakFinder(TimeRange range, ChartPeaks& peaks, unsigned series = 0)
        : range_(range), peaks_(peaks), series_(series) {}
    void observe(Milliseconds begin, Milliseconds end, double value) {
        if (end_ != begin || !std::isfinite(value))
            finish();
        if (!std::isfinite(value))
            return;
        if (!active_) {
            active_ = true;
            single_ = true;
            start_ = begin;
            value_ = value;
        } else if (value != value_) {
            const bool rising = value > value_;
            if (!rising && !falling_)
                record();
            falling_ = !rising;
            hasLeft_ = true;
            single_ = false;
            start_ = begin;
            value_ = value;
        } else if (end > begin)
            single_ = false;
        end_ = end;
    }
    [[nodiscard]] bool pendingInRange() const {
        return active_ && start_ >= range_.begin && start_ < range_.end;
    }
    void finish() {
        if (active_ && !falling_ && (hasLeft_ || single_))
            record();
        active_ = falling_ = hasLeft_ = single_ = false;
    }

  private:
    void record() {
        if (value_ > 0 && range_.begin <= start_ && start_ < range_.end)
            peaks_.add({start_, value_, value_, series_});
    }
    TimeRange range_;
    ChartPeaks& peaks_;
    unsigned series_;
    Milliseconds start_{}, end_{};
    double value_{};
    bool active_{}, falling_{}, hasLeft_{}, single_{};
};
} // namespace procglass
