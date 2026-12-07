#include "core/CpuHistory.hpp"

#include <algorithm>
#include <cmath>

namespace procglass {

CpuHistory::CpuHistory(std::size_t capacity) : slots_(capacity) {}

std::array<std::span<const CpuInterval>, 2> CpuHistory::intervals() const {
    const std::span<const CpuInterval> slots(slots_);
    if (slots.empty() || count_ < slots.size()) {
        return {slots.first(std::min(slots.size(), count_)), std::span<const CpuInterval>{}};
    }
    return {slots.subspan(next_), slots.first(next_)};
}

bool CpuHistory::append(CpuInterval interval) {
    if (slots_.empty() || interval.begin < Milliseconds::zero() || interval.end <= interval.begin ||
        !std::isfinite(interval.busyFraction) || interval.busyFraction < 0 || interval.busyFraction > 1) {
        return false;
    }
    if (count_ && interval.begin < slots_[next_ ? next_ - 1 : slots_.size() - 1].end) {
        return false;
    }
    slots_[next_++] = interval;
    if (next_ == slots_.size()) {
        next_ = 0;
    }
    count_ = std::min(count_ + 1, slots_.size());
    return true;
}

CpuSummary CpuHistory::summarize(Milliseconds begin, Milliseconds end) const {
    CpuSummary summary{Milliseconds::zero(), std::nullopt};
    double weightedSum = 0;
    for (const auto segment : intervals()) {
        for (const CpuInterval& interval : segment) {
            const auto first = std::max(begin, interval.begin);
            const auto last = std::min(end, interval.end);
            if (last > first) {
                const auto overlap = last - first;
                summary.covered += overlap;
                // A partial interval contributes at its observed average.
                weightedSum += interval.busyFraction * static_cast<double>(overlap.count());
            }
        }
    }

    if (summary.covered > Milliseconds::zero()) {
        summary.meanBusyFraction = weightedSum / static_cast<double>(summary.covered.count());
    }
    return summary;
}

} // namespace procglass
