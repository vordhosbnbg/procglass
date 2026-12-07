#include "app/HardwarePlot.hpp"

#include <cmath>

namespace procglass {
void HardwarePlot::prepare(const HardwareHistory& history, Milliseconds latest, TimeRange range, int pixels) {
    auto parts = history.intervals();
    for (auto& part : parts) {
        const auto first =
            std::partition_point(part.begin(), part.end(), [&](const auto& i) { return i.end <= range.begin; });
        const auto past = std::partition_point(first, part.end(), [&](const auto& i) { return i.begin < range.end; });
        part = {first, past};
    }
    const auto& first = parts[0].empty() ? parts[1] : parts[0];
    const auto& last = parts[1].empty() ? parts[0] : parts[1];
    const TimeRange samples = first.empty() ? TimeRange{} : TimeRange{first.front().begin, last.back().end};
    const auto bucket = std::max(Milliseconds{1}, (range.end - range.begin) / std::clamp(pixels, 1, 2048));
    if (latest == latest_ && samples.begin == samples_.begin && samples.end == samples_.end && bucket == bucket_)
        return;
    samples_ = samples;
    latest_ = latest;
    bucket_ = bucket;
    peaks_ = {};
    for (size_t m = 0; m < series_.size(); ++m) {
        auto& series = series_[m];
        series.clear();
        PlotSpan group{};
        auto flush = [&] {
            if (!series.empty() && series.back().end == group.begin && series.back().peak == group.peak)
                series.back().end = group.end;
            else
                series.push_back(group);
        };
        for (auto part : parts) {
            for (const auto& item : part) {
                const auto value = item.measured.values[m];
                if (!std::isfinite(value))
                    continue;
                if (!(value <= peaks_.values[m]))
                    peaks_.values[m] = value;
                // Combine contiguous subpixel observations in a capture-aligned bucket.
                // Keep longer observations and both sides of a gap at their measured times.
                if (group.begin < group.end && group.end == item.begin && item.end - item.begin <= bucket &&
                    group.begin / bucket == item.begin / bucket) {
                    group.end = item.end;
                    group.peak = std::max(group.peak, value);
                } else {
                    if (group.begin < group.end)
                        flush();
                    group = {item.begin, item.end, value};
                }
            }
        }
        if (group.begin < group.end)
            flush();
    }
}
} // namespace procglass
