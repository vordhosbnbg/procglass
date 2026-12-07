#include "core/HardwareSummary.hpp"
#include <cmath>

namespace procglass {
MetricSummary summarizeHardware(const HardwareHistory& history, Metric metric, Milliseconds begin, Milliseconds end,
                                std::size_t gpuSlot, std::size_t ioSlot) {
    MetricSummary summary;
    history.forMetric(
        metric, gpuSlot,
        [&](const auto& ring) {
            for (auto part : ring.intervals()) {
                auto it =
                    std::partition_point(part.begin(), part.end(), [begin](const auto& i) { return i.end <= begin; });
                for (; it != part.end() && it->begin < end; ++it) {
                    const auto first = std::max(begin, it->begin), past = std::min(end, it->end);
                    const auto value = it->value(metric, gpuSlot);
                    if (first >= past || !std::isfinite(value))
                        continue;
                    const auto duration = past - first;
                    summary.covered += duration;
                    summary.integral += value * duration.count() / 1000.0;
                    summary.peak = std::fmax(summary.peak, value);
                    if (first == begin)
                        summary.start = value;
                    const double last = past == it->end ? it->endValue(metric, gpuSlot) : value;
                    summary.peak = std::fmax(summary.peak, last);
                    if (past == end)
                        summary.end = last;
                }
            }
        },
        ioSlot);
    if (summary.covered.count() > 0)
        summary.mean = summary.integral * 1000.0 / summary.covered.count();
    return summary;
}
} // namespace procglass
