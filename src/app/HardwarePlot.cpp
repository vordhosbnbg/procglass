#include "app/HardwarePlot.hpp"
#include "app/FrameWork.hpp"

#include <cmath>

namespace procglass {
namespace {
template <class History> auto visibleParts(const History& history, TimeRange range) {
    auto parts = history.intervals();
    for (auto& part : parts) {
        const auto first =
            std::partition_point(part.begin(), part.end(), [&](const auto& i) { return i.end <= range.begin; });
        const auto past = std::partition_point(first, part.end(), [&](const auto& i) { return i.begin < range.end; });
        part = {first, past};
    }
    return parts;
}
Milliseconds bucketWidth(TimeRange range, int pixels) {
    return std::max(Milliseconds{1}, (range.end - range.begin) / std::clamp(pixels, 1, 2048));
}
} // namespace

void CpuStackPlot::prepare(const CpuStackHistory& history, TimeRange range, int pixels) {
    const auto parts = visibleParts(history, range);
    const auto& first = parts[0].empty() ? parts[1] : parts[0];
    const auto& last = parts[1].empty() ? parts[0] : parts[1];
    if (first.empty()) {
        spans_.clear();
        first_ = 0;
        return;
    }
    const auto bucket = bucketWidth(range, pixels);
    if (first_ == first.front().serial && last_ == last.back().serial && firstBegin_ == first.front().begin &&
        bucket_ == bucket)
        return;
    first_ = first.front().serial;
    last_ = last.back().serial;
    firstBegin_ = first.front().begin;
    bucket_ = bucket;
    spans_.clear();
    FrameWork::scan();
    for (auto part : parts)
        for (const auto& frame : part) {
            if (spans_.empty() || spans_.back().end != frame.begin || frame.end - frame.begin > bucket ||
                spans_.back().begin / bucket != frame.begin / bucket) {
                spans_.push_back({frame.begin, frame.end, frame});
                continue;
            }
            auto& span = spans_.back();
            span.end = frame.end;
            if (frame.machineFraction() > span.peak.machineFraction())
                span.peak = frame;
        }
}

void HardwarePlot::prepare(const HardwareHistory& history, Milliseconds latest, TimeRange range, int pixels,
                           std::size_t gpuSlot, std::size_t ioSlot, std::uint32_t metrics, bool markPeaks) {
    const auto parts = visibleParts(history, range);
    const auto& first = parts[0].empty() ? parts[1] : parts[0];
    const auto& last = parts[1].empty() ? parts[0] : parts[1];
    const TimeRange samples = first.empty() ? TimeRange{} : TimeRange{first.front().begin, last.back().end};
    const auto bucket = bucketWidth(range, pixels);
    const bool clippedStart = range.begin > samples.begin, pastEnd = range.end > samples.end;
    const bool sameRange = markPeaks == markPeaks_ &&
                           (!markPeaks || (clippedStart == clippedStart_ && pastEnd == pastEnd_)) &&
                           metrics == metrics_ && ioSlot == ioSlot_ && latest == latest_ &&
                           samples.begin == samples_.begin && samples.end == samples_.end && bucket == bucket_;
    if (sameRange && gpuSlot == gpuSlot_)
        return;
    samples_ = samples;
    latest_ = latest;
    bucket_ = bucket;
    gpuSlot_ = gpuSlot;
    ioSlot_ = ioSlot;
    metrics_ = metrics;
    markPeaks_ = markPeaks;
    clippedStart_ = clippedStart;
    pastEnd_ = pastEnd;
    // Switching adapters in a pinned viewport invalidates only the GPU series.
    for (size_t m = sameRange ? static_cast<unsigned>(Metric::gpuBusy) : 0; m < series_.size(); ++m) {
        auto& series = series_[m];
        series.clear();
        peaks_[m] = noReading;
        recorded_[m] = {};
        const auto metric = static_cast<Metric>(m);
        if (!(metrics & (1u << m)) || (metric >= Metric::gpuBusy && gpuSlot >= GpuPercentages::capacity))
            continue;
        if (markPeaks && metric != Metric::ramTotal && metric != Metric::vramTotal) {
            FrameWork::scan();
            PeakFinder finder(range, recorded_[m], m);
            history.forMetric(
                metric, gpuSlot,
                [&](const auto& ring) {
                    for (auto part : ring.intervals()) {
                        auto it = std::partition_point(part.begin(), part.end(),
                                                       [&](const auto& i) { return i.begin < range.begin; });
                        if (it != part.begin())
                            --it;
                        for (; it != part.end(); ++it) {
                            const auto& item = *it;
                            if (item.begin >= range.end && !finder.pendingInRange())
                                return;
                            const auto value = item.value(metric, gpuSlot);
                            finder.observe(item.begin, item.end, value);
                            const auto endpoint = item.endValue(metric, gpuSlot);
                            if (std::isfinite(value) && std::isfinite(endpoint) && endpoint != value)
                                finder.observe(item.end, item.end, endpoint);
                        }
                    }
                },
                ioSlot);
            finder.finish();
        }
        PlotSpan group{};
        auto flush = [&] {
            if (!series.empty() && series.back().end == group.begin && series.back().peak == group.peak)
                series.back().end = group.end;
            else
                series.push_back(group);
        };
        auto collect = [&](const auto& visible) {
            FrameWork::scan();
            for (auto part : visible) {
                for (const auto& item : part) {
                    const auto value = item.value(metric, gpuSlot);
                    if (!std::isfinite(value))
                        continue;
                    if (!(value <= peaks_[m]))
                        peaks_[m] = value;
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
        };
        if (metric < Metric::vramUsed && ioSlot == primaryIoDevice)
            collect(parts);
        else
            history.forMetric(metric, gpuSlot, [&](const auto& ring) { collect(visibleParts(ring, range)); }, ioSlot);
        if (group.begin < group.end)
            flush();
    }
}
} // namespace procglass
