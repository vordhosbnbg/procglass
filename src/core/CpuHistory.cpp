#include "core/CpuHistory.hpp"

#include <algorithm>
#include <cmath>

namespace procglass {

CpuHistory::CpuHistory(std::size_t capacity) : slots_(capacity) {}

std::array<std::span<const CpuInterval>, 2> CpuHistory::intervals() const {
    const std::span<const CpuInterval> slots(slots_);
    if (slots.empty())
        return {};
    const auto tail = std::min(count_, slots.size() - first_);
    return {slots.subspan(first_, tail), slots.first(count_ - tail)};
}

bool CpuHistory::append(CpuInterval interval) {
    if (slots_.empty() || interval.begin < Milliseconds::zero() || interval.end <= interval.begin ||
        !std::isfinite(interval.busyFraction) || interval.busyFraction < 0 || interval.busyFraction > 1) {
        return false;
    }
    const auto next = (first_ + count_) % slots_.size();
    if (count_ && interval.begin < slots_[next ? next - 1 : slots_.size() - 1].end)
        return false;
    slots_[next] = interval;
    if (count_ == slots_.size())
        first_ = (first_ + 1) % slots_.size();
    else
        ++count_;
    return true;
}

void CpuHistory::discardBefore(Milliseconds cutoff) {
    if (slots_.empty())
        return;
    while (count_ && slots_[first_].end <= cutoff) {
        first_ = (first_ + 1) % slots_.size();
        --count_;
    }
    if (count_)
        slots_[first_].begin = std::max(slots_[first_].begin, cutoff);
}

CpuSummary CpuHistory::summarize(Milliseconds begin, Milliseconds end) const {
    CpuSummary summary{Milliseconds::zero(), std::nullopt};
    double weightedSum = 0;
    for (const auto segment : intervals()) {
        const auto start = std::partition_point(segment.begin(), segment.end(),
                                                [begin](const CpuInterval& i) { return i.end <= begin; });
        for (auto it = start; it != segment.end() && it->begin < end; ++it) {
            const auto& interval = *it;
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
