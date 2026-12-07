#include "core/CpuHistory.hpp"

#include <algorithm>
#include <cmath>

namespace procglass {

bool CpuHistory::append(CpuInterval interval) {
    return std::isfinite(interval.busyFraction) && interval.busyFraction >= 0 && interval.busyFraction <= 1 &&
           ring_.append(interval);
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
