#include "core/CpuHistory.hpp"

#include <algorithm>
#include <cmath>

namespace procglass {

CpuHistory::CpuHistory(std::size_t capacity) : capacity_(capacity) {}

bool CpuHistory::append(CpuInterval interval) {
    if (capacity_ == 0 || interval.begin < Milliseconds::zero() || interval.end <= interval.begin ||
        !std::isfinite(interval.busyFraction) || interval.busyFraction < 0 || interval.busyFraction > 1 ||
        (!intervals_.empty() && interval.begin < intervals_.back().end)) {
        return false;
    }

    intervals_.push_back(interval);
    if (intervals_.size() > capacity_) {
        intervals_.pop_front();
    }
    return true;
}

CpuSummary CpuHistory::summarize(Milliseconds begin, Milliseconds end) const {
    CpuSummary summary{Milliseconds::zero(), std::nullopt};
    double weightedSum = 0;
    for (const CpuInterval& interval : intervals_) {
        const auto first = std::max(begin, interval.begin);
        const auto last = std::min(end, interval.end);
        if (last > first) {
            const auto overlap = last - first;
            summary.covered += overlap;
            // A partial interval contributes at its observed average.
            weightedSum += interval.busyFraction * static_cast<double>(overlap.count());
        }
    }

    if (summary.covered > Milliseconds::zero()) {
        summary.meanBusyFraction = weightedSum / static_cast<double>(summary.covered.count());
    }
    return summary;
}

} // namespace procglass
