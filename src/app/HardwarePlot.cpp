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

void CpuStackPlot::append(const CpuStackFrame& frame) {
    auto next = head_ + count_;
    if (next >= spans_.size())
        next -= spans_.size();
    if (count_) {
        auto& last = spans_[next ? next - 1 : spans_.size() - 1];
        if (last.end == frame.begin && frame.end - frame.begin <= bucket_ &&
            last.begin / bucket_ == frame.begin / bucket_) {
            last.end = frame.end;
            if (frame.machineFraction() > last.peak.machineFraction())
                last.peak = frame;
            return;
        }
    }
    assert(count_ < spans_.size());
    spans_[next] = {frame.begin, frame.end, frame};
    ++count_;
}

void CpuStackPlot::advanceFront(const CpuStackHistory& history, const CpuStackFrame& first,
                                const std::array<std::span<const CpuStackFrame>, 2>& visible) {
    // The first visible serial overlaps the cache, so at least one group survives.
    while (spans_[head_].end <= first.begin) {
        if (++head_ == spans_.size())
            head_ = 0;
        --count_;
    }
    auto& front = spans_[head_];
    if (front.begin == first.begin)
        return;
    // Clipping a long observation can move its beginning into the following group's bucket.
    // All starts in the old group shared one bucket, so only its final observation can cross.
    if (first.begin / bucket_ != front.begin / bucket_ && first.end / bucket_ == first.begin / bucket_ && count_ > 1) {
        assert(front.end == first.end);
        const auto next = head_ + 1 == spans_.size() ? 0 : head_ + 1;
        auto& following = spans_[next];
        if (following.begin == first.end) {
            const auto* join = history.at(first.end);
            if (join && join->end - join->begin <= bucket_) {
                following.begin = first.begin;
                if (first.machineFraction() >= following.peak.machineFraction())
                    following.peak = first;
                head_ = next;
                --count_;
                return;
            }
        }
    }
    front.begin = first.begin;
    if (front.peak.serial > first.serial)
        return;
    const bool departed = front.peak.serial < first.serial;
    front.peak = first;
    // Only the leading partial bucket can have lost its representative.
    if (departed && first.end < front.end) {
        FrameWork::scan();
        for (auto part : visible)
            for (const auto& frame : part) {
                if (frame.begin >= front.end)
                    return;
                if (frame.machineFraction() > front.peak.machineFraction())
                    front.peak = frame;
            }
    }
}

void CpuStackPlot::prepare(const CpuStackHistory& history, TimeRange range, int pixels) {
    const auto visible = visibleParts(history, range);
    const auto& leading = visible[0].empty() ? visible[1] : visible[0];
    const auto& trailing = visible[1].empty() ? visible[0] : visible[1];
    if (leading.empty()) {
        head_ = count_ = 0;
        return;
    }
    const auto& first = leading.front();
    const auto& last = trailing.back();
    const auto bucket = bucketWidth(range, pixels);
    const bool sameSource = count_ && source_ == history.identity() && bucket == bucket_;
    if (sameSource && first.serial == first_ && last.serial == last_ && first.begin == firstBegin_)
        return;

    const bool reuse = sameSource && first.serial >= first_ && first.serial <= last_ && last.serial >= last_;
    if (reuse)
        advanceFront(history, first, visible);
    else {
        FrameWork::scan();
        head_ = count_ = 0;
        spans_.resize(history.capacity());
    }
    bucket_ = bucket;
    for (auto part : visible) {
        if (reuse)
            part = stackFramesAfter(part, last_);
        for (const auto& frame : part)
            append(frame);
    }
    source_ = history.identity();
    first_ = first.serial;
    last_ = last.serial;
    firstBegin_ = first.begin;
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
